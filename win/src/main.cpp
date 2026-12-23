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
#include <ctime>
#include <cwchar>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "adb.h"
#include "app.h"
#include "common.h"
#include "file_transfer.h"
#include "idle_screen.h"
#include "net.h"
#include "proxy.h"
#include "servers.h"
#include "stream_server.h"
#include "surface.h"
#include "theme.h"
#include "update_check.h"
#include "version_generated.h"

AppState g_app;

// Defined in selftest.cpp.
bool RunSelfTest();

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
  kIdReceiveDir,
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
  kIdCheckUpdate,
  kIdGpuDecode,
  kIdCamRotate,
  kIdCamCrop,
  kIdCamLens,
  kIdCamZoomIn,
  kIdCamZoomOut,
  kIdCamZoomReset,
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
  g_tray.hIcon = (HICON)LoadImageW(GetModuleHandleW(nullptr), MAKEINTRESOURCEW(101), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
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
  // The stream size, when one has been seen: on the GPU path the surface is
  // already scaled to the window, so it always agrees with the window.
  int fw = g_app.stream_w.load();
  int fh = g_app.stream_h.load();
  if (fw <= 0 || fh <= 0) {
    if (!g_app.surface.Size(&fw, &fh) || fw <= 0 || fh <= 0) return;
  }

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

  HBRUSH bg = CreateSolidBrush(theme::kBackground);
  FillRect(target, &rc, bg);
  DeleteObject(bg);
  SetBkMode(target, TRANSPARENT);

  fp::Frame frame;
  if (g_app.surface.Copy(frame) && frame.width > 0 && frame.height > 0) {
    RECT dst = FrameRect(rc, frame.width, frame.height);
    g_app.present_w.store(dst.right - dst.left);
    g_app.present_h.store(dst.bottom - dst.top);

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
    PaintIdleScreen(target, rc);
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
  {
    std::lock_guard<std::mutex> lock(g_app.transfer_mu);
    if (!g_app.transfer_text.empty()) {
      title += L"  \u2014  ";
      title += fp::Utf8ToWide(g_app.transfer_text);
    }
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
  AppendMenuW(file, MF_STRING, kIdReceiveDir, L"Change save &folder\u2026");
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
  AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(view, MF_STRING, kIdGpuDecode, L"&GPU decoding");
  CheckMenuItem(view, kIdGpuDecode,
                MF_BYCOMMAND | (g_app.settings.gpu_decode ? MF_CHECKED
                                                          : MF_UNCHECKED));
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)view, L"&View");

  HMENU phone = CreatePopupMenu();
  AppendMenuW(phone, MF_STRING, kIdBack, L"&Back");
  AppendMenuW(phone, MF_STRING, kIdHome, L"&Home");
  AppendMenuW(phone, MF_STRING, kIdRecents, L"Recent &apps");
  AppendMenuW(phone, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(phone, MF_STRING, kIdCopyFromPhone, L"&Copy from phone\tCtrl+C");
  AppendMenuW(phone, MF_STRING, kIdPasteToPhone, L"&Paste to phone\tCtrl+V");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)phone, L"&Phone");

  // Framing the camera from here, where the picture is: each item is one
  // command line to the phone, which owns the camera.
  HMENU cam = CreatePopupMenu();
  AppendMenuW(cam, MF_STRING, kIdCamRotate, L"&Rotate the picture\tCtrl+R");
  AppendMenuW(cam, MF_STRING, kIdCamCrop, L"&Crop (full, 16:9, 1:1, 4:3)\tCtrl+K");
  AppendMenuW(cam, MF_STRING, kIdCamLens, L"Switch &lens\tCtrl+L");
  AppendMenuW(cam, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(cam, MF_STRING, kIdCamZoomIn, L"Zoom &in\tCtrl++");
  AppendMenuW(cam, MF_STRING, kIdCamZoomOut, L"Zoom &out\tCtrl+-");
  AppendMenuW(cam, MF_STRING, kIdCamZoomReset, L"Zoom &reset\tCtrl+0");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)cam, L"Ca&mera");

  HMENU conn = CreatePopupMenu();
  AppendMenuW(conn, MF_STRING, kIdSendKeyframe, L"Request &keyframe");
  AppendMenuW(conn, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(conn, MF_STRING, kIdNewPin, L"New &PIN\u2026");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)conn, L"&Connection");

  HMENU help = CreatePopupMenu();
  AppendMenuW(help, MF_STRING, kIdCheckUpdate, L"&Check for updates");
  AppendMenuW(help, MF_SEPARATOR, 0, nullptr);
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
      L"\n\nMirrors this phone's screen or camera, and gives it this computer's "
      L"internet, over a cable or the local network.\n\nLog: ";
  text += fp::Utf8ToWide(fp::AppDataPathUtf8("finnPhone.log"));
  MessageBoxW(hwnd, text.c_str(), L"About finnPhone", MB_OK | MB_ICONINFORMATION);
}

