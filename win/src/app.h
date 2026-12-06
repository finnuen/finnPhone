#pragma once

#include <windows.h>

#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>

#include "settings.h"
#include "surface.h"

struct AppState {
  fp::Settings settings;
  HWND hwnd = nullptr;
  fp::FrameSurface surface;

  // Guards device and session_live; the video thread and the window both read
  // them.
  std::mutex state_mu;

  // Guarded by state_mu.
  std::string device;     // connected phone name, empty when idle
  bool session_live = false;

  bool fullscreen = false;
  UINT dpi = 96;
  HFONT font_big = nullptr;
  HFONT font_small = nullptr;
};

extern AppState g_app;

#define WM_APP_SESSION (WM_APP + 1)
#define WM_APP_FRAME (WM_APP + 2)
#define WM_APP_TRAY (WM_APP + 3)
#define WM_APP_UPDATE (WM_APP + 4)
