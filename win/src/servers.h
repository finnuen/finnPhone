#pragma once

#include <cstddef>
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

// Holds the control link for a whole file: a FILE header and its bytes must
// not be split by another writer. Write the header and the payload, then let
// it go out of scope.
class PhoneFileWriter {
 public:
  PhoneFileWriter();
  ~PhoneFileWriter();
  PhoneFileWriter(const PhoneFileWriter&) = delete;
  PhoneFileWriter& operator=(const PhoneFileWriter&) = delete;

  bool valid() const;
  bool Write(const void* data, size_t n);

 private:
  struct Impl;
  Impl* impl_ = nullptr;
};

}  // namespace fp