LRESULT CALLBACK WindowProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
  switch (msg) {
    case WM_CREATE:
      // Files dropped on the window go to the phone.
      fp::FileTransferInit(hwnd);
      return 0;

    case WM_DROPFILES:
      fp::HandleDroppedFiles((HDROP)wParam);
      return 0;

    case WM_APP_PICK_DIR:
      fp::AnswerPickFolderRequest(hwnd);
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

    case WM_APP_PICTURE:
      MatchPictureAspect(hwnd);
      InvalidateRect(hwnd, nullptr, TRUE);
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
        if (wParam == 'R') {
          fp::SendToPhone("CAM ROTATE");
          return 0;
        }
        if (wParam == 'K') {
          fp::SendToPhone("CAM CROP");
          return 0;
        }
        if (wParam == 'L') {
          fp::SendToPhone("CAM LENS");
          return 0;
        }
        if (wParam == VK_ADD || wParam == VK_OEM_PLUS) {
          fp::SendToPhone("CAM ZOOMIN");
          return 0;
        }
        if (wParam == VK_SUBTRACT || wParam == VK_OEM_MINUS) {
          fp::SendToPhone("CAM ZOOMOUT");
          return 0;
        }
        if (wParam == '0') {
          fp::SendToPhone("CAM ZOOMRESET");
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

    case WM_APP_UPDATE: {
      std::string tag;
      bool failed = false;
      bool asked = false;
      fp::LastUpdateResult(&tag, &failed, &asked);
      if (failed) {
        // Silent on launch: a firewall, a plane and a GitHub outage look the
        // same, and none of them is the user's problem.
        if (asked) {
          MessageBoxW(hwnd,
                      L"Could not reach GitHub just now. finnPhone keeps working; "
                      L"nothing else was affected.",
                      L"Check for updates", MB_OK | MB_ICONINFORMATION);
        }
        return 0;
      }
      if (fp::VersionIsNewer(tag, FINNPHONE_VERSION_UTF8)) {
        std::wstring text = L"Version " + fp::Utf8ToWide(tag) +
                            L" is available \u2014 this is " FINNPHONE_VERSION_WIDE
                            L".\n\nOpen the download page?";
        if (MessageBoxW(hwnd, text.c_str(), L"Update available",
                        MB_YESNO | MB_ICONINFORMATION) == IDYES) {
          ShellExecuteW(nullptr, L"open",
                        L"https://github.com/finnuen/finnPhone/releases/latest",
                        nullptr, nullptr, SW_SHOWNORMAL);
        }
      } else if (asked) {
        MessageBoxW(hwnd, L"You are up to date (" FINNPHONE_VERSION_WIDE L").",
                    L"Check for updates", MB_OK | MB_ICONINFORMATION);
      }
      return 0;
    }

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
        case kIdReceiveDir:
          fp::ChooseReceiveFolder(hwnd);
          return 0;
        case kIdBack:
          fp::SendToPhone("KEY back");
          return 0;
        case kIdCamRotate:
          fp::SendToPhone("CAM ROTATE");
          return 0;
        case kIdCamCrop:
          fp::SendToPhone("CAM CROP");
          return 0;
        case kIdCamLens:
          fp::SendToPhone("CAM LENS");
          return 0;
        case kIdCamZoomIn:
          fp::SendToPhone("CAM ZOOMIN");
          return 0;
        case kIdCamZoomOut:
          fp::SendToPhone("CAM ZOOMOUT");
          return 0;
        case kIdCamZoomReset:
          fp::SendToPhone("CAM ZOOMRESET");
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
        case kIdCheckUpdate:
          fp::StartUpdateCheck(hwnd, true);
          return 0;
        case kIdGpuDecode:
          g_app.settings.gpu_decode = !g_app.settings.gpu_decode;
          fp::SaveSettings(g_app.settings);
          CheckMenuItem(GetMenu(hwnd), kIdGpuDecode,
                        MF_BYCOMMAND |
                            (g_app.settings.gpu_decode ? MF_CHECKED
                                                       : MF_UNCHECKED));
          MessageBoxW(hwnd,
                      L"Takes effect the next time the phone starts mirroring.",
                      L"GPU decoding", MB_OK | MB_ICONINFORMATION);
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
  wc.hIcon = (HICON)LoadImageW(instance, MAKEINTRESOURCEW(101), IMAGE_ICON, 0, 0, LR_DEFAULTSIZE | LR_SHARED);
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

  // The picture is also served to programs on this computer (OBS, VLC, a
  // browser) as MJPEG on localhost. Its own listener, so a port clash only
  // costs the stream, not the app.
  fp::StartStreamServer(&g_app.surface, g_app.settings.port_stream);

  // The cable is a second, independent path: adb reverse makes the phone's
  // 127.0.0.1 reach this program. It runs after the listeners are up, because
  // the tunnel is useless until they are.
  fp::AdbStart();

  // At most one check a day, after everything else is running: a slow network
  // must not hold up the window.
  {
    uint64_t epoch = (uint64_t)time(nullptr);
    uint64_t last = g_app.settings.last_update_epoch;
    if (last == 0 || (epoch > last && epoch - last >= 24 * 3600)) {
      g_app.settings.last_update_epoch = epoch;
      fp::SaveSettings(g_app.settings);
      fp::StartUpdateCheck(g_app.hwnd, false);
    }
  }

  MSG msg;
  while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
    TranslateMessage(&msg);
    DispatchMessageW(&msg);
  }

  fp::AdbStop();
  fp::StopStreamServer();
  fp::StopAllServers();
  DestroyFonts();
  fp::LogLine("exit");
  MFShutdown();
  fp::NetShutdown();
  CoUninitialize();
  return (int)msg.wParam;
}
