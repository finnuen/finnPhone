#include "adb.h"

#include <windows.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "app.h"
#include "common.h"

namespace fp {
namespace {

struct CommandResult {
  int exit_code = -1;
  std::string output;
  bool timed_out = false;
};

std::mutex g_mu;
AdbState g_state;
std::atomic<bool> g_running{false};
std::thread g_thread;
std::wstring g_adb_path;
std::string g_tunnelled_serial;
uint64_t g_last_tunnel_ms = 0;

// Runs a program with its output captured, with a timeout: adb can sit there
// starting its server, and a mirror app must not hang on that.
CommandResult RunCapture(const std::wstring& exe, const std::wstring& args,
                         int timeout_ms) {
  CommandResult result;

  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = TRUE;

  HANDLE read_end = nullptr;
  HANDLE write_end = nullptr;
  if (!CreatePipe(&read_end, &write_end, &sa, 0)) return result;
  SetHandleInformation(read_end, HANDLE_FLAG_INHERIT, 0);

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  si.dwFlags = STARTF_USESTDHANDLES;
  si.hStdOutput = write_end;
  si.hStdError = write_end;
  si.hStdInput = nullptr;

  PROCESS_INFORMATION pi{};
  std::wstring cmdline = L"\"" + exe + L"\" " + args;

  BOOL ok = CreateProcessW(nullptr, cmdline.data(), nullptr, nullptr, TRUE,
                           CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
  CloseHandle(write_end);
  if (!ok) {
    CloseHandle(read_end);
    return result;
  }

  std::string out;
  uint64_t start = NowMs();
  char buf[4096];

  for (;;) {
    DWORD avail = 0;
    if (!PeekNamedPipe(read_end, nullptr, 0, nullptr, &avail, nullptr)) break;
    if (avail > 0) {
      DWORD got = 0;
      if (!ReadFile(read_end, buf, sizeof(buf), &got, nullptr) || got == 0) break;
      out.append(buf, got);
      continue;
    }

    DWORD waited = WaitForSingleObject(pi.hProcess, 40);
    if (waited == WAIT_OBJECT_0) {
      while (PeekNamedPipe(read_end, nullptr, 0, nullptr, &avail, nullptr) &&
             avail > 0) {
        DWORD got = 0;
        if (!ReadFile(read_end, buf, sizeof(buf), &got, nullptr) || got == 0) break;
        out.append(buf, got);
      }
      break;
    }
    if (NowMs() - start > (uint64_t)timeout_ms) {
      result.timed_out = true;
      TerminateProcess(pi.hProcess, 1);
      break;
    }
  }

  DWORD code = 0;
  GetExitCodeProcess(pi.hProcess, &code);
  result.exit_code = (int)code;
  result.output = out;

  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  CloseHandle(read_end);
  return result;
}

bool FileExists(const std::wstring& path) {
  return GetFileAttributesW(path.c_str()) != INVALID_FILE_ATTRIBUTES;
}

std::wstring FindAdb() {
  // 1. Where the SDK says it is.
  const wchar_t* envs[] = {L"ANDROID_HOME", L"ANDROID_SDK_ROOT"};
  for (const wchar_t* name : envs) {
    wchar_t value[MAX_PATH * 2] = {0};
    DWORD n = GetEnvironmentVariableW(name, value, MAX_PATH * 2);
    if (n > 0 && n < MAX_PATH * 2) {
      std::wstring path = std::wstring(value) + L"\\platform-tools\\adb.exe";
      if (FileExists(path)) return path;
    }
  }

  // 2. Where the Android installer puts it.
  wchar_t local[MAX_PATH * 2] = {0};
  if (GetEnvironmentVariableW(L"LOCALAPPDATA", local, MAX_PATH * 2) > 0) {
    std::wstring path =
        std::wstring(local) + L"\\Android\\Sdk\\platform-tools\\adb.exe";
    if (FileExists(path)) return path;
  }

  // 3. On PATH.
  wchar_t found[MAX_PATH * 2] = {0};
  if (SearchPathW(nullptr, L"adb.exe", nullptr, MAX_PATH * 2, found, nullptr) >
      0) {
    return found;
  }
  return std::wstring();
}

struct Device {
  std::string serial;
  std::string state;
};

std::vector<Device> ListDevices(const std::wstring& adb) {
  std::vector<Device> devices;
  CommandResult r = RunCapture(adb, L"devices", 8000);
  if (r.exit_code != 0) return devices;

  size_t pos = 0;
  while (pos < r.output.size()) {
    size_t end = r.output.find('\n', pos);
    if (end == std::string::npos) end = r.output.size();
    std::string line = Trim(r.output.substr(pos, end - pos));
    pos = end + 1;
    if (line.empty() || StartsWith(line, "List of devices")) continue;

    auto fields = SplitWs(line);
    if (fields.size() < 2) continue;
    devices.push_back({fields[0], fields[1]});
  }
  return devices;
}

bool SetUpTunnel(const std::wstring& adb, const std::string& serial) {
  bool all_ok = true;
  const int ports[] = {g_app.settings.port_control, g_app.settings.port_video,
                       g_app.settings.port_tether, g_app.settings.port_helper};
  for (int port : ports) {
    std::wstring spec = std::to_wstring(port);
    std::wstring args = L"-s " + Utf8ToWide(serial) + L" reverse tcp:" + spec +
                        L" tcp:" + spec;
    CommandResult r = RunCapture(adb, args, 8000);
    if (r.exit_code != 0) {
      all_ok = false;
      LogLine("adb: reverse %d for %s failed: %s", port, serial.c_str(),
              Trim(r.output).c_str());
    }
  }
  return all_ok;
}

void RemoveTunnel(const std::wstring& adb, const std::string& serial) {
  const int ports[] = {g_app.settings.port_control, g_app.settings.port_video,
                       g_app.settings.port_tether, g_app.settings.port_helper};
  for (int port : ports) {
    std::wstring spec = std::to_wstring(port);
    std::wstring args = L"-s " + Utf8ToWide(serial) + L" reverse --remove tcp:" +
                        spec;
    RunCapture(adb, args, 4000);
  }
}

void SetState(const AdbState& s) {
  {
    std::lock_guard<std::mutex> lock(g_mu);
    g_state = s;
  }
  if (g_app.hwnd) PostMessageW(g_app.hwnd, WM_APP_SESSION, 0, 0);
}

void AdbLoop() {
  bool logged_missing = false;

  while (g_running.load()) {
    if (g_adb_path.empty()) g_adb_path = FindAdb();

    AdbState next;
    if (g_adb_path.empty()) {
      next.adb_found = false;
      next.status = "no-adb";
      next.message = "Cable: no adb.exe found (set ANDROID_HOME or add platform-tools to PATH)";
      if (!logged_missing) {
        LogLine("adb: not found");
        logged_missing = true;
      }
      SetState(next);
      for (int i = 0; i < 50 && g_running.load(); ++i) Sleep(100);
      continue;
    }

    auto devices = ListDevices(g_adb_path);
    std::string chosen;
    std::string chosen_state;
    bool any_unauthorized = false;
    bool any_offline = false;

    for (const auto& d : devices) {
      if (d.state == "device") {
        if (chosen.empty()) {
          chosen = d.serial;
          chosen_state = d.state;
        }
      } else if (d.state == "unauthorized") {
        any_unauthorized = true;
      } else if (d.state == "offline") {
        any_offline = true;
      }
    }

    next.adb_found = true;

    if (!chosen.empty()) {
      bool fresh_device = (chosen != g_tunnelled_serial);
      bool stale = (NowMs() - g_last_tunnel_ms) > 15000;
      if (fresh_device || stale) {
        bool ok = SetUpTunnel(g_adb_path, chosen);
        if (ok) {
          if (fresh_device) LogLine("adb: tunnel ready for %s", chosen.c_str());
          g_tunnelled_serial = chosen;
          g_last_tunnel_ms = NowMs();
          next.status = "ready";
          next.serial = chosen;
          next.message = "Cable: " + chosen + " ready";
        } else {
          next.status = "error";
          next.serial = chosen;
          next.message = "Cable: " + chosen + " - could not open the tunnel";
        }
      } else {
        next.status = "ready";
        next.serial = chosen;
        next.message = "Cable: " + chosen + " ready";
      }
    } else if (any_unauthorized) {
      next.status = "unauthorized";
      next.message = "Cable: allow USB debugging on the phone";
      if (g_tunnelled_serial != "unauthorized") {
        LogLine("adb: device is unauthorized");
        g_tunnelled_serial = "unauthorized";
      }
    } else if (any_offline) {
      next.status = "offline";
      next.message = "Cable: the phone is offline - try another cable or port";
    } else {
      next.status = "none";
      next.message = "Cable: no phone attached";
      g_tunnelled_serial.clear();
    }

    SetState(next);
    for (int i = 0; i < 20 && g_running.load(); ++i) Sleep(100);
  }

  if (!g_adb_path.empty() && !g_tunnelled_serial.empty() &&
      g_tunnelled_serial != "unauthorized") {
    RemoveTunnel(g_adb_path, g_tunnelled_serial);
  }
}

}  // namespace

void AdbStart() {
  bool expected = false;
  if (!g_running.compare_exchange_strong(expected, true)) return;
  g_thread = std::thread(AdbLoop);
}

void AdbStop() {
  if (!g_running.exchange(false)) return;
  if (g_thread.joinable()) g_thread.join();
}

AdbState AdbSnapshot() {
  std::lock_guard<std::mutex> lock(g_mu);
  return g_state;
}

}  // namespace fp
