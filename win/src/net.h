#pragma once

#include <winsock2.h>

#include <string>
#include <vector>

namespace fp {

void NetInit();
void NetShutdown();

// Binds a listening socket on all interfaces. Returns INVALID_SOCKET and logs
// if the port is taken. bound_port receives the actual port (useful with 0).
SOCKET ListenTcp(int port, int* bound_port);

// A connected stream socket with a small read buffer, so a line can be read
// whole without losing the bytes that follow it.
class Conn {
 public:
  Conn() = default;
  explicit Conn(SOCKET s);
  ~Conn();
  Conn(Conn&& other) noexcept;
  Conn& operator=(Conn&& other) noexcept;
  Conn(const Conn&) = delete;
  Conn& operator=(const Conn&) = delete;

  bool valid() const { return s_ != INVALID_SOCKET; }
  SOCKET handle() const { return s_; }
  std::string peer() const;

  bool ReadLine(std::string& out, int timeout_ms);
  bool ReadExact(void* dst, size_t n, int timeout_ms);
  bool WriteAll(const void* src, size_t n);
  bool WriteLine(const std::string& line);
  void Close();

 private:
  bool Fill(int timeout_ms);

  SOCKET s_ = INVALID_SOCKET;
  std::string pending_;
  std::string peer_;
};

}  // namespace fp
