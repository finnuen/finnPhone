#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <mfapi.h>

#include <algorithm>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <string>
#include <vector>

#include "adb.h"
#include "app.h"
#include "common.h"
#include "net.h"
#include "servers.h"
#include "surface.h"
#include "version_generated.h"

AppState g_app;

namespace {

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
};

WINDOWPLACEMENT g_saved_placement = {sizeof(WINDOWPLACEMENT)};
DWORD g_saved_style = 0;
HMENU g_menu = nullptr;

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

  HBRUSH bg = CreateSolidBrush(RGB(18, 18, 20));
  FillRect(dc, &rc, bg);
  DeleteObject(bg);
  SetBkMode(dc, TRANSPARENT);

  fp::Frame frame;
  if (g_app.surface.Copy(frame) && frame.width > 0 && frame.height > 0) {
    int cw = rc.right - rc.left;
    int ch = rc.bottom - rc.top;

    double scale;
    if (g_app.settings.fit_window) {
      double sx = (double)cw / (double)frame.width;
      double sy = (double)ch / (double)frame.height;
      scale = sx < sy ? sx : sy;
    } else {
      scale = (double)g_app.settings.scale_percent / 100.0;
    }
    int dw = (int)(frame.width * scale);
    int dh = (int)(frame.height * scale);
    if (dw < 1) dw = 1;
    if (dh < 1) dh = 1;
    int dx = (cw - dw) / 2;
    int dy = (ch - dh) / 2;

    BITMAPINFO bi = {};
    bi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bi.bmiHeader.biWidth = frame.width;
    bi.bmiHeader.biHeight = -frame.height;  // top-down
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    SetStretchBltMode(dc, HALFTONE);
    SetBrushOrgEx(dc, 0, 0, nullptr);
    StretchDIBits(dc, dx, dy, dw, dh, 0, 0, frame.width, frame.height,
                  frame.bgra.data(), &bi, DIB_RGB_COLORS, SRCCOPY);
  } else {
    PaintIdle(dc, rc);
  }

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
  AppendMenuW(file, MF_STRING, kIdQuit, L"E&xit");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)file, L"&File");

  HMENU view = CreatePopupMenu();
  AppendMenuW(view, MF_STRING, kIdFullscreen, L"&Full screen\tF11");
  AppendMenuW(view, MF_SEPARATOR, 0, nullptr);
  AppendMenuW(view, MF_STRING, kIdFit, L"&Fit to window");
  AppendMenuW(view, MF_STRING, kIdActual, L"&Actual size");
  AppendMenuW(menu, MF_POPUP, (UINT_PTR)view, L"&View");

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
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;

    case WM_ERASEBKGND:
      return 1;

    case WM_PAINT:
      PaintWindow(hwnd);
      return 0;

    case WM_GETMINMAXINFO: {
      auto* mmi = (MINMAXINFO*)lParam;
      mmi->ptMinTrackSize.x = 480;
      mmi->ptMinTrackSize.y = 360;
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
      InvalidateRect(hwnd, nullptr, FALSE);
      return 0;

    case WM_SETCURSOR:
      if (g_app.fullscreen && LOWORD(lParam) == HTCLIENT) {
        SetCursor(nullptr);
        return TRUE;
      }
      break;

    case WM_KEYDOWN:
      if (wParam == VK_F11) {
        ToggleFullscreen(hwnd);
        return 0;
      }
      if (wParam == VK_ESCAPE && g_app.fullscreen) {
        ToggleFullscreen(hwnd);
        return 0;
      }
      break;

    case WM_COMMAND:
      switch (LOWORD(wParam)) {
        case kIdQuit:
          PostMessageW(hwnd, WM_CLOSE, 0, 0);
          return 0;
        case kIdFullscreen:
          ToggleFullscreen(hwnd);
          return 0;
        case kIdFit:
          g_app.settings.fit_window = true;
          fp::SaveSettings(g_app.settings);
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
