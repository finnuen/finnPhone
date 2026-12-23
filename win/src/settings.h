#pragma once

#include <cstdint>
#include <string>

namespace fp {

// Everything the program remembers between launches. One file:
// %LOCALAPPDATA%\finnPhone\settings.ini. Deleting it resets the app, which is
// also what makes a bug report reproducible.
struct Settings {
  int port_control = 5321;
  int port_video = 5322;
  int port_tether = 5323;
  int port_discovery = 5320;
  int port_helper = 5324;
  // Localhost only: the MJPEG stream of the picture, for OBS and the like.
  int port_stream = 5325;

  // Shown in the window, typed once on the phone. Six digits.
  std::string pin;
  // 64 hex characters. A phone that presents the PIN receives this and uses
  // it from then on instead of the PIN.
  std::string token;

  std::string last_device;   // last phone that connected
  bool tether_enabled = true;
  bool fit_window = true;
  bool minimize_to_tray = true;
  bool gpu_decode = true;
  int scale_percent = 100;   // 100 = fit; other values are percentages of 1:1
  uint64_t last_update_epoch = 0;
  // Where files from the phone are saved. Empty asks the first time.
  std::string receive_dir;
};

Settings LoadSettings();
void SaveSettings(const Settings& s);

}  // namespace fp
