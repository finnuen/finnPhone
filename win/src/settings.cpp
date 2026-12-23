#include "settings.h"

#include <windows.h>

#include <cstdlib>

#include "common.h"

namespace fp {
namespace {

std::wstring IniPath() {
  std::wstring dir = AppDataDir();
  if (dir.empty()) return std::wstring();
  return dir + L"\\settings.ini";
}

std::string ReadStr(const wchar_t* section, const wchar_t* key,
                    const std::wstring& file) {
  wchar_t buf[512];
  GetPrivateProfileStringW(section, key, L"", buf, 512, file.c_str());
  return WideToUtf8(buf);
}

int ReadInt(const wchar_t* section, const wchar_t* key, int fallback,
            const std::wstring& file) {
  return (int)GetPrivateProfileIntW(section, key, fallback, file.c_str());
}

void WriteLine(const std::wstring& file, const std::wstring& section,
               const std::wstring& key, const std::wstring& value) {
  WritePrivateProfileStringW(section.c_str(), key.c_str(), value.c_str(),
                             file.c_str());
}

bool LooksLikePin(const std::string& s) {
  if (s.size() != 6) return false;
  for (char c : s) {
    if (c < '0' || c > '9') return false;
  }
  return true;
}

}  // namespace

Settings LoadSettings() {
  Settings s;
  std::wstring file = IniPath();
  if (file.empty()) return s;

  bool created = GetFileAttributesW(file.c_str()) == INVALID_FILE_ATTRIBUTES;

  s.port_control = ReadInt(L"network", L"control_port", s.port_control, file);
  s.port_video = ReadInt(L"network", L"video_port", s.port_video, file);
  s.port_tether = ReadInt(L"network", L"tether_port", s.port_tether, file);
  s.port_discovery =
      ReadInt(L"network", L"discovery_port", s.port_discovery, file);
  s.port_helper = ReadInt(L"network", L"helper_port", s.port_helper, file);
  s.port_stream = ReadInt(L"network", L"stream_port", s.port_stream, file);

  s.pin = ReadStr(L"security", L"pin", file);
  s.token = ReadStr(L"security", L"token", file);
  s.last_device = ReadStr(L"session", L"last_device", file);
  s.receive_dir = ReadStr(L"files", L"receive_dir", file);

  s.tether_enabled = ReadInt(L"view", L"tether_enabled", 1, file) != 0;
  s.fit_window = ReadInt(L"view", L"fit_window", 1, file) != 0;
  s.minimize_to_tray = ReadInt(L"view", L"minimize_to_tray", 1, file) != 0;
  s.gpu_decode = ReadInt(L"view", L"gpu_decode", 1, file) != 0;
  s.scale_percent = ReadInt(L"view", L"scale_percent", 100, file);
  // Unix seconds, so a check a month ago is still a month ago after a reboot.
  {
    std::string stored = ReadStr(L"update", L"last_check_epoch", file);
    if (!stored.empty()) {
      s.last_update_epoch = (uint64_t)strtoll(stored.c_str(), nullptr, 10);
    }
  }

  // A PIN that is missing or malformed is regenerated rather than guessed at:
  // the alternative is a window that shows a PIN nobody can type.
  if (!LooksLikePin(s.pin)) {
    s.pin.clear();
    for (int i = 0; i < 6; ++i) s.pin += (char)('0' + (rand() % 10));
    created = true;
  }
  if (s.token.size() != 64) {
    s.token = RandomHex(32);
    created = true;
  }

  if (created) SaveSettings(s);
  return s;
}

void SaveSettings(const Settings& s) {
  std::wstring file = IniPath();
  if (file.empty()) return;

  WriteLine(file, L"network", L"control_port", std::to_wstring(s.port_control));
  WriteLine(file, L"network", L"video_port", std::to_wstring(s.port_video));
  WriteLine(file, L"network", L"tether_port", std::to_wstring(s.port_tether));
  WriteLine(file, L"network", L"discovery_port",
            std::to_wstring(s.port_discovery));
  WriteLine(file, L"network", L"helper_port", std::to_wstring(s.port_helper));
  WriteLine(file, L"network", L"stream_port", std::to_wstring(s.port_stream));

  WriteLine(file, L"security", L"pin", Utf8ToWide(s.pin));
  WriteLine(file, L"security", L"token", Utf8ToWide(s.token));
  WriteLine(file, L"session", L"last_device", Utf8ToWide(s.last_device));
  WriteLine(file, L"files", L"receive_dir", Utf8ToWide(s.receive_dir));

  WriteLine(file, L"view", L"tether_enabled", s.tether_enabled ? L"1" : L"0");
  WriteLine(file, L"view", L"fit_window", s.fit_window ? L"1" : L"0");
  WriteLine(file, L"view", L"minimize_to_tray", s.minimize_to_tray ? L"1" : L"0");
  WriteLine(file, L"view", L"gpu_decode", s.gpu_decode ? L"1" : L"0");
  WriteLine(file, L"view", L"scale_percent", std::to_wstring(s.scale_percent));
  WriteLine(file, L"update", L"last_check_epoch",
            std::to_wstring(s.last_update_epoch));
}

}  // namespace fp
