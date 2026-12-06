#include "update_check.h"

#include <winhttp.h>

#include <cctype>
#include <mutex>
#include <thread>
#include <vector>

#include "app.h"
#include "common.h"
#include "version_generated.h"

namespace fp {
namespace {

std::mutex g_mu;
std::string g_tag;
bool g_failed = false;
bool g_asked = false;

std::vector<long> NumberParts(const std::string& version) {
  std::vector<long> parts;
  size_t i = 0;
  while (i < version.size()) {
    while (i < version.size() && !isdigit((unsigned char)version[i])) ++i;
    long value = 0;
    bool any = false;
    while (i < version.size() && isdigit((unsigned char)version[i])) {
      value = value * 10 + (version[i] - '0');
      ++i;
      any = true;
    }
    if (any) parts.push_back(value);
  }
  return parts;
}

}  // namespace

std::string FetchLatestReleaseTag() {
  HINTERNET session =
      WinHttpOpen(L"finnPhone/" FINNPHONE_VERSION_WIDE,
                  WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                  WINHTTP_NO_PROXY_BYPASS, 0);
  if (!session) return std::string();
  WinHttpSetTimeouts(session, 5000, 5000, 5000, 5000);

  std::string tag;
  HINTERNET connection =
      WinHttpConnect(session, L"github.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
  if (connection) {
    HINTERNET request = WinHttpOpenRequest(
        connection, L"GET", L"/finnuen/finnPhone/releases/latest", nullptr,
        WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE);
    if (request) {
      // Reading the redirect is the whole point: the tag is the last segment of
      // its Location, and that endpoint has no rate limit.
      DWORD disable = WINHTTP_DISABLE_REDIRECTS;
      WinHttpSetOption(request, WINHTTP_OPTION_DISABLE_FEATURE, &disable,
                       sizeof(disable));

      if (WinHttpSendRequest(request, WINHTTP_NO_ADDITIONAL_HEADERS, 0, nullptr,
                             0, 0, 0) &&
          WinHttpReceiveResponse(request, nullptr)) {
        DWORD size = 0;
        WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION,
                            WINHTTP_HEADER_NAME_BY_INDEX, nullptr, &size,
                            WINHTTP_NO_HEADER_INDEX);
        if (size > 0) {
          std::wstring location(size / sizeof(wchar_t) + 1, L'\0');
          if (WinHttpQueryHeaders(request, WINHTTP_QUERY_LOCATION,
                                  WINHTTP_HEADER_NAME_BY_INDEX, location.data(),
                                  &size, WINHTTP_NO_HEADER_INDEX)) {
            std::string url = WideToUtf8(location.c_str());
            size_t at = url.find("/tag/");
            if (at != std::string::npos) {
              tag = url.substr(at + 5);
              while (!tag.empty() && (tag.back() == '\r' || tag.back() == '\n' ||
                                      tag.back() == ' ' || tag.back() == '/')) {
                tag.pop_back();
              }
            }
          }
        }
      }
      WinHttpCloseHandle(request);
    }
    WinHttpCloseHandle(connection);
  }
  WinHttpCloseHandle(session);
  return tag;
}

bool VersionIsNewer(const std::string& candidate, const std::string& current) {
  std::vector<long> a = NumberParts(candidate);
  std::vector<long> b = NumberParts(current);
  size_t count = a.size() > b.size() ? a.size() : b.size();
  for (size_t i = 0; i < count; ++i) {
    long left = i < a.size() ? a[i] : 0;
    long right = i < b.size() ? b[i] : 0;
    if (left != right) return left > right;
  }
  return false;
}

void StartUpdateCheck(HWND hwnd, bool user_asked) {
  std::thread([hwnd, user_asked]() {
    std::string tag = FetchLatestReleaseTag();
    {
      std::lock_guard<std::mutex> lock(g_mu);
      g_tag = tag;
      g_failed = tag.empty();
      g_asked = user_asked;
    }
    if (hwnd) PostMessageW(hwnd, WM_APP_UPDATE, 0, 0);
  }).detach();
}

void LastUpdateResult(std::string* tag, bool* failed, bool* was_asked) {
  std::lock_guard<std::mutex> lock(g_mu);
  if (tag) *tag = g_tag;
  if (failed) *failed = g_failed;
  if (was_asked) *was_asked = g_asked;
}

}  // namespace fp
