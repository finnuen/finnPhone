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

  // The size the picture is drawn at, published by the window for the decoder:
  // the GPU path scales to it, so the blit is one to one.
  std::atomic<int> present_w{0};
  std::atomic<int> present_h{0};

  // The size the stream really is. The window follows this, not the surface:
  // on the GPU path the surface is already scaled to the window, so it cannot
  // tell that the phone changed its picture.
  std::atomic<int> stream_w{0};
  std::atomic<int> stream_h{0};

  // "Sending photo.jpg 45%", shown in the title while a file moves. Guarded by
  // transfer_mu; empty when nothing is transferring.
  std::mutex transfer_mu;
  std::string transfer_text;
};

extern AppState g_app;

#define WM_APP_SESSION (WM_APP + 1)
#define WM_APP_FRAME (WM_APP + 2)
#define WM_APP_TRAY (WM_APP + 3)
#define WM_APP_UPDATE (WM_APP + 4)
#define WM_APP_PICTURE (WM_APP + 5)
#define WM_APP_PICK_DIR (WM_APP + 6)
