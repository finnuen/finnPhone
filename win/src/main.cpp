#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <windowsx.h>
#include <mfapi.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "adb.h"
#include "app.h"
#include "common.h"
#include "net.h"
#include "proxy.h"
#include "servers.h"
#include "surface.h"
#include "version_generated.h"

AppState g_app;

namespace {

// Where the picture is drawn inside the window: full screen draws and mouse
// input must agree on this, so it lives in one place.
RECT FrameRect(const RECT& client, int frame_width, int frame_height) {
  int cw = client.right - client.left;
  int ch = client.bottom - client.top;
  double sx = (double)cw / (double)frame_width;
  double sy = (double)ch / (double)frame_height;
  double scale = sx < sy ? sx : sy;
  int dw = (int)(frame_width * scale);
  int dh = (int)(frame_height * scale);
  if (dw < 1) dw = 1;
  if (dh < 1) dh = 1;
  int dx = (cw - dw) / 2;
  int dy = (ch - dh) / 2;
  RECT r{dx, dy, dx + dw, dy + dh};
  return r;
}

bool NormalizedPoint(int x, int y, float* fx, float* fy) {
  fp::Frame frame;
  if (!g_app.surface.Copy(frame)) return false;
  RECT client;
  GetClientRect(g_app.hwnd, &client);
  RECT dst = FrameRect(client, frame.width, frame.height);
  if (x < dst.left || x >= dst.right || y < dst.top || y >= dst.bottom) {
    return false;
  }
  *fx = (float)(x - dst.left) / (float)(dst.right - dst.left);
  *fy = (float)(y - dst.top) / (float)(dst.bottom - dst.top);
  return true;
}

void SendPointer(const char* verb, float fx, float fy) {
  char line[96];
  snprintf(line, sizeof(line), "%s %.4f %.4f", verb, fx, fy);
  fp::SendToPhone(line);
}

POINT g_press_point = {0, 0};
uint64_t g_press_ms = 0;
std::wstring g_typed;

// Everything is drawn into this and copied to the window in one BitBlt.
// Painting straight to the window shows the blanked background between the
// fill and the picture on every frame, which reads as the picture blinking.
struct BackBuffer {
  HDC dc = nullptr;
  HBITMAP bitmap = nullptr;
  HGDIOBJ previous = nullptr;
  int width = 0;
  int height = 0;

  bool Ensure(HWND hwnd, int w, int h) {
    if (w <= 0 || h <= 0) return false;
    if (dc && w == width && h == height) return true;
    Release();
    HDC window = GetDC(hwnd);
    dc = CreateCompatibleDC(window);
    bitmap = CreateCompatibleBitmap(window, w, h);
    if (dc && bitmap) previous = SelectObject(dc, bitmap);
    ReleaseDC(hwnd, window);
    width = w;
    height = h;
    return dc != nullptr && bitmap != nullptr;
  }

  void Release() {
    if (dc) {
      if (previous) SelectObject(dc, previous);
      DeleteDC(dc);
      dc = nullptr;
      previous = nullptr;
    }
    if (bitmap) {
      DeleteObject(bitmap);
      bitmap = nullptr;
    }
    width = 0;
    height = 0;
  }
};

BackBuffer g_back;

// Keystrokes are collected and sent as one block: the phone writes them into
// the focused field with ACTION_SET_TEXT, which replaces the text rather than
// inserting, so one call per word keeps the caret where the user expects.
void FlushTyped() {
  if (g_typed.empty()) return;
  std::string utf8 = fp::WideToUtf8(g_typed);
  fp::SendToPhone("TEXT " + fp::Base64Encode(utf8));
  g_typed.clear();
  if (g_app.hwnd) KillTimer(g_app.hwnd, 2);
}

const wchar_t kClassName[] = L"finnPhoneWindow";
const wchar_t kTitleBase[] = L"finnPhone";

enum MenuId {
  kIdDisconnect = 100,
  kIdQuit,
  kIdFullscreen,
  kIdFit,
  kIdActual,
  kIdSendKeyframe,
  kIdNewPin,
  kIdAbout,
  kIdOpenLog,
  kIdBack,
  kIdHome,
  kIdRecents,
  kIdMinimizeToTray,
  kIdTrayBehaviour,
  kIdCopyFromPhone,
  kIdPasteToPhone,
  kIdShowWindow,
  kIdTrayQuit,
};

WINDOWPLACEMENT g_saved_placement = {sizeof(WINDOWPLACEMENT)};
DWORD g_saved_style = 0;
HMENU g_menu = nullptr;

// ---------------------------------------------------------------- tray

NOTIFYICONDATAW g_tray = {};
bool g_tray_added = false;

void ShowFromTray(HWND hwnd) {
  ShowWindow(hwnd, SW_SHOW);
  ShowWindow(hwnd, SW_RESTORE);
  SetForegroundWindow(hwnd);
  InvalidateRect(hwnd, nullptr, TRUE);
}

void AddTrayIcon(HWND hwnd) {
  g_tray.cbSize = sizeof(g_tray);
  g_tray.hWnd = hwnd;
  g_tray.uID = 1;
  g_tray.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
  g_tray.uCallbackMessage = WM_APP_TRAY;
  g_tray.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  lstrcpynW(g_tray.szTip, L"finnPhone", ARRAYSIZE(g_tray.szTip));
  g_tray_added = Shell_NotifyIconW(NIM_ADD, &g_tray) != FALSE;
  fp::LogLine("tray: icon %s", g_tray_added ? "added" : "failed");
}

void RemoveTrayIcon() {
  if (!g_tray_added) return;
  Shell_NotifyIconW(NIM_DELETE, &g_tray);
  g_tray_added = false;
}

void ShowTrayMenu(HWND hwnd) {
  HMENU menu = CreatePopupMenu();
  bool visible = IsWindowVisible(hwnd) != FALSE;
  AppendMenuW(menu, MF_STRING | (visible ? 0 : MF_DEFAULT),
              visible ? kIdMinimizeToTray : kIdShowWindow,
              visible ? L"Minimize to tray" : L"Show finnPhone");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING | (g_app.settings.minimize_to_tray ? MF_CHECKED : 0),
              kIdTrayBehaviour, L"Minimise button hides to the tray");
  AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(menu, MF_STRING, kIdTrayQuit, L"Exit");

