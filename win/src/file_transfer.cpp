// Sending files to the phone and taking files from it, over the control link.
//
// The drop side is easy: WM_DROPFILES hands over paths. The interesting parts
// are the two ends of the wire - a FILE line followed by raw bytes must not be
// interleaved with anything else, and the bytes must be consumed even when the
// file cannot be saved, or the line protocol loses its place.

#include "file_transfer.h"

#include <shlobj.h>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <thread>
#include <vector>

#include "app.h"
#include "common.h"
#include "net.h"
#include "servers.h"

namespace fp {
namespace {

// The window answers a folder question on the UI thread; the control thread
// waits here while it does.
std::mutex g_pick_mu;
HANDLE g_pick_done = nullptr;
std::wstring g_pick_result;

// One file at a time: two sends would fight over the progress line, and the
// control link itself is serialized by PhoneFileWriter.
std::mutex g_send_mu;

void SetTransferText(const std::string& text) {
  {
    std::lock_guard<std::mutex> lock(g_app.transfer_mu);
    g_app.transfer_text = text;
  }
  if (g_app.hwnd) PostMessageW(g_app.hwnd, WM_APP_SESSION, 0, 0);
}

std::string Percent(uint64_t done, uint64_t total) {
  return std::to_string(done * 100 / (total ? total : 1)) + "%";
}

// One folder question, asked on the window thread. Empty when cancelled.
std::wstring BrowseFolder(HWND owner) {
  BROWSEINFOW info = {};
  info.hwndOwner = owner;
  info.lpszTitle = L"Where should files from the phone go?";
  info.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
  PIDLIST_ABSOLUTE id = SHBrowseForFolderW(&info);
  std::wstring picked;
  if (id) {
    wchar_t path[MAX_PATH] = {};
    if (SHGetPathFromIDListW(id, path)) picked = path;
    CoTaskMemFree(id);
  }
  return picked;
}

// The receive folder, asking the window once when it has never been chosen.
// A cancelled dialog falls back to Downloads for this file without saving the
// choice, so the next file asks again.
std::wstring ReceiveFolder() {
  std::string stored = g_app.settings.receive_dir;
  if (!stored.empty()) return Utf8ToWide(stored);
  if (!g_app.hwnd) return std::wstring();

  HANDLE done = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!done) return std::wstring();
  {
    std::lock_guard<std::mutex> lock(g_pick_mu);
    g_pick_done = done;
    g_pick_result.clear();
  }
  PostMessageW(g_app.hwnd, WM_APP_PICK_DIR, 0, 0);
  WaitForSingleObject(done, 120000);

  std::wstring picked;
  {
    std::lock_guard<std::mutex> lock(g_pick_mu);
    picked = g_pick_result;
    g_pick_done = nullptr;
    CloseHandle(done);
  }
  if (!picked.empty()) {
    g_app.settings.receive_dir = WideToUtf8(picked);
    SaveSettings(g_app.settings);
    return picked;
  }
  wchar_t profile[MAX_PATH] = {};
  if (GetEnvironmentVariableW(L"USERPROFILE", profile, MAX_PATH)) {
    return std::wstring(profile) + L"\\Downloads";
  }
  return std::wstring();
}

// The name the phone sent is a relative path; nothing in it may reach outside
// the receive folder, and nothing a file system would refuse may stay.
std::wstring SafeRelative(const std::string& utf8_name) {
  std::wstring name = Utf8ToWide(utf8_name);
  std::wstring out;
  size_t start = 0;
  while (start <= name.size()) {
    size_t slash = name.find_first_of(L"/\\", start);
    size_t stop = slash == std::wstring::npos ? name.size() : slash;
    std::wstring part = name.substr(start, stop - start);
    while (!part.empty() && (part.front() == L' ' || part.front() == L'.')) part.erase(0, 1);
    while (!part.empty() && part.back() == L' ') part.pop_back();
    if (!part.empty() && part != L"." && part != L"..") {
      for (auto& ch : part) {
        if (ch < 32 || wcschr(L":*?\"<>|", ch)) ch = L'_';
      }
      if (!out.empty()) out += L"\\";
      out += part.substr(0, 200);
    }
    if (slash == std::wstring::npos) break;
    start = slash + 1;
  }
  return out;
}

// Never overwrites: an existing name gets " (1)", " (2)" and so on.
std::wstring UniquePath(const std::wstring& folder, const std::wstring& relative) {
  std::error_code ec;
  std::filesystem::path target = std::filesystem::path(folder) / std::filesystem::path(relative);
  std::filesystem::create_directories(target.parent_path(), ec);
  if (!std::filesystem::exists(target, ec)) return target.wstring();
  std::wstring stem = target.stem().wstring();
  std::wstring ext = target.extension().wstring();
  for (int i = 1; i < 1000; ++i) {
    std::filesystem::path candidate =
        target.parent_path() / (stem + L" (" + std::to_wstring(i) + L")" + ext);
    if (!std::filesystem::exists(candidate, ec)) return candidate.wstring();
  }
  return target.wstring();
}

bool SendOne(const std::filesystem::path& path, const std::string& relative) {
  std::error_code ec;
  uint64_t size = std::filesystem::file_size(path, ec);
  if (ec) {
    LogLine("file: cannot size %s", WideToUtf8(path.wstring()).c_str());
    return false;
  }

  PhoneFileWriter writer;
  if (!writer.valid()) {
    LogLine("file: no phone to send %s to", relative.c_str());
    return false;
  }
  std::string header = "FILE " + Base64Encode(relative) + " " + std::to_string(size) + "\n";
  if (!writer.Write(header.data(), header.size())) return false;

  std::ifstream in(path, std::ios::binary);
  if (!in) return false;
  std::vector<char> buffer(64 * 1024);
  uint64_t sent = 0;
  while (sent < size) {
    in.read(buffer.data(), (std::streamsize)buffer.size());
    std::streamsize n = in.gcount();
    if (n <= 0) break;
    if (!writer.Write(buffer.data(), (size_t)n)) return false;
    sent += (uint64_t)n;
    SetTransferText("Sending " + relative + " " + Percent(sent, size));
  }
  return sent == size;
}

}  // namespace

