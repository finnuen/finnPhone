#include "net.h"

#include <ws2tcpip.h>

#include <cstring>

#include "common.h"

namespace fp {

void NetInit() {
  WSADATA wsa;
  WSAStartup(MAKEWORD(2, 2), &wsa);
}

void NetShutdown() { WSACleanup(); }

SOCKET ListenTcp(int port, int* bound_port) {
  SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET) {
    LogLine("listen: socket failed (%d)", WSAGetLastError());
    return INVALID_SOCKET;
  }

  BOOL exclusive = TRUE;
  setsockopt(s, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, (const char*)&exclusive,
             sizeof(exclusive));

  sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_addr.s_addr = htonl(INADDR_ANY);
  addr.sin_port = htons((u_short)port);

  if (bind(s, (sockaddr*)&addr, sizeof(addr)) == SOCKET_ERROR) {
    LogLine("listen: bind %d failed (%d)", port, WSAGetLastError());
    closesocket(s);
    return INVALID_SOCKET;
  }
  if (listen(s, 8) == SOCKET_ERROR) {
    LogLine("listen: listen %d failed (%d)", port, WSAGetLastError());
    closesocket(s);
    return INVALID_SOCKET;
  }

  if (bound_port) {
    sockaddr_in actual{};
    int len = sizeof(actual);
    if (getsockname(s, (sockaddr*)&actual, &len) == 0) {
      *bound_port = ntohs(actual.sin_port);
    } else {
      *bound_port = port;
    }
  }
  return s;
}

Conn::Conn(SOCKET s) : s_(s) {
  if (s_ == INVALID_SOCKET) return;

  sockaddr_storage sa{};
  int len = sizeof(sa);
  if (getpeername(s_, (sockaddr*)&sa, &len) == 0) {
    char host[64] = {0};
    if (sa.ss_family == AF_INET) {
      inet_ntop(AF_INET, &((sockaddr_in*)&sa)->sin_addr, host, sizeof(host));
    } else if (sa.ss_family == AF_INET6) {
      inet_ntop(AF_INET6, &((sockaddr_in6*)&sa)->sin6_addr, host, sizeof(host));
    }
    peer_ = host;
  }
  if (peer_.empty()) peer_ = "?";

  int one = 1;
  setsockopt(s_, IPPROTO_TCP, TCP_NODELAY, (const char*)&one, sizeof(one));
  setsockopt(s_, SOL_SOCKET, SO_KEEPALIVE, (const char*)&one, sizeof(one));
}

Conn::~Conn() { Close(); }

Conn::Conn(Conn&& other) noexcept
    : s_(other.s_),
      pending_(std::move(other.pending_)),
      peer_(std::move(other.peer_)) {
  other.s_ = INVALID_SOCKET;
}

Conn& Conn::operator=(Conn&& other) noexcept {
  if (this != &other) {
    Close();
    s_ = other.s_;
    pending_ = std::move(other.pending_);
    peer_ = std::move(other.peer_);
    other.s_ = INVALID_SOCKET;
  }
  return *this;
}

std::string Conn::peer() const { return peer_; }

void Conn::Close() {
  if (s_ != INVALID_SOCKET) {
    shutdown(s_, SD_BOTH);
    closesocket(s_);
    s_ = INVALID_SOCKET;
  }
}

bool Conn::Fill(int timeout_ms) {
  if (s_ == INVALID_SOCKET) return false;

  fd_set rd;
  FD_ZERO(&rd);
  FD_SET(s_, &rd);
  timeval tv;
  tv.tv_sec = timeout_ms / 1000;
  tv.tv_usec = (timeout_ms % 1000) * 1000;

  int ready = select(0, &rd, nullptr, nullptr, &tv);
  if (ready <= 0) return false;

  char chunk[8192];
  int n = recv(s_, chunk, sizeof(chunk), 0);
  if (n <= 0) return false;
  pending_.append(chunk, (size_t)n);
  return true;
}

bool Conn::ReadLine(std::string& out, int timeout_ms) {
  uint64_t deadline = NowMs() + (uint64_t)timeout_ms;
  for (;;) {
    size_t nl = pending_.find('\n');
    if (nl != std::string::npos) {
      out.assign(pending_, 0, nl);
      pending_.erase(0, nl + 1);
      if (!out.empty() && out.back() == '\r') out.pop_back();
      // A peer that never sends a newline must not grow this without limit.
      return out.size() <= 65536;
    }
    if (pending_.size() > 65536) return false;

    uint64_t now = NowMs();
    if (now >= deadline) return false;
    if (!Fill((int)(deadline - now))) return false;
  }
}

bool Conn::ReadExact(void* dst, size_t n, int timeout_ms) {
  char* p = (char*)dst;
  size_t got = 0;

  if (!pending_.empty()) {
    size_t take = pending_.size() < n ? pending_.size() : n;
    memcpy(p, pending_.data(), take);
    pending_.erase(0, take);
    got = take;
  }

  if (got == n) return true;

  // timeout_ms <= 0 means wait forever. A quiet phone screen produces no frames
  // at all, and a timeout here used to close the stream on a still picture.
  if (timeout_ms <= 0) {
    while (got < n) {
      int r = recv(s_, p + got, (int)(n - got), 0);
      if (r <= 0) return false;
      got += (size_t)r;
    }
    return true;
  }

  uint64_t deadline = NowMs() + (uint64_t)timeout_ms;
  while (got < n) {
    size_t want = n - got;
    // Read straight into the destination; Fill() is only for line buffering.
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(s_, &rd);
    uint64_t now = NowMs();
    if (now >= deadline) return false;
    int left = (int)(deadline - now);
    timeval tv;
    tv.tv_sec = left / 1000;
    tv.tv_usec = (left % 1000) * 1000;
    int ready = select(0, &rd, nullptr, nullptr, &tv);
    if (ready <= 0) return false;
    int r = recv(s_, p + got, (int)want, 0);
    if (r <= 0) return false;
    got += (size_t)r;
  }
  return true;
}

bool Conn::WriteAll(const void* src, size_t n) {
  if (s_ == INVALID_SOCKET) return false;
  const char* p = (const char*)src;
  size_t sent = 0;
  while (sent < n) {
    int r = send(s_, p + sent, (int)(n - sent), 0);
    if (r <= 0) return false;
    sent += (size_t)r;
  }
  return true;
}

bool Conn::WriteLine(const std::string& line) {
  std::string with_newline = line;
  with_newline += '\n';
  return WriteAll(with_newline.data(), with_newline.size());
}

}  // namespace fp