  POINT cursor;
  GetCursorPos(&cursor);
  SetForegroundWindow(hwnd);
  TrackPopupMenu(menu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN, cursor.x, cursor.y, 0,
                 hwnd, nullptr);
  DestroyMenu(menu);
  PostMessageW(hwnd, WM_NULL, 0, 0);
}

// ---------------------------------------------------------------- clipboard

// The phone writes text into whatever field has focus; that is the only place
// an app may put it without an input method of its own.
void PasteToPhone() {
  std::string text = fp::ReadClipboardUtf8(g_app.hwnd);
  if (text.empty()) return;
  fp::SendToPhone("TEXT " + fp::Base64Encode(text));
}

// The phone cannot let an app read its clipboard in the background, so "copy"
// means "send me the text of the field you are in".
void CopyFromPhone() { fp::SendToPhone("COPY"); }

// ---------------------------------------------------------------- window size

// The picture has one shape. Keeping the window in that shape means no black
// bars, and dragging any edge keeps it useful.
void MatchPictureAspect(HWND hwnd) {
  int fw = 0, fh = 0;
  if (!g_app.surface.Size(&fw, &fh) || fw <= 0 || fh <= 0) return;

  RECT client, window;
  GetClientRect(hwnd, &client);
  GetWindowRect(hwnd, &window);
  // A minimised window has no client area; the next WM_SIZE will try again.
  if (client.right <= 0 || client.bottom <= 0) return;

  int chrome_w = (window.right - window.left) - client.right;
  int chrome_h = (window.bottom - window.top) - client.bottom;

  int want_h = client.bottom;
  if (want_h < 240) want_h = 240;
  int want_w = (int)((double)want_h * fw / fh + 0.5);
  if (want_w < 180) want_w = 180;
  if (want_w == client.right) return;

  SetWindowPos(hwnd, nullptr, 0, 0, want_w + chrome_w, want_h + chrome_h,
               SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
}

// ---------------------------------------------------------------- fonts

void DestroyFonts() {
  if (g_app.font_big) {
    DeleteObject(g_app.font_big);
    g_app.font_big = nullptr;
  }
  if (g_app.font_small) {
    DeleteObject(g_app.font_small);
    g_app.font_small = nullptr;
  }
}

HFONT MakeFont(int points, int weight) {
  LOGFONTW lf = {};
  lf.lfHeight = -MulDiv(points, (int)g_app.dpi, 72);
  lf.lfWeight = weight;
  lf.lfQuality = CLEARTYPE_QUALITY;
  lstrcpynW(lf.lfFaceName, L"Segoe UI", LF_FACESIZE);
  return CreateFontIndirectW(&lf);
}

void CreateFonts() {
  DestroyFonts();
  g_app.font_big = MakeFont(26, FW_SEMIBOLD);
  g_app.font_small = MakeFont(11, FW_NORMAL);
}

// ---------------------------------------------------------------- painting

std::wstring FormatBytes(uint64_t bytes) {
  wchar_t text[64];
  double mb = (double)bytes / (1024.0 * 1024.0);
  if (mb >= 1024.0) {
    swprintf(text, 64, L"%.2f GB", mb / 1024.0);
  } else if (mb >= 1.0) {
    swprintf(text, 64, L"%.1f MB", mb);
  } else {
    swprintf(text, 64, L"%.0f kB", (double)bytes / 1024.0);
  }
  return text;
}

void DrawCentered(HDC dc, RECT* area, const std::wstring& text, HFONT font,
                  COLORREF color) {
  HGDIOBJ old = SelectObject(dc, font);
  SetTextColor(dc, color);
  RECT r = *area;
  DrawTextW(dc, text.c_str(), -1, &r, DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
  SelectObject(dc, old);
}

std::wstring ComputerNameWide() {
  wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
  DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
  if (!GetComputerNameW(name, &len)) return L"PC";
  return name;
}

void PaintIdle(HDC dc, const RECT& rc) {
  std::string device;
  bool live = false;
  {
    std::lock_guard<std::mutex> lock(g_app.state_mu);
    device = g_app.device;
    live = g_app.session_live;
  }

  int cx = rc.right / 2;
  int y = rc.top + (rc.bottom - rc.top) / 4;
  RECT line{cx - 380, y, cx + 380, y + 80};

  DrawCentered(dc, &line, L"finnPhone", g_app.font_big, RGB(238, 238, 242));
  y += MulDiv(46, (int)g_app.dpi, 96);

  line = {cx - 380, y, cx + 380, y + 30};
  DrawCentered(dc, &line, FINNPHONE_VERSION_WIDE, g_app.font_small,
               RGB(130, 130, 140));
  y += MulDiv(28, (int)g_app.dpi, 96);

  if (live) {
    line = {cx - 480, y, cx + 480, y + 40};
    DrawCentered(dc, &line, L"Connected to " + fp::Utf8ToWide(device),
                 g_app.font_big, RGB(120, 210, 150));
    y += MulDiv(50, (int)g_app.dpi, 96);
    line = {cx - 480, y, cx + 480, y + 30};
    DrawCentered(dc, &line, L"Waiting for the picture\u2026", g_app.font_small,
                 RGB(150, 150, 160));
  } else {
    line = {cx - 480, y, cx + 480, y + 30};
    DrawCentered(dc, &line, L"PIN", g_app.font_small, RGB(150, 150, 160));
    y += MulDiv(22, (int)g_app.dpi, 96);

    line = {cx - 480, y, cx + 480, y + 90};
    DrawCentered(dc, &line, fp::Utf8ToWide(g_app.settings.pin), g_app.font_big,
                 RGB(120, 210, 150));
    y += MulDiv(58, (int)g_app.dpi, 96);

    line = {cx - 480, y, cx + 480, y + 30};
    DrawCentered(dc, &line, L"This computer: " + ComputerNameWide(),
                 g_app.font_small, RGB(200, 200, 210));
    y += MulDiv(34, (int)g_app.dpi, 96);

    fp::AdbState adb = fp::AdbSnapshot();
    if (!adb.message.empty()) {
      line = {cx - 520, y, cx + 520, y + 30};
      COLORREF colour = RGB(150, 150, 160);
      if (adb.status == "ready") colour = RGB(120, 210, 150);
      if (adb.status == "unauthorized") colour = RGB(230, 190, 110);
      DrawCentered(dc, &line, fp::Utf8ToWide(adb.message), g_app.font_small,
                   colour);
      y += MulDiv(34, (int)g_app.dpi, 96);
    }

    if (fp::ProxyBytesDown() > 0 || fp::ProxyBytesUp() > 0) {
      line = {cx - 520, y, cx + 520, y + 30};
      std::wstring stats =
          L"Through the computer: " + FormatBytes(fp::ProxyBytesDown()) +
          L" down, " + FormatBytes(fp::ProxyBytesUp()) + L" up";
      DrawCentered(dc, &line, stats, g_app.font_small, RGB(120, 210, 150));
      y += MulDiv(34, (int)g_app.dpi, 96);
    }

    line = {cx - 520, y, cx + 520, y + 60};
    DrawCentered(dc,
                 &line,
                 L"Open finnPhone on your phone and pick this computer.",
                 g_app.font_small, RGB(150, 150, 160));
  }
}

void PaintWindow(HWND hwnd) {
  PAINTSTRUCT ps;
  HDC dc = BeginPaint(hwnd, &ps);
  RECT rc;
  GetClientRect(hwnd, &rc);

  if (!g_back.Ensure(hwnd, rc.right - rc.left, rc.bottom - rc.top)) {
    EndPaint(hwnd, &ps);
    return;
  }
  HDC target = g_back.dc;

  HBRUSH bg = CreateSolidBrush(RGB(18, 18, 20));
  FillRect(target, &rc, bg);
  DeleteObject(bg);
  SetBkMode(target, TRANSPARENT);

  fp::Frame frame;
  if (g_app.surface.Copy(frame) && frame.width > 0 && frame.height > 0) {
    RECT dst = FrameRect(rc, frame.width, frame.height);

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = frame.width;
    bi.bmiHeader.biHeight = -frame.height;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    SetStretchBltMode(target, HALFTONE);
    SetBrushOrgEx(target, 0, 0, nullptr);
    StretchDIBits(target, dst.left, dst.top, dst.right - dst.left,
                  dst.bottom - dst.top, 0, 0, frame.width, frame.height,
                  frame.bgra.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
  } else {
    PaintIdle(target, rc);
  }

  BitBlt(dc, 0, 0, rc.right, rc.bottom, target, 0, 0, SRCCOPY);
  EndPaint(hwnd, &ps);
}

// ---------------------------------------------------------------- window

void UpdateTitle(HWND hwnd) {
  std::string device;
  {
    std::lock_guard<std::mutex> lock(g_app.state_mu);
    device = g_app.device;
  }
  std::wstring title = kTitleBase;
  title += L" ";
  title += FINNPHONE_VERSION_WIDE;
  if (!device.empty()) {
    title += L"  \u2014  ";
    title += fp::Utf8ToWide(device);
  }
  SetWindowTextW(hwnd, title.c_str());
}

void ToggleFullscreen(HWND hwnd) {
  if (!g_app.fullscreen) {
    g_saved_style = (DWORD)GetWindowLongPtrW(hwnd, GWL_STYLE);
    GetWindowPlacement(hwnd, &g_saved_placement);

    MONITORINFO mi = {sizeof(mi)};
    GetMonitorInfoW(MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST), &mi);

    SetMenu(hwnd, nullptr);
    SetWindowLongPtrW(hwnd, GWL_STYLE,
                      (LONG_PTR)((g_saved_style & ~WS_OVERLAPPEDWINDOW) |
                                 WS_POPUP));
    SetWindowPos(hwnd, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top,
                 mi.rcMonitor.right - mi.rcMonitor.left,
                 mi.rcMonitor.bottom - mi.rcMonitor.top,
                 SWP_FRAMECHANGED | SWP_NOOWNERZORDER);
    g_app.fullscreen = true;
  } else {
    SetWindowLongPtrW(hwnd, GWL_STYLE, (LONG_PTR)g_saved_style);
    SetMenu(hwnd, g_menu);
    SetWindowPlacement(hwnd, &g_saved_placement);
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0,
                 SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);
    g_app.fullscreen = false;
  }
  InvalidateRect(hwnd, nullptr, TRUE);
}

HMENU BuildMenu() {
  HMENU menu = CreateMenu();

  HMENU file = CreatePopupMenu();
  AppendMenuW(file, MF_STRING, kIdDisconnect, L"&Disconnect");
  AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(file, MF_STRING, kIdMinimizeToTray, L"Minimise to &tray");
  AppendMenuW(file, MF_STRING, kIdTrayBehaviour,
              L"Minimise button hides to the tray");
  CheckMenuItem(file, kIdTrayBehaviour,
                MF_BYCOMMAND | (g_app.settings.minimize_to_tray ? MF_CHECKED
                                                               : MF_UNCHECKED));
  AppendMenuW(file, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(file, MF_STRING, kIdQuit, L"E&xit");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)file, L"&File");

  HMENU view = CreatePopupMenu();
  AppendMenuW(view, MF_STRING, kIdFullscreen, L"&Full screen\tF11");
  AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(view, MF_STRING, kIdFit, L"Fit window to &picture");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)view, L"&View");

  HMENU phone = CreatePopupMenu();
  AppendMenuW(phone, MF_STRING, kIdBack, L"&Back");
  AppendMenuW(phone, MF_STRING, kIdHome, L"&Home");
  AppendMenuW(phone, MF_STRING, kIdRecents, L"Recent &apps");
  AppendMenuW(phone, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(phone, MF_STRING, kIdCopyFromPhone, L"&Copy from phone\tCtrl+C");
  AppendMenuW(phone, MF_STRING, kIdPasteToPhone, L"&Paste to phone\tCtrl+V");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)phone, L"&Phone");

  HMENU conn = CreatePopupMenu();
  AppendMenuW(conn, MF_STRING, kIdSendKeyframe, L"Request &keyframe");
  AppendMenuW(conn, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(conn, MF_STRING, kIdNewPin, L"New &PIN\u2026");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)conn, L"&Connection");

  HMENU help = CreatePopupMenu();
  AppendMenuW(help, MF_STRING, kIdOpenLog, L"Open &log file");
  AppendMenuW(help, MF_STRING, kIdAbout, L"&About finnPhone");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)help, L"&Help");

  return menu;
}

