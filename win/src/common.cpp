#include "common.h"

#include <bcrypt.h>

#include <cstdio>
#include <mutex>

namespace fp {
namespace {

std::mutex g_log_mutex;
FILE* g_log = nullptr;

void CloseLog() {
  if (g_log) {
    fclose(g_log);
    g_log = nullptr;
  }
}

}  // namespace

void LogInit() {
  std::lock_guard<std::mutex> lock(g_log_mutex);
  std::wstring dir = AppDataDir();
  if (dir.empty()) return;
  std::wstring file = dir + L"\\finnPhone.log";

  // Rotate once past a megabyte; a log that grows without limit is a log
  // nobody keeps.
  WIN32_FILE_ATTRIBUTE_DATA fad{};
  if (GetFileAttributesExW(file.c_str(), GetFileExInfoStandard, &fad)) {
    LARGE_INTEGER size;
    size.HighPart = fad.nFileSizeHigh;
    size.LowPart = fad.nFileSizeLow;
    if (size.QuadPart > 1024 * 1024) {
      std::wstring old = dir + L"\\finnPhone.log.1";
      MoveFileExW(file.c_str(), old.c_str(), MOVEFILE_REPLACE_EXISTING);
    }
  }

  CloseLog();
  // Plain binary append. The ccs=UTF-8 flag would put the stream in wide mode,
  // where the narrow fprintf below silently fails.
  g_log = _wfopen(file.c_str(), L"ab");
}

void LogLine(const char* fmt, ...) {
  std::lock_guard<std::mutex> lock(g_log_mutex);
  if (!g_log) return;

  SYSTEMTIME st;
  GetLocalTime(&st);
  fprintf(g_log, "%04d-%02d-%02d %02d:%02d:%02d.%03d  ", st.wYear, st.wMonth,
          st.wDay, st.wHour, st.wMinute, st.wSecond, st.wMilliseconds);
  va_list args;
  va_start(args, fmt);
  vfprintf(g_log, fmt, args);
  va_end(args);
  fputc('\n', g_log);
  fflush(g_log);
}

std::wstring Utf8ToWide(const std::string& s) {
  if (s.empty()) return std::wstring();
  int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
  std::wstring out((size_t)n, L'\0');
  MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n);
  return out;
}

std::string WideToUtf8(const std::wstring& s) {
  if (s.empty()) return std::string();
  int n = WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0,
                              nullptr, nullptr);
  std::string out((size_t)n, '\0');
  WideCharToMultiByte(CP_UTF8, 0, s.data(), (int)s.size(), out.data(), n,
                      nullptr, nullptr);
  return out;
}

std::wstring AppDataDir() {
  static std::wstring cached;
  if (!cached.empty()) return cached;

  // LOCALAPPDATA is set for every interactive user; asking the shell adds a
  // COM dependency for a path the environment already carries.
  wchar_t base[MAX_PATH * 2] = {0};
  DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", base,
                                    (DWORD)(sizeof(base) / sizeof(base[0])));
  if (n == 0 || n >= sizeof(base) / sizeof(base[0])) return std::wstring();

  std::wstring dir = base;
  dir += L"\\finnPhone";
  CreateDirectoryW(dir.c_str(), nullptr);
  cached = dir;
  return cached;
}

std::string AppDataPathUtf8(const char* leaf) {
  std::wstring w = AppDataDir();
  if (w.empty()) return std::string();
  w += L"\\";
  w += Utf8ToWide(leaf);
  return WideToUtf8(w);
}

namespace {

const char kB64[] =
    "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

int B64Value(char c) {
  if (c >= 'A' && c <= 'Z') return c - 'A';
  if (c >= 'a' && c <= 'z') return c - 'a' + 26;
  if (c >= '0' && c <= '9') return c - '0' + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

}  // namespace

std::string Base64Encode(const std::string& in) {
  std::string out;
  out.reserve((in.size() + 2) / 3 * 4);
  size_t i = 0;
  while (i + 2 < in.size()) {
    uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8) |
                 (uint8_t)in[i + 2];
    out += kB64[(v >> 18) & 63];
    out += kB64[(v >> 12) & 63];
    out += kB64[(v >> 6) & 63];
    out += kB64[v & 63];
    i += 3;
  }
  if (i + 1 == in.size()) {
    uint32_t v = ((uint8_t)in[i] << 16);
    out += kB64[(v >> 18) & 63];
    out += kB64[(v >> 12) & 63];
    out += "==";
  } else if (i + 2 == in.size()) {
    uint32_t v = ((uint8_t)in[i] << 16) | ((uint8_t)in[i + 1] << 8);
    out += kB64[(v >> 18) & 63];
    out += kB64[(v >> 12) & 63];
    out += kB64[(v >> 6) & 63];
    out += '=';
  }
  return out;
}

std::string Base64Decode(const std::string& in) {
  std::string out;
  out.reserve(in.size() / 4 * 3);
  uint32_t acc = 0;
  int bits = 0;
  for (char c : in) {
    if (c == '=' || c == '\n' || c == '\r') continue;
    int v = B64Value(c);
    if (v < 0) return std::string();
    acc = (acc << 6) | (uint32_t)v;
    bits += 6;
    if (bits >= 8) {
      bits -= 8;
      out += (char)((acc >> bits) & 0xFF);
    }
  }
  return out;
}

