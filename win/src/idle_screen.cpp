#include <windows.h>

#include <string>

#include "adb.h"
#include "app.h"
#include "common.h"
#include "proxy.h"
#include "idle_screen.h"
#include "version_generated.h"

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

void PaintIdleScreen(HDC dc, const RECT& rc) {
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