void NewPin(HWND hwnd) {
  std::string pin;
  for (int i = 0; i < 6; ++i) pin += (char)('0' + (rand() % 10));
  g_app.settings.pin = pin;
  fp::SaveSettings(g_app.settings);
  fp::LogLine("pin regenerated");
  InvalidateRect(hwnd, nullptr, TRUE);
}

void ShowAbout(HWND hwnd) {
  std::wstring text = L"finnPhone ";
  text += FINNPHONE_VERSION_WIDE;
  text +=
      L"\n\nMirrors this phone's screen and gives it this computer's internet, "
      L"over a cable or the local network.\n\nLog: ";
  text += fp::Utf8ToWide(fp::AppDataPathUtf8("finnPhone.log"));
  MessageBoxW(hwnd, text.c_str(), L"About finnPhone", MB_OK | MB_ICONINFORMATION);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE:
      return 0;

    case WM_SIZE:
      // The client area is the picture's only guide, so any resize settles to
      // the picture's shape. MatchPictureAspect does nothing when it already
      // matches, which is what stops this from looping.
      MatchPictureAspect(hwnd);
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;

    case WM_ERASEBKGND:
      return 1;

    case WM_PAINT:
      PaintWindow(hwnd);
      return 0;

    case WM_GETMINMAXINFO: {
      auto* mmi = (MINMAXINFO*)lParam;
      // Small enough that the picture's own shape decides the width; the fit
      // in WM_SIZE was being clamped by a 480 px minimum before.
      mmi->ptMinTrackSize.x = 220;
      mmi->ptMinTrackSize.y = 240;
      return 0;
    }

    case WM_DPICHANGED: {
      g_app.dpi = HIWORD(wParam);
      CreateFonts();
      auto* suggested = (RECT*)lParam;
      SetWindowPos(hwnd, nullptr, suggested->left, suggested->top,
                   suggested->right - suggested->left,
                   suggested->bottom - suggested->top,
                   SWP_NOZORDER | SWP_NOACTIVATE);
      InvalidateRect(hwnd, nullptr, TRUE);
      return 0;
    }

    case WM_APP_SESSION:
      UpdateTitle(hwnd);
      InvalidateRect(hwnd, nullptr, TRUE);
      return 0;

    case WM_APP_FRAME:
      {
        static int last_w = 0, last_h = 0;
        int fw = 0, fh = 0;
        if (g_app.surface.Size(&fw, &fh) && (fw != last_w || fh != last_h)) {
          last_w = fw;
          last_h = fh;
          MatchPictureAspect(hwnd);
        }
      }
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;

    case WM_TIMER:
      // Keeps the idle screen honest: the cable status and the tether counter
      // move without anything else prompting a repaint.
      if (wParam == 2) {
        FlushTyped();
        return 0;
      }
      if (g_app.surface.Empty()) InvalidateRect(hwnd, nullptr, FALSE);
      return 0;

    case WM_LBUTTONDOWN: {
      float fx = 0, fy = 0;
      int x = GET_X_LPARAM(lParam);
      int y = GET_Y_LPARAM(lParam);
      if (NormalizedPoint(x, y, &fx, &fy)) {
        g_press_point.x = x;
        g_press_point.y = y;
        g_press_ms = fp::NowMs();
        SetCapture(hwnd);
      }
      return 0;
    }

    case WM_LBUTTONUP: {
      if (GetCapture() == hwnd) ReleaseCapture();
      int x = GET_X_LPARAM(lParam);
      int y = GET_Y_LPARAM(lParam);
      float fx1 = 0, fy1 = 0, fx2 = 0, fy2 = 0;
      if (!NormalizedPoint(g_press_point.x, g_press_point.y, &fx1, &fy1)) return 0;
      if (!NormalizedPoint(x, y, &fx2, &fy2)) {
        fx2 = fx1;
        fy2 = fy1;
      }
      uint64_t held = fp::NowMs() - g_press_ms;
      int dx = x - g_press_point.x;
      int dy = y - g_press_point.y;
      bool moved = (dx * dx + dy * dy) > 64;
      if (!moved && held < 400) {
        SendPointer("TAP", fx1, fy1);
      } else {
        char line[128];
        long long ms = (long long)(held < 80 ? 80 : held);
        snprintf(line, sizeof(line), "SWIPE %.4f %.4f %.4f %.4f %lld", fx1, fy1,
                 fx2, fy2, ms);
        fp::SendToPhone(line);
      }
      return 0;
    }

    case WM_MOUSEWHEEL: {
      POINT p{GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam)};
      ScreenToClient(hwnd, &p);
      float fx = 0, fy = 0;
      if (NormalizedPoint(p.x, p.y, &fx, &fy)) {
        float amount = -(float)GET_WHEEL_DELTA_WPARAM(wParam) / 120.0f;
        char line[128];
        snprintf(line, sizeof(line), "SCROLL %.4f %.4f %.2f", fx, fy, amount);
        fp::SendToPhone(line);
      }
      return 0;
    }

    case WM_CHAR: {
      wchar_t ch = (wchar_t)wParam;
      if (ch == L'\r' || ch == L'\n') {
        FlushTyped();
        return 0;
      }
      if (ch == L'\b') {
        if (!g_typed.empty()) g_typed.pop_back();
        return 0;
      }
      if (ch < 32 || ch == 127) return 0;
      g_typed.push_back(ch);
      SetTimer(hwnd, 2, 400, nullptr);
      return 0;
    }

    case WM_SETCURSOR:
      if (g_app.fullscreen && LOWORD(lParam) == HTCLIENT) {
        SetCursor(nullptr);
        return TRUE;
      }
      break;

    case WM_KEYDOWN:
      if (GetKeyState(VK_CONTROL) & 0x8000) {
        if (wParam == 'V') {
          PasteToPhone();
          return 0;
        }
        if (wParam == 'C') {
          CopyFromPhone();
          return 0;
        }
      }
      if (wParam == VK_F11) {
        ToggleFullscreen(hwnd);
        return 0;
      }
      if (wParam == VK_ESCAPE && g_app.fullscreen) {
        ToggleFullscreen(hwnd);
        return 0;
      }
      break;

    case WM_SYSCOMMAND:
      if ((wParam & 0xFFF0) == SC_MINIMIZE && g_app.settings.minimize_to_tray) {
        ShowWindow(hwnd, SW_HIDE);
        return 0;
      }
      break;

    case WM_APP_TRAY:
      if (lParam == WM_LBUTTONDBLCLK) {
        ShowFromTray(hwnd);
      } else if (lParam == WM_RBUTTONUP || lParam == WM_CONTEXTMENU) {
        ShowTrayMenu(hwnd);
      }
      return 0;

    case WM_SIZING: {
      // One shape, whatever edge is dragged: side drags change the height too,
      // so the picture never gains bars.
      int fw = 0, fh = 0;
      if (!g_app.surface.Size(&fw, &fh) || fw <= 0 || fh <= 0) break;

      RECT client, window;
      GetClientRect(hwnd, &client);
      GetWindowRect(hwnd, &window);
      int chrome_w = (window.right - window.left) - client.right;
      int chrome_h = (window.bottom - window.top) - client.bottom;

      RECT* r = (RECT*)lParam;
      int w = (r->right - r->left) - chrome_w;
      int h = (r->bottom - r->top) - chrome_h;
      if (w < 120) w = 120;
      if (h < 120) h = 120;
      double aspect = (double)fw / fh;

      if (wParam == WMSZ_LEFT || wParam == WMSZ_RIGHT) {
        h = (int)(w / aspect + 0.5);
      } else {
        w = (int)(h * aspect + 0.5);
      }

      if (wParam == WMSZ_LEFT || wParam == WMSZ_TOPLEFT ||
          wParam == WMSZ_BOTTOMLEFT) {
        r->left = r->right - (w + chrome_w);
      } else {
        r->right = r->left + (w + chrome_w);
      }
      if (wParam == WMSZ_TOP || wParam == WMSZ_TOPLEFT ||
          wParam == WMSZ_TOPRIGHT) {
        r->top = r->bottom - (h + chrome_h);
      } else {
        r->bottom = r->top + (h + chrome_h);
      }
      return TRUE;
    }

    case WM_COMMAND:
      switch (LOWORD(wParam)) {
        case kIdQuit:
          PostMessageW(hwnd, WM_CLOSE, 0, 0);
          return 0;
        case kIdFullscreen:
          ToggleFullscreen(hwnd);
          return 0;
        case kIdFit:
          MatchPictureAspect(hwnd);
          InvalidateRect(hwnd, nullptr, TRUE);
          return 0;
        case kIdActual:
          g_app.settings.fit_window = false;
          g_app.settings.scale_percent = 100;
          fp::SaveSettings(g_app.settings);
          InvalidateRect(hwnd, nullptr, TRUE);
          return 0;
        case kIdDisconnect:
          fp::DisconnectSession();
          return 0;
        case kIdSendKeyframe:
          fp::RequestKeyframe();
          return 0;
        case kIdBack:
          fp::SendToPhone("KEY back");
          return 0;
        case kIdHome:
          fp::SendToPhone("KEY home");
          return 0;
        case kIdRecents:
          fp::SendToPhone("KEY recents");
          return 0;
        case kIdMinimizeToTray:
          ShowWindow(hwnd, SW_HIDE);
          return 0;
        case kIdShowWindow:
          ShowFromTray(hwnd);
          return 0;
        case kIdTrayBehaviour:
          g_app.settings.minimize_to_tray = !g_app.settings.minimize_to_tray;
          fp::SaveSettings(g_app.settings);
          CheckMenuItem(GetMenu(hwnd), kIdTrayBehaviour,
                        MF_BYCOMMAND |
                            (g_app.settings.minimize_to_tray ? MF_CHECKED
                                                             : MF_UNCHECKED));
          return 0;
        case kIdTrayQuit:
          PostMessageW(hwnd, WM_CLOSE, 0, 0);
          return 0;
        case kIdCopyFromPhone:
          CopyFromPhone();
          return 0;
        case kIdPasteToPhone:
          PasteToPhone();
          return 0;
        case kIdNewPin:
          NewPin(hwnd);
          return 0;
        case kIdOpenLog:
          ShellExecuteW(nullptr, L"open", L"notepad.exe",
                        fp::Utf8ToWide(fp::AppDataPathUtf8("finnPhone.log"))
                            .c_str(),
                        nullptr, SW_SHOWNORMAL);
          return 0;
        case kIdAbout:
          ShowAbout(hwnd);
          return 0;
        default:
          return 0;
      }

    case WM_CLOSE:
      fp::SaveSettings(g_app.settings);
      DestroyWindow(hwnd);
      return 0;

    case WM_DESTROY:
      g_back.Release();
      RemoveTrayIcon();
      PostQuitMessage(0);
      return 0;
  }
  return DefWindowProcW(hwnd, msg, wParam, lParam);
}