void FileTransferInit(HWND hwnd) {
  if (hwnd) DragAcceptFiles(hwnd, TRUE);
}

void HandleDroppedFiles(HDROP drop) {
  if (!drop) return;
  std::vector<std::pair<std::filesystem::path, std::string>> files;

  UINT count = DragQueryFileW(drop, 0xFFFFFFFF, nullptr, 0);
  for (UINT i = 0; i < count; ++i) {
    UINT len = DragQueryFileW(drop, i, nullptr, 0);
    if (len == 0) continue;
    std::wstring path(len + 1, L'\0');
    DragQueryFileW(drop, i, path.data(), len + 1);
    path.resize(len);

    std::filesystem::path p(path);
    std::error_code ec;
    if (std::filesystem::is_directory(p, ec)) {
      std::wstring root = p.filename().wstring();
      for (auto it = std::filesystem::recursive_directory_iterator(
               p, std::filesystem::directory_options::skip_permission_denied, ec);
           !ec && it != std::filesystem::recursive_directory_iterator();
           it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        std::filesystem::path rel = std::filesystem::relative(it->path(), p, ec);
        if (ec) continue;
        files.emplace_back(it->path(), WideToUtf8(root + L"\\" + rel.wstring()));
      }
    } else if (std::filesystem::is_regular_file(p, ec)) {
      files.emplace_back(p, WideToUtf8(p.filename().wstring()));
    }
  }
  DragFinish(drop);
  if (files.empty()) return;

  // Off the window thread: a big file would freeze the UI for its whole trip.
  std::thread([files] {
    std::lock_guard<std::mutex> lock(g_send_mu);
    for (const auto& f : files) SendOne(f.first, f.second);
    SetTransferText("");
  }).detach();
}

bool ReceiveFileFromPhone(Conn& conn, const std::string& name, uint64_t size) {
  std::wstring folder = ReceiveFolder();
  std::wstring relative = SafeRelative(name);
  std::wstring target;
  if (!folder.empty() && !relative.empty()) target = UniquePath(folder, relative);

  HANDLE file = INVALID_HANDLE_VALUE;
  if (!target.empty()) {
    file = CreateFileW(target.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                       FILE_ATTRIBUTE_NORMAL, nullptr);
    if (file == INVALID_HANDLE_VALUE) {
      LogLine("file: cannot create %s", WideToUtf8(target).c_str());
    }
  } else {
    LogLine("file: nothing to save '%s' to", name.c_str());
  }

  char buffer[64 * 1024];
  uint64_t left = size;
  uint64_t got = 0;
  bool ok = true;    // every byte came off the wire
  bool wrote = true; // and went to disk
  while (left > 0) {
    DWORD want = (DWORD)std::min<uint64_t>(left, sizeof(buffer));
    if (!conn.ReadExact(buffer, want, 0)) {
      ok = false;
      break;
    }
    if (file != INVALID_HANDLE_VALUE) {
      DWORD written = 0;
      if (!WriteFile(file, buffer, want, &written, nullptr) || written != want) {
        LogLine("file: write failed, keeping the connection in step");
        wrote = false;
        CloseHandle(file);
        file = INVALID_HANDLE_VALUE;
      }
    }
    left -= want;
    got += want;
    SetTransferText("Receiving " + name + " " + Percent(got, size));
  }
  if (file != INVALID_HANDLE_VALUE) CloseHandle(file);
  SetTransferText("");
  if ((!ok || !wrote) && !target.empty()) {
    // A half file under the real name is worse than none: it looks whole.
    DeleteFileW(target.c_str());
    LogLine("file: dropped the incomplete %s", WideToUtf8(target).c_str());
  } else if (ok && !target.empty()) {
    LogLine("file: saved %s", WideToUtf8(target).c_str());
  }
  return ok && wrote;
}

void AnswerPickFolderRequest(HWND hwnd) {
  std::wstring picked = BrowseFolder(hwnd);
  std::lock_guard<std::mutex> lock(g_pick_mu);
  g_pick_result = picked;
  if (g_pick_done) SetEvent(g_pick_done);
}

void ChooseReceiveFolder(HWND hwnd) {
  std::wstring picked = BrowseFolder(hwnd);
  if (picked.empty()) return;
  g_app.settings.receive_dir = WideToUtf8(picked);
  SaveSettings(g_app.settings);
  LogLine("file: received files go to %s", WideToUtf8(picked).c_str());
}

}  // namespace fp
