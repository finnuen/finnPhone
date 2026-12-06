#pragma once

#include <string>

namespace fp {

// What the cable looks like from the computer's side. The phone reaches the
// PC through an adb reverse tunnel, so the tunnel is the cable as far as the
// phone is concerned: no tunnel, no "USB" entry in its list.
struct AdbState {
  bool adb_found = false;
  std::string serial;    // first device in the "device" state
  std::string status;    // "ready", "unauthorized", "none", "no-adb", ...
  std::string message;   // one line for the window
};

void AdbStart();
void AdbStop();
AdbState AdbSnapshot();

}  // namespace fp
