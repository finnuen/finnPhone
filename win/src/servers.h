#pragma once

#include <string>

namespace fp {

// Returns false when a listening port could not be taken; the caller reports
// it and exits, because a listener that cannot listen has nothing to offer.
bool StartAllServers();
void StopAllServers();
bool ServersListening();

// Used by --selftest: brings up only the control listener on a known port.
bool StartControlServerOnly(int port, int* bound_port);
void StopControlServerOnly();

bool HasSession();
std::string CurrentDevice();
// True when sid is the id of the live session: the tether checks it.
bool SessionSidMatches(const std::string& sid);

// Both are safe to call from the window thread; they do nothing when no phone
// is connected.
void SendToPhone(const std::string& line);
void RequestKeyframe();
void DisconnectSession();

}  // namespace fp
