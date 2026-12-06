#pragma once

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <cstdarg>
#include <cstdint>
#include <string>
#include <vector>

namespace fp {

// ---------------------------------------------------------------- logging
// One log file, %LOCALAPPDATA%\finnPhone\finnPhone.log, trimmed to 1 MB on
// start. A silent failure is the most expensive thing to debug later, so every
// place that swallows an error also writes a line here.
void LogInit();
void LogLine(const char* fmt, ...);

// ---------------------------------------------------------------- text
std::wstring Utf8ToWide(const std::string& s);
std::string WideToUtf8(const std::wstring& s);

// %LOCALAPPDATA%\finnPhone, created on first use.
std::wstring AppDataDir();
std::string AppDataPathUtf8(const char* leaf);

// ---------------------------------------------------------------- encoding
std::string Base64Encode(const std::string& in);
std::string Base64Decode(const std::string& in);
std::string HexEncode(const uint8_t* data, size_t n);
std::string HexEncode(const std::string& raw);
std::string HexToBytes(const std::string& hex);  // empty on bad input

// ---------------------------------------------------------------- crypto
std::string RandomHex(size_t bytes);
bool ConstantTimeEquals(const std::string& a, const std::string& b);
std::string HmacSha256Hex(const std::string& key, const std::string& msg);

// The Windows clipboard as UTF-8. owner may be any window; the control thread
// uses the main window.
std::string ReadClipboardUtf8(HWND owner);
bool WriteClipboardUtf8(HWND owner, const std::string& text);

// ---------------------------------------------------------------- misc
uint64_t NowMs();
std::string Trim(const std::string& s);
std::vector<std::string> SplitWs(const std::string& s);
bool StartsWith(const std::string& s, const std::string& prefix);

}  // namespace fp
