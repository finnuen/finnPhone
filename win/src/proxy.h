#pragma once

#include <cstdint>

namespace fp {

// SOCKS5 on the tether port, for the phone's VpnService. Username is the
// session id from the control handshake, so only the phone that is currently
// connected can use this computer as a proxy.
bool ProxyStart(int port, int* bound_port);
void ProxyStop();

// Totals since start, for the window's status line.
uint64_t ProxyBytesUp();
uint64_t ProxyBytesDown();

// Used by --selftest.
bool ProxyListening();

}  // namespace fp
