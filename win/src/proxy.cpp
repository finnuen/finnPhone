#include "proxy.h"

#include <ws2tcpip.h>

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <thread>

#include "common.h"
#include "net.h"
#include "servers.h"

namespace fp {
namespace {

constexpr int kBufferSize = 64 * 1024;

std::atomic<bool> g_running{false};
SOCKET g_listener = INVALID_SOCKET;
std::thread g_accept;
std::mutex g_threads_mu;
std::vector<std::thread> g_workers;
std::atomic<uint64_t> g_up{0};
std::atomic<uint64_t> g_down{0};

void Remember(std::thread&& t) {
  std::lock_guard<std::mutex> lock(g_threads_mu);
  g_workers.push_back(std::move(t));
}

bool ReadExact(SOCKET s, void* dst, size_t n) {
  char* p = (char*)dst;
  size_t got = 0;
  while (got < n) {
    int r = recv(s, p + got, (int)(n - got), 0);
    if (r <= 0) return false;
    got += (size_t)r;
  }
  return true;
}

bool WriteAll(SOCKET s, const void* src, size_t n) {
  const char* p = (const char*)src;
  size_t sent = 0;
  while (sent < n) {
    int r = send(s, p + sent, (int)(n - sent), 0);
    if (r <= 0) return false;
    sent += (size_t)r;
  }
  return true;
}

void SetNoDelay(SOCKET s) {
  int one = 1;
  setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
}

struct Target {
  sockaddr_storage addr{};
  int addr_len = 0;
  std::string host;  // only for logging
  uint16_t port = 0;
};

// Reads ATYP + DST.ADDR + DST.PORT. Returns false on anything malformed.
bool ReadAddress(const uint8_t* data, size_t len, size_t* used, Target* out) {
  if (len < 1) return false;
  uint8_t atyp = data[0];
  size_t pos = 1;

  if (atyp == 0x01) {  // IPv4
    if (len < pos + 4 + 2) return false;
    sockaddr_in* a = (sockaddr_in*)&out->addr;
    a->sin_family = AF_INET;
    memcpy(&a->sin_addr, data + pos, 4);
    pos += 4;
    out->addr_len = sizeof(sockaddr_in);
    char text[64] = {0};
    inet_ntop(AF_INET, &a->sin_addr, text, sizeof(text));
    out->host = text;
  } else if (atyp == 0x04) {  // IPv6
    if (len < pos + 16 + 2) return false;
    sockaddr_in6* a = (sockaddr_in6*)&out->addr;
    a->sin6_family = AF_INET6;
    memcpy(&a->sin6_addr, data + pos, 16);
    pos += 16;
    out->addr_len = sizeof(sockaddr_in6);
    char text[64] = {0};
    inet_ntop(AF_INET6, &a->sin6_addr, text, sizeof(text));
    out->host = text;
  } else if (atyp == 0x03) {  // name
    if (len < pos + 1) return false;
    uint8_t name_len = data[pos++];
    if (len < pos + name_len + 2) return false;
    std::string name((const char*)data + pos, name_len);
    pos += name_len;
    out->host = name;

    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* result = nullptr;
    if (getaddrinfo(name.c_str(), nullptr, &hints, &result) != 0 || !result) {
      return false;
    }
    memcpy(&out->addr, result->ai_addr, result->ai_addrlen);
    out->addr_len = result->ai_addrlen;
    freeaddrinfo(result);
  } else {
    return false;
  }

  uint16_t port = (uint16_t)((data[pos] << 8) | data[pos + 1]);
  pos += 2;
  out->port = port;
  if (out->addr.ss_family == AF_INET) {
    ((sockaddr_in*)&out->addr)->sin_port = htons(port);
  } else if (out->addr.ss_family == AF_INET6) {
    ((sockaddr_in6*)&out->addr)->sin6_port = htons(port);
  }
  *used = pos;
  return true;
}

void SendReply(SOCKET s, uint8_t result) {
  uint8_t reply[10] = {0x05, result, 0x00, 0x01, 0, 0, 0, 0, 0, 0};
  WriteAll(s, reply, sizeof(reply));
}

void Pump(SOCKET from, SOCKET to, std::atomic<uint64_t>* counter) {
  std::vector<char> buffer(kBufferSize);
  for (;;) {
    int r = recv(from, buffer.data(), (int)buffer.size(), 0);
    if (r <= 0) break;
    if (!WriteAll(to, buffer.data(), (size_t)r)) break;
    counter->fetch_add((uint64_t)r);
  }
  shutdown(from, SD_RECEIVE);
  shutdown(to, SD_SEND);
}

void HandleConnect(SOCKET client, const Target& target) {
  SOCKET out = socket(target.addr.ss_family, SOCK_STREAM, IPPROTO_TCP);
  if (out == INVALID_SOCKET) {
    SendReply(client, 0x01);
    return;
  }
  if (connect(out, (sockaddr*)&target.addr, target.addr_len) != 0) {
    LogLine("proxy: connect %s:%u failed (%d)", target.host.c_str(),
            (unsigned)target.port, WSAGetLastError());
    SendReply(client, 0x05);
    closesocket(out);
    return;
  }
  SetNoDelay(client);
  SetNoDelay(out);
  SendReply(client, 0x00);

  static std::atomic<int> logged{0};
  if (logged.fetch_add(1) < 20) {
    LogLine("proxy: open %s:%u", target.host.c_str(), (unsigned)target.port);
  }

  std::thread up(Pump, client, out, &g_up);
  Pump(out, client, &g_down);
  up.join();

  closesocket(out);
}

// hev's "UDP in TCP": the datagrams travel inside the SOCKS stream so a TCP
// only tunnel (adb reverse) can carry them.
void HandleUdp(SOCKET client) {
  SOCKET udp = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (udp == INVALID_SOCKET) {
    SendReply(client, 0x01);
    return;
  }
  SendReply(client, 0x00);

  std::mutex write_mu;
  std::atomic<bool> alive{true};

  std::thread back([&]() {
    std::vector<uint8_t> packet(kBufferSize);
    while (alive.load()) {
      fd_set rd;
      FD_ZERO(&rd);
      FD_SET(udp, &rd);
      timeval tv{0, 200000};
      if (select(0, &rd, nullptr, nullptr, &tv) <= 0) continue;

      sockaddr_storage from{};
      int from_len = sizeof(from);
      int n = recvfrom(udp, (char*)packet.data(), (int)packet.size(), 0,
                       (sockaddr*)&from, &from_len);
      if (n <= 0) continue;

      std::vector<uint8_t> frame;
      frame.reserve((size_t)n + 32);
      frame.resize(3);
      size_t header_at = 3;

      if (from.ss_family == AF_INET) {
        frame.push_back(0x01);
        sockaddr_in* a = (sockaddr_in*)&from;
        const uint8_t* raw = (const uint8_t*)&a->sin_addr;
        frame.insert(frame.end(), raw, raw + 4);
        uint16_t port = ntohs(a->sin_port);
        frame.push_back((uint8_t)(port >> 8));
        frame.push_back((uint8_t)(port & 0xFF));
      } else {
        frame.push_back(0x04);
        sockaddr_in6* a = (sockaddr_in6*)&from;
        const uint8_t* raw = (const uint8_t*)&a->sin6_addr;
        frame.insert(frame.end(), raw, raw + 16);
        uint16_t port = ntohs(a->sin6_port);
        frame.push_back((uint8_t)(port >> 8));
        frame.push_back((uint8_t)(port & 0xFF));
      }

      frame.insert(frame.end(), packet.begin(), packet.begin() + n);

      size_t header_len = frame.size() - header_at - (size_t)n;
      frame[0] = (uint8_t)(n >> 8);
      frame[1] = (uint8_t)(n & 0xFF);
      // HDRLEN covers DATLEN and HDRLEN themselves plus the address, which is
      // what hev-socks5-core writes and what it expects back.
      frame[2] = (uint8_t)(3 + header_len);

      std::lock_guard<std::mutex> lock(write_mu);
      if (!WriteAll(client, frame.data(), frame.size())) {
        alive.store(false);
        break;
      }
      g_down.fetch_add((uint64_t)n);
    }
  });

  // Frames from the phone.
  std::vector<uint8_t> buffer(kBufferSize);
  while (alive.load()) {
    uint8_t head[3];
    if (!ReadExact(client, head, sizeof(head))) break;
    size_t data_len = ((size_t)head[0] << 8) | head[1];
    size_t header_len = head[2];
    if (header_len < 5 || header_len > 300 || data_len > kBufferSize) break;
    size_t address_len = header_len - 3;

    std::vector<uint8_t> address(address_len);
    if (address_len > 0 && !ReadExact(client, address.data(), address_len)) break;
    std::vector<uint8_t> data(data_len);
    if (data_len > 0 && !ReadExact(client, data.data(), data_len)) break;

    Target target;
    size_t used = 0;
    if (!ReadAddress(address.data(), address.size(), &used, &target)) break;
    if (data_len == 0) continue;

    sendto(udp, (const char*)data.data(), (int)data.size(), 0,
           (sockaddr*)&target.addr, target.addr_len);
    g_up.fetch_add((uint64_t)data_len);
  }

  alive.store(false);
  if (back.joinable()) back.join();
  closesocket(udp);
}

void HandleClient(SOCKET client) {
  // Greeting: version, method count, methods. We always ask for username and
  // password, so the tunnel cannot be used by anything that did not pair.
  uint8_t greeting[2];
  if (!ReadExact(client, greeting, 2) || greeting[0] != 0x05) return;
  std::vector<uint8_t> methods(greeting[1]);
  if (!methods.empty() && !ReadExact(client, methods.data(), methods.size())) return;

  uint8_t method_reply[2] = {0x05, 0x02};
  if (!WriteAll(client, method_reply, 2)) return;

  uint8_t auth[2];
  if (!ReadExact(client, auth, 2) || auth[0] != 0x01) return;
  std::string user(auth[1], '\0');
  if (!ReadExact(client, user.data(), user.size())) return;
  uint8_t pass_len = 0;
  if (!ReadExact(client, &pass_len, 1)) return;
  std::string pass(pass_len, '\0');
  if (pass_len > 0 && !ReadExact(client, pass.data(), pass.size())) return;

  if (!SessionSidMatches(user)) {
    uint8_t fail[2] = {0x01, 0x01};
    WriteAll(client, fail, 2);
    LogLine("proxy: refused sid %s from %s", user.c_str(),
            Conn(client).peer().c_str());
    return;
  }
  uint8_t ok[2] = {0x01, 0x00};
  if (!WriteAll(client, ok, 2)) return;

  uint8_t request[3];
  if (!ReadExact(client, request, 3) || request[0] != 0x05) return;
  uint8_t command = request[1];

  // The address follows, length unknown until ATYP is read.
  uint8_t atyp = 0;
  if (!ReadExact(client, &atyp, 1)) return;

  std::vector<uint8_t> address;
  address.push_back(atyp);
  if (atyp == 0x01) {
    address.resize(1 + 4 + 2);
    if (!ReadExact(client, address.data() + 1, 6)) return;
  } else if (atyp == 0x04) {
    address.resize(1 + 16 + 2);
    if (!ReadExact(client, address.data() + 1, 18)) return;
  } else if (atyp == 0x03) {
    uint8_t name_len = 0;
    if (!ReadExact(client, &name_len, 1)) return;
    address.resize(1 + 1 + name_len + 2);
    address[1] = name_len;
    if (!ReadExact(client, address.data() + 2, name_len + 2)) return;
  } else {
    return;
  }

  Target target;
  size_t used = 0;
  if (!ReadAddress(address.data(), address.size(), &used, &target)) {
    SendReply(client, 0x08);
    return;
  }

  if (command == 0x01) {
    HandleConnect(client, target);
  } else if (command == 0x05) {
    HandleUdp(client);
  } else {
    SendReply(client, 0x07);
  }
}

void AcceptLoop() {
  while (g_running.load()) {
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(g_listener, &rd);
    timeval tv{0, 200000};
    if (select(0, &rd, nullptr, nullptr, &tv) <= 0) continue;

    SOCKET client = accept(g_listener, nullptr, nullptr);
    if (client == INVALID_SOCKET) continue;
    Remember(std::thread(HandleClient, client));
  }
}

}  // namespace

bool ProxyStart(int port, int* bound_port) {
  bool expected = false;
  if (!g_running.compare_exchange_strong(expected, true)) return true;

  g_listener = ListenTcp(port, bound_port);
  if (g_listener == INVALID_SOCKET) {
    g_running.store(false);
    return false;
  }
  g_accept = std::thread(AcceptLoop);
  LogLine("proxy: listening on %d", port);
  return true;
}

void ProxyStop() {
  if (!g_running.exchange(false)) return;
  if (g_listener != INVALID_SOCKET) {
    closesocket(g_listener);
    g_listener = INVALID_SOCKET;
  }
  if (g_accept.joinable()) g_accept.join();

  std::vector<std::thread> workers;
  {
    std::lock_guard<std::mutex> lock(g_threads_mu);
    workers.swap(g_workers);
  }
  for (auto& t : workers) {
    if (t.joinable()) t.detach();
  }
}

uint64_t ProxyBytesUp() { return g_up.load(); }
uint64_t ProxyBytesDown() { return g_down.load(); }
bool ProxyListening() { return g_running.load(); }

}  // namespace fp