std::string HexEncode(const uint8_t* data, size_t n) {
  static const char kHex[] = "0123456789abcdef";
  std::string out;
  out.reserve(n * 2);
  for (size_t i = 0; i < n; ++i) {
    out += kHex[data[i] >> 4];
    out += kHex[data[i] & 15];
  }
  return out;
}

std::string HexEncode(const std::string& raw) {
  return HexEncode((const uint8_t*)raw.data(), raw.size());
}

std::string HexToBytes(const std::string& hex) {
  if (hex.size() % 2 != 0) return std::string();
  std::string out;
  out.reserve(hex.size() / 2);
  auto nib = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
  };
  for (size_t i = 0; i < hex.size(); i += 2) {
    int hi = nib(hex[i]);
    int lo = nib(hex[i + 1]);
    if (hi < 0 || lo < 0) return std::string();
    out += (char)((hi << 4) | lo);
  }
  return out;
}

std::string RandomHex(size_t bytes) {
  std::vector<uint8_t> buf(bytes);
  if (FAILED(BCryptGenRandom(nullptr, buf.data(), (ULONG)buf.size(),
                             BCRYPT_USE_SYSTEM_PREFERRED_RNG))) {
    // Never silently fall back to something predictable for a key.
    LogLine("BCryptGenRandom failed");
    return std::string();
  }
  return HexEncode(buf.data(), buf.size());
}

bool ConstantTimeEquals(const std::string& a, const std::string& b) {
  if (a.size() != b.size()) return false;
  unsigned char diff = 0;
  for (size_t i = 0; i < a.size(); ++i) {
    diff |= (unsigned char)(a[i] ^ b[i]);
  }
  return diff == 0;
}

std::string HmacSha256Hex(const std::string& key, const std::string& msg) {
  BCRYPT_ALG_HANDLE alg = nullptr;
  BCRYPT_HASH_HANDLE hash = nullptr;
  std::string out;

  if (FAILED(BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr,
                                         BCRYPT_ALG_HANDLE_HMAC_FLAG))) {
    return out;
  }
  DWORD hash_len = 32;
  DWORD got = 0;
  if (FAILED(BCryptGetProperty(alg, BCRYPT_HASH_LENGTH, (PUCHAR)&hash_len,
                               sizeof(hash_len), &got, 0))) {
    hash_len = 32;
  }
  if (SUCCEEDED(BCryptCreateHash(alg, &hash, nullptr, 0,
                                 (PUCHAR)key.data(), (ULONG)key.size(), 0))) {
    BCryptHashData(hash, (PUCHAR)msg.data(), (ULONG)msg.size(), 0);
    std::vector<uint8_t> digest(hash_len);
    if (SUCCEEDED(BCryptFinishHash(hash, digest.data(), hash_len, 0))) {
      out = HexEncode(digest.data(), digest.size());
    }
    BCryptDestroyHash(hash);
  }
  BCryptCloseAlgorithmProvider(alg, 0);
  return out;
}

uint64_t NowMs() { return GetTickCount64(); }

std::string ReadClipboardUtf8(HWND owner) {
  std::string text;
  if (!OpenClipboard(owner)) return text;
  HANDLE handle = GetClipboardData(CF_UNICODETEXT);
  if (handle) {
    const wchar_t* raw = (const wchar_t*)GlobalLock(handle);
    if (raw) {
      text = WideToUtf8(raw);
      GlobalUnlock(handle);
    }
  }
  CloseClipboard();
  return text;
}

bool WriteClipboardUtf8(HWND owner, const std::string& text) {
  std::wstring wide = Utf8ToWide(text);
  if (!OpenClipboard(owner)) return false;
  EmptyClipboard();
  size_t bytes = (wide.size() + 1) * sizeof(wchar_t);
  HGLOBAL memory = GlobalAlloc(GMEM_MOVEABLE, bytes);
  bool ok = false;
  if (memory) {
    void* dst = GlobalLock(memory);
    if (dst) {
      memcpy(dst, wide.c_str(), bytes);
      GlobalUnlock(memory);
      ok = SetClipboardData(CF_UNICODETEXT, memory) != nullptr;
    }
    if (!ok) GlobalFree(memory);
  }
  CloseClipboard();
  return ok;
}

std::string Trim(const std::string& s) {
  size_t b = s.find_first_not_of(" \t\r\n");
  if (b == std::string::npos) return std::string();
  size_t e = s.find_last_not_of(" \t\r\n");
  return s.substr(b, e - b + 1);
}

std::vector<std::string> SplitWs(const std::string& s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && (s[i] == ' ' || s[i] == '\t')) ++i;
    size_t start = i;
    while (i < s.size() && s[i] != ' ' && s[i] != '\t') ++i;
    if (i > start) out.push_back(s.substr(start, i - start));
  }
  return out;
}

bool StartsWith(const std::string& s, const std::string& prefix) {
  return s.size() >= prefix.size() && s.compare(0, prefix.size(), prefix) == 0;
}

}  // namespace fp