// ---------------------------------------------------------------- selftest

void AttachConsoleOutput() {
  if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
  (void)freopen("CONOUT$", "w", stdout);
  (void)freopen("CONOUT$", "w", stderr);
}

bool AlmostEqual(int a, int b, int tolerance) {
  int d = a - b;
  if (d < 0) d = -d;
  return d <= tolerance;
}

bool RunSelfTest() {
  AttachConsoleOutput();
  int failures = 0;

  FILE* report = nullptr;
  std::string report_path = fp::AppDataPathUtf8("selftest.txt");
  if (!report_path.empty()) report = fopen(report_path.c_str(), "wb");

  auto out = [&](const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    if (report) {
      va_start(args, fmt);
      vfprintf(report, fmt, args);
      va_end(args);
      fflush(report);
    }
  };

  auto check = [&](const char* name, bool ok) {
    out("  %-40s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok) ++failures;
  };

  out("finnPhone %s self test\n\n", FINNPHONE_VERSION_UTF8);

  // Encoding round trips.
  std::string sample = "finnPhone \xE2\x9C\x93 test";
  check("base64 round trip",
        fp::Base64Decode(fp::Base64Encode(sample)) == sample);
  check("hex round trip",
        fp::HexToBytes(fp::HexEncode(sample)) == sample);

  // A published HMAC vector, so the token check is known to be SHA-256 HMAC
  // and not something that merely looks like it.
  check("hmac-sha256 vector",
        fp::HmacSha256Hex("key",
                          "The quick brown fox jumps over the lazy dog") ==
            "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");

  // Colour conversion: limited-range black and white.
  {
    const int w = 4, h = 4;
    std::vector<uint8_t> y((size_t)w * h, 16);
    std::vector<uint8_t> uv((size_t)w * h / 2, 128);
    std::vector<uint8_t> bgra;
    fp::Nv12ToBgra(y.data(), w, uv.data(), w, w, h, bgra);
    bool black = bgra.size() == (size_t)w * h * 4 &&
                 AlmostEqual(bgra[0], 0, 1) && AlmostEqual(bgra[1], 0, 1) &&
                 AlmostEqual(bgra[2], 0, 1) && bgra[3] == 255;

    std::fill(y.begin(), y.end(), (uint8_t)235);
    fp::Nv12ToBgra(y.data(), w, uv.data(), w, w, h, bgra);
    bool white = AlmostEqual(bgra[0], 255, 1) &&
                 AlmostEqual(bgra[1], 255, 1) && AlmostEqual(bgra[2], 255, 1);
    check("nv12 black", black);
    check("nv12 white", white);
  }

  // Settings: shapes, not values.
  {
    bool pin_ok = g_app.settings.pin.size() == 6;
    for (char c : g_app.settings.pin) {
      if (c < '0' || c > '9') pin_ok = false;
    }
    bool token_ok = g_app.settings.token.size() == 64 &&
                    fp::HexToBytes(g_app.settings.token).size() == 32;
    check("settings: pin is six digits", pin_ok);
    check("settings: token is 32 bytes", token_ok);
  }

  // End to end over a real socket: hello with the PIN, get a token, report the
  // screen size, then hang up and confirm the session goes away.
  {
    int port = 0;
    bool started = fp::StartControlServerOnly(0, &port);
    check("control: listener starts", started);
    if (started) {
      SOCKET raw = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      sockaddr_in addr = {};
      addr.sin_family = AF_INET;
      addr.sin_port = htons((u_short)port);
      inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
      bool connected =
          connect(raw, (sockaddr*)&addr, sizeof(addr)) == 0;
      check("control: client connects", connected);

      if (connected) {
        fp::Conn conn(raw);
        std::string nonce = fp::RandomHex(16);
        conn.WriteLine("HELLO 1 " + fp::Base64Encode("Self Test") + " " + nonce +
                       " pin:" + g_app.settings.pin);
        std::string reply;
        bool got = conn.ReadLine(reply, 4000);
        check("control: welcome",
              got && fp::StartsWith(reply, "WELCOME 1 "));
        check("control: token handed out",
              reply.find(" TOKEN ") != std::string::npos);
        check("control: session is live", fp::HasSession());
        check("control: device name", fp::CurrentDevice() == "Self Test");

        conn.WriteLine("SIZE 1080 2408 0 440");
        Sleep(150);

        // The tether is the point of the program, so it gets a real test: a
        // SOCKS5 login as the live session, a CONNECT relayed to an echo
        // server, and a UDP datagram through hev's UDP-in-TCP framing.
        auto sid_fields = fp::SplitWs(reply);
        std::string sid = sid_fields.size() > 2 ? sid_fields[2] : "";
        check("tether: session id for the proxy", sid.size() == 32);

        int echo_port = 0;
        SOCKET echo_listener = fp::ListenTcp(0, &echo_port);
        std::thread echo_thread([echo_listener]() {
          SOCKET c = accept(echo_listener, nullptr, nullptr);
          if (c != INVALID_SOCKET) {
            char buffer[256];
            int n = recv(c, buffer, sizeof(buffer), 0);
            if (n > 0) send(c, buffer, n, 0);
            closesocket(c);
          }
          closesocket(echo_listener);
        });

        int proxy_port = 0;
        bool proxy_started = fp::ProxyStart(0, &proxy_port);
        check("tether: proxy listens", proxy_started);

        if (proxy_started) {
          SOCKET raw_proxy = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
          sockaddr_in addr = {};
          addr.sin_family = AF_INET;
          addr.sin_port = htons((u_short)proxy_port);
          inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
          bool connected_proxy =
              connect(raw_proxy, (sockaddr*)&addr, sizeof(addr)) == 0;
          check("tether: proxy accepts", connected_proxy);

          if (connected_proxy) {
            fp::Conn p(raw_proxy);
            uint8_t greeting[3] = {0x05, 0x01, 0x02};
            p.WriteAll(greeting, sizeof(greeting));
            uint8_t method[2] = {0, 0};
            p.ReadExact(method, 2, 3000);
            check("tether: username/password method",
                  method[0] == 0x05 && method[1] == 0x02);

            uint8_t auth[2] = {0x01, (uint8_t)sid.size()};
            p.WriteAll(auth, sizeof(auth));
            p.WriteAll(sid.data(), sid.size());
            uint8_t pass_len = 1;
            p.WriteAll(&pass_len, 1);
            p.WriteAll("x", 1);
            uint8_t auth_reply[2] = {0, 1};
            p.ReadExact(auth_reply, 2, 3000);
            check("tether: session id accepted", auth_reply[1] == 0x00);

            uint8_t request[10] = {0x05, 0x01, 0x00, 0x01, 127, 0, 0, 1,
                                   (uint8_t)(echo_port >> 8),
                                   (uint8_t)(echo_port & 0xFF)};
            p.WriteAll(request, sizeof(request));
            uint8_t reply_bytes[10] = {0};
            p.ReadExact(reply_bytes, sizeof(reply_bytes), 3000);
            check("tether: connect granted", reply_bytes[1] == 0x00);

            p.WriteAll("hello", 5);
            char back[5] = {0};
            bool echoed = p.ReadExact(back, 5, 3000);
            check("tether: bytes relayed",
                  echoed && memcmp(back, "hello", 5) == 0);

            p.Close();
          }
          fp::ProxyStop();
        }
        if (echo_thread.joinable()) echo_thread.join();

        // UDP through the same kind of tunnel the phone opens.
        {
          SOCKET udp_echo = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
          sockaddr_in local = {};
          local.sin_family = AF_INET;
          local.sin_port = 0;
          inet_pton(AF_INET, "127.0.0.1", &local.sin_addr);
          bind(udp_echo, (sockaddr*)&local, sizeof(local));
          int len = sizeof(local);
          getsockname(udp_echo, (sockaddr*)&local, &len);
          int udp_port = ntohs(local.sin_port);

          std::thread udp_thread([udp_echo]() {
            char buffer[512];
            sockaddr_in from = {};
            int from_len = sizeof(from);
            int n = recvfrom(udp_echo, buffer, sizeof(buffer), 0,
                             (sockaddr*)&from, &from_len);
            if (n > 0) sendto(udp_echo, buffer, n, 0, (sockaddr*)&from, from_len);
            closesocket(udp_echo);
          });

          int proxy_port = 0;
          if (fp::ProxyStart(0, &proxy_port)) {
            SOCKET raw_proxy = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_port = htons((u_short)proxy_port);
            inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
            if (connect(raw_proxy, (sockaddr*)&addr, sizeof(addr)) == 0) {
              fp::Conn p(raw_proxy);
              uint8_t greeting[3] = {0x05, 0x01, 0x02};
              p.WriteAll(greeting, sizeof(greeting));
              uint8_t method[2] = {0, 0};
              p.ReadExact(method, 2, 3000);
              uint8_t auth[2] = {0x01, (uint8_t)sid.size()};
              p.WriteAll(auth, sizeof(auth));
              p.WriteAll(sid.data(), sid.size());
              uint8_t pass_len = 1;
              p.WriteAll(&pass_len, 1);
              p.WriteAll("x", 1);
              uint8_t auth_reply[2] = {0, 1};
              p.ReadExact(auth_reply, 2, 3000);

              uint8_t request[10] = {0x05, 0x05, 0x00, 0x01, 127, 0, 0, 1,
                                     (uint8_t)(udp_port >> 8),
                                     (uint8_t)(udp_port & 0xFF)};
              p.WriteAll(request, sizeof(request));
              uint8_t reply_bytes[10] = {0};
              p.ReadExact(reply_bytes, sizeof(reply_bytes), 3000);
              check("tether: udp carrier opens", reply_bytes[1] == 0x00);

              uint8_t frame[3 + 7 + 4] = {0x00, 0x04, 0x0A, 0x01, 127, 0, 0, 1,
                                          (uint8_t)(udp_port >> 8),
                                          (uint8_t)(udp_port & 0xFF),
                                          'p', 'o', 'n', 'g'};
              p.WriteAll(frame, sizeof(frame));

              uint8_t head[3] = {0, 0, 0};
              bool got_head = p.ReadExact(head, 3, 3000);
              size_t data_len = ((size_t)head[0] << 8) | head[1];
              size_t address_len = head[2] >= 3 ? head[2] - 3 : 0;
              std::vector<uint8_t> rest(address_len + data_len);
              bool got_rest =
                  !rest.empty() && p.ReadExact(rest.data(), rest.size(), 3000);
              check("tether: udp datagram relayed",
                    got_head && got_rest && data_len == 4 &&
                        memcmp(rest.data() + address_len, "pong", 4) == 0);
              p.Close();
            }
            fp::ProxyStop();
          }
          if (udp_thread.joinable()) udp_thread.join();
        }

        conn.Close();
        for (int i = 0; i < 40 && fp::HasSession(); ++i) Sleep(50);
        check("control: session clears on close", !fp::HasSession());
      } else {
        closesocket(raw);
      }
      fp::StopControlServerOnly();
    }
  }

  out("\n%s\n", failures == 0 ? "all checks passed" : "SOME CHECKS FAILED");
  if (report) fclose(report);
  return failures == 0;
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int show) {
  fp::LogInit();
  CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  // Media Foundation is process wide; the decoder MFTs need it before the
  // server threads start, not when the first frame arrives.
  MFStartup(MF_VERSION, MFSTARTUP_LITE);
  fp::NetInit();

  srand(GetTickCount());
  g_app.settings = fp::LoadSettings();
  g_app.dpi = GetDpiForSystem();
  fp::LogLine("start version %s", FINNPHONE_VERSION_UTF8);

  if (wcsstr(GetCommandLineW(), L"--selftest") != nullptr) {
    bool ok = RunSelfTest();
    MFShutdown();
    fp::NetShutdown();
    CoUninitialize();
    return ok ? 0 : 1;
  }

  CreateFonts();

  WNDCLASSEXW wc = {sizeof(wc)};
  wc.style = CS_HREDRAW | CS_VREDRAW;
  wc.lpfnWndProc = WindowProc;
  wc.hInstance = instance;
  wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
  wc.hbrBackground = nullptr;
  wc.lpszClassName = kClassName;
  wc.hIcon = LoadIconW(nullptr, IDI_APPLICATION);
  wc.hIconSm = wc.hIcon;
  RegisterClassExW(&wc);

  g_menu = BuildMenu();

  std::wstring title = kTitleBase;
  title += L" ";
  title += FINNPHONE_VERSION_WIDE;

  g_app.hwnd = CreateWindowExW(0, kClassName, title.c_str(), WS_OVERLAPPEDWINDOW,
                               CW_USEDEFAULT, CW_USEDEFAULT, 520, 900, nullptr,
                               g_menu, instance, nullptr);
  if (!g_app.hwnd) {
    fp::LogLine("window creation failed (%lu)", GetLastError());
    return 1;
  }

  ShowWindow(g_app.hwnd, show);
  UpdateWindow(g_app.hwnd);
  SetTimer(g_app.hwnd, 1, 1000, nullptr);
  AddTrayIcon(g_app.hwnd);

  if (!fp::StartAllServers()) {
    MessageBoxW(g_app.hwnd,
                L"finnPhone could not open its ports.\n\nAnother copy of "
                L"finnPhone is probably already running, or ports 5321 and "
                L"5322 are in use.",
                L"finnPhone", MB_OK | MB_ICONERROR);
    DestroyWindow(g_app.hwnd);
    fp::NetShutdown();
    CoUninitialize();
    return 1;
  }

  // The cable is a second, independent path: adb reverse makes the phone's
  // 127.0.0.1 reach this program. It runs after the listeners are up, because
  // the tunnel is useless until they are.
  fp::AdbStart();

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  fp::AdbStop();
  fp::StopAllServers();
  DestroyFonts();
  fp::LogLine("exit");
  MFShutdown();
  fp::NetShutdown();
  CoUninitialize();
  return (int)msg.wParam;
}
