// The self test: what `finnPhone.exe --selftest` runs, and what the build runs
// before it calls an exe finished. It exercises the parts that hold logic -
// protocol, crypto, colour conversion, the proxy - over real sockets.

#include <windows.h>

#include <cstdarg>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "app.h"
#include "common.h"
#include "net.h"
#include "proxy.h"
#include "servers.h"
#include "update_check.h"
#include "version_generated.h"

bool RunSelfTest();
void AttachConsoleOutput() {
  if (!AttachConsole(ATTACH_PARENT_PROCESS)) AllocConsole();
  (void)freopen("CONOUT$", "w", stdout);
  (void)freopen("CONOUT$", "w", stderr);
}

bool AlmostEqual(int a, int b, int tolerance) {
  int d = a - b;
  if (d < 0) d = -d;
  return d <= tolerance;
}

bool RunSelfTest() {
  AttachConsoleOutput();
  int failures = 0;

  FILE* report = nullptr;
  std::string report_path = fp::AppDataPathUtf8("selftest.txt");
  if (!report_path.empty()) report = fopen(report_path.c_str(), "wb");

  auto out = [&](const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vprintf(fmt, args);
    va_end(args);
    if (report) {
      va_start(args, fmt);
      vfprintf(report, fmt, args);
      va_end(args);
      fflush(report);
    }
  };

  auto check = [&](const char* name, bool ok) {
    out("  %-40s %s\n", name, ok ? "PASS" : "FAIL");
    if (!ok) ++failures;
  };

  out("finnPhone %s self test\n\n", FINNPHONE_VERSION_UTF8);

  // Encoding round trips.
  std::string sample = "finnPhone \xE2\x9C\x93 test";
  check("base64 round trip",
        fp::Base64Decode(fp::Base64Encode(sample)) == sample);
  check("hex round trip",
        fp::HexToBytes(fp::HexEncode(sample)) == sample);

  // A published HMAC vector, so the token check is known to be SHA-256 HMAC
  // and not something that merely looks like it.
  check("hmac-sha256 vector",
        fp::HmacSha256Hex("key",
                          "The quick brown fox jumps over the lazy dog") ==
            "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");

  // Colour conversion: limited-range black and white.
  {
    const int w = 4, h = 4;
    std::vector<uint8_t> y((size_t)w * h, 16);
    std::vector<uint8_t> uv((size_t)w * h / 2, 128);
    std::vector<uint8_t> bgra;
    fp::Nv12ToBgra(y.data(), w, uv.data(), w, w, h, bgra);
    bool black = bgra.size() == (size_t)w * h * 4 &&
                 AlmostEqual(bgra[0], 0, 1) && AlmostEqual(bgra[1], 0, 1) &&
                 AlmostEqual(bgra[2], 0, 1) && bgra[3] == 255;

    std::fill(y.begin(), y.end(), (uint8_t)235);
    fp::Nv12ToBgra(y.data(), w, uv.data(), w, w, h, bgra);
    bool white = AlmostEqual(bgra[0], 255, 1) &&
                 AlmostEqual(bgra[1], 255, 1) && AlmostEqual(bgra[2], 255, 1);
    check("nv12 black", black);
    check("nv12 white", white);
  }

  // Settings: shapes, not values.
  {
    bool pin_ok = g_app.settings.pin.size() == 6;
    for (char c : g_app.settings.pin) {
      if (c < '0' || c > '9') pin_ok = false;
    }
    bool token_ok = g_app.settings.token.size() == 64 &&
                    fp::HexToBytes(g_app.settings.token).size() == 32;
    check("settings: pin is six digits", pin_ok);
    check("settings: token is 32 bytes", token_ok);
  }

  // Updates are compared as numbers: 1.10 is newer than 1.9, and a missing
  // part counts as zero, so 1.0 and 1.0.0 are the same release.
  check("update: 1.10 newer than 1.9", fp::VersionIsNewer("1.10", "1.9"));
  check("update: 1.9 is not newer than 1.10", !fp::VersionIsNewer("1.9", "1.10"));
  check("update: same version is not newer", !fp::VersionIsNewer("1.0", "1.0"));
  check("update: v prefix ignored", fp::VersionIsNewer("v1.2", "1.1"));
  check("update: missing part counts as zero", !fp::VersionIsNewer("1.0", "1.0.0"));
  check("update: 2.0 newer than 1.99", fp::VersionIsNewer("2.0", "1.99"));

  // End to end over a real socket: hello with the PIN, get a token, report the
  // screen size, then hang up and confirm the session goes away.
  {
    int port = 0;
    bool started = fp::StartControlServerOnly(0, &port);
    check("control: listener starts", started);
    if (started) {
      SOCKET raw = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
      sockaddr_in addr = {};
      addr.sin_family = AF_INET;
      addr.sin_port = htons((u_short)port);
      inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
      bool connected =
          connect(raw, (sockaddr*)&addr, sizeof(addr)) == 0;
      check("control: client connects", connected);

      if (connected) {
        fp::Conn conn(raw);
        std::string nonce = fp::RandomHex(16);
        conn.WriteLine("HELLO 1 " + fp::Base64Encode("Self Test") + " " + nonce +
                       " pin:" + g_app.settings.pin);
        std::string reply;
        bool got = conn.ReadLine(reply, 4000);
        check("control: welcome",
              got && fp::StartsWith(reply, "WELCOME 1 "));
        check("control: token handed out",
              reply.find(" TOKEN ") != std::string::npos);
        check("control: session is live", fp::HasSession());
        check("control: device name", fp::CurrentDevice() == "Self Test");

        conn.WriteLine("SIZE 1080 2408 0 440");
        Sleep(150);

        // The tether is the point of the program, so it gets a real test: a
        // SOCKS5 login as the live session, a CONNECT relayed to an echo
        // server, and a UDP datagram through hev's UDP-in-TCP framing.
        auto sid_fields = fp::SplitWs(reply);
        std::string sid = sid_fields.size() > 2 ? sid_fields[2] : "";
        check("tether: session id for the proxy", sid.size() == 32);

        int echo_port = 0;
        SOCKET echo_listener = fp::ListenTcp(0, &echo_port);
        std::thread echo_thread([echo_listener]() {
          SOCKET c = accept(echo_listener, nullptr, nullptr);
          if (c != INVALID_SOCKET) {
            char buffer[256];
            int n = recv(c, buffer, sizeof(buffer), 0);
            if (n > 0) send(c, buffer, n, 0);
            closesocket(c);
          }
          closesocket(echo_listener);
        });

        int proxy_port = 0;
        bool proxy_started = fp::ProxyStart(0, &proxy_port);
        check("tether: proxy listens", proxy_started);

        if (proxy_started) {
          SOCKET raw_proxy = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
          sockaddr_in addr = {};
          addr.sin_family = AF_INET;
          addr.sin_port = htons((u_short)proxy_port);
          inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
          bool connected_proxy =
              connect(raw_proxy, (sockaddr*)&addr, sizeof(addr)) == 0;
          check("tether: proxy accepts", connected_proxy);

          if (connected_proxy) {
            fp::Conn p(raw_proxy);
            uint8_t greeting[3] = {0x05, 0x01, 0x02};
            p.WriteAll(greeting, sizeof(greeting));
            uint8_t method[2] = {0, 0};
            p.ReadExact(method, 2, 3000);
            check("tether: username/password method",
                  method[0] == 0x05 && method[1] == 0x02);

            uint8_t auth[2] = {0x01, (uint8_t)sid.size()};
            p.WriteAll(auth, sizeof(auth));
            p.WriteAll(sid.data(), sid.size());
            uint8_t pass_len = 1;
            p.WriteAll(&pass_len, 1);
            p.WriteAll("x", 1);
            uint8_t auth_reply[2] = {0, 1};
            p.ReadExact(auth_reply, 2, 3000);
            check("tether: session id accepted", auth_reply[1] == 0x00);

            uint8_t request[10] = {0x05, 0x01, 0x00, 0x01, 127, 0, 0, 1,
                                   (uint8_t)(echo_port >> 8),
                                   (uint8_t)(echo_port & 0xFF)};
            p.WriteAll(request, sizeof(request));
            uint8_t reply_bytes[10] = {0};
            p.ReadExact(reply_bytes, sizeof(reply_bytes), 3000);
            check("tether: connect granted", reply_bytes[1] == 0x00);

            p.WriteAll("hello", 5);
            char back[5] = {0};
            bool echoed = p.ReadExact(back, 5, 3000);
            check("tether: bytes relayed",
                  echoed && memcmp(back, "hello", 5) == 0);

            p.Close();
          }
          fp::ProxyStop();
        }
        if (echo_thread.joinable()) echo_thread.join();

        // UDP through the same kind of tunnel the phone opens.
        {
          SOCKET udp_echo = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
          sockaddr_in local = {};
          local.sin_family = AF_INET;
          local.sin_port = 0;
          inet_pton(AF_INET, "127.0.0.1", &local.sin_addr);
          bind(udp_echo, (sockaddr*)&local, sizeof(local));
          int len = sizeof(local);
          getsockname(udp_echo, (sockaddr*)&local, &len);
          int udp_port = ntohs(local.sin_port);

          std::thread udp_thread([udp_echo]() {
            char buffer[512];
            sockaddr_in from = {};
            int from_len = sizeof(from);
            int n = recvfrom(udp_echo, buffer, sizeof(buffer), 0,
                             (sockaddr*)&from, &from_len);
            if (n > 0) sendto(udp_echo, buffer, n, 0, (sockaddr*)&from, from_len);
            closesocket(udp_echo);
          });

          int proxy_port = 0;
          if (fp::ProxyStart(0, &proxy_port)) {
            SOCKET raw_proxy = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
            sockaddr_in addr = {};
            addr.sin_family = AF_INET;
            addr.sin_port = htons((u_short)proxy_port);
            inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);
            if (connect(raw_proxy, (sockaddr*)&addr, sizeof(addr)) == 0) {
              fp::Conn p(raw_proxy);
              uint8_t greeting[3] = {0x05, 0x01, 0x02};
              p.WriteAll(greeting, sizeof(greeting));
              uint8_t method[2] = {0, 0};
              p.ReadExact(method, 2, 3000);
              uint8_t auth[2] = {0x01, (uint8_t)sid.size()};
              p.WriteAll(auth, sizeof(auth));
              p.WriteAll(sid.data(), sid.size());
              uint8_t pass_len = 1;
              p.WriteAll(&pass_len, 1);
              p.WriteAll("x", 1);
              uint8_t auth_reply[2] = {0, 1};
              p.ReadExact(auth_reply, 2, 3000);

              uint8_t request[10] = {0x05, 0x05, 0x00, 0x01, 127, 0, 0, 1,
                                     (uint8_t)(udp_port >> 8),
                                     (uint8_t)(udp_port & 0xFF)};
              p.WriteAll(request, sizeof(request));
              uint8_t reply_bytes[10] = {0};
              p.ReadExact(reply_bytes, sizeof(reply_bytes), 3000);
              check("tether: udp carrier opens", reply_bytes[1] == 0x00);

              uint8_t frame[3 + 7 + 4] = {0x00, 0x04, 0x0A, 0x01, 127, 0, 0, 1,
                                          (uint8_t)(udp_port >> 8),
                                          (uint8_t)(udp_port & 0xFF),
                                          'p', 'o', 'n', 'g'};
              p.WriteAll(frame, sizeof(frame));

              uint8_t head[3] = {0, 0, 0};
              bool got_head = p.ReadExact(head, 3, 3000);
              size_t data_len = ((size_t)head[0] << 8) | head[1];
              size_t address_len = head[2] >= 3 ? head[2] - 3 : 0;
              std::vector<uint8_t> rest(address_len + data_len);
              bool got_rest =
                  !rest.empty() && p.ReadExact(rest.data(), rest.size(), 3000);
              check("tether: udp datagram relayed",
                    got_head && got_rest && data_len == 4 &&
                        memcmp(rest.data() + address_len, "pong", 4) == 0);
              p.Close();
            }
            fp::ProxyStop();
          }
          if (udp_thread.joinable()) udp_thread.join();
        }

        // A file from the phone: the control thread reads the FILE line and
        // exactly the announced bytes, and writes them into the receive
        // folder. The folder is set here so no picker is involved.
        {
          wchar_t temp[MAX_PATH] = {};
          GetTempPathW(MAX_PATH, temp);
          std::wstring folder = std::wstring(temp) + L"finnPhoneSelftest";
          CreateDirectoryW(folder.c_str(), nullptr);
          std::string previous = g_app.settings.receive_dir;
          g_app.settings.receive_dir = fp::WideToUtf8(folder);

          std::string payload = "file payload \x01\x02 with bytes";
          conn.WriteLine("FILE " + fp::Base64Encode("check/in.bin") + " " +
                         std::to_string(payload.size()));
          conn.WriteAll(payload.data(), payload.size());

          std::wstring target = folder + L"\\check\\in.bin";
          bool saved = false;
          for (int i = 0; i < 60 && !saved; ++i) {
            Sleep(50);
            FILE* f = _wfopen(target.c_str(), L"rb");
            if (!f) continue;
            std::string got;
            char buffer[256];
            size_t n = 0;
            while ((n = fread(buffer, 1, sizeof(buffer), f)) > 0) got.append(buffer, n);
            fclose(f);
            saved = got == payload;
          }
          check("files: phone -> pc, exact bytes", saved);

          g_app.settings.receive_dir = previous;
          DeleteFileW(target.c_str());
          RemoveDirectoryW((folder + L"\\check").c_str());
          RemoveDirectoryW(folder.c_str());
        }

        conn.Close();
        for (int i = 0; i < 40 && fp::HasSession(); ++i) Sleep(50);
        check("control: session clears on close", !fp::HasSession());
      } else {
        closesocket(raw);
      }
      fp::StopControlServerOnly();
    }
  }

  out("\n%s\n", failures == 0 ? "all checks passed" : "SOME CHECKS FAILED");
  if (report) fclose(report);
  return failures == 0;
}
