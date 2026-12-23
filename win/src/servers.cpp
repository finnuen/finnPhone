#include "servers.h"

#include "app.h"
#include "common.h"
#include "decoder.h"
#include "file_transfer.h"
#include "gpu.h"
#include "net.h"
#include "proxy.h"

#include <iphlpapi.h>
#include <ipifcons.h>
#include <iptypes.h>
#include <ws2tcpip.h>

#include <atomic>
#include <cstring>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#pragma comment(lib, "iphlpapi.lib")

namespace fp {
namespace {

std::string ComputerName();

struct Session {
  std::string sid;
  std::string device;
  Conn control;
  std::mutex write_mu;
  std::atomic<bool> closed{false};
  std::atomic<uint64_t> last_active{0};
  int w = 0;
  int h = 0;
  int rot = 0;
  int dpi = 0;

  void Send(const std::string& line) {
    std::lock_guard<std::mutex> lock(write_mu);
    if (!closed.load()) control.WriteLine(line);
  }

  void Close() {
    std::lock_guard<std::mutex> lock(write_mu);
    closed.store(true);
    control.Close();
  }
};

std::mutex g_session_mu;
std::shared_ptr<Session> g_session;

// One device for every stream; the decoder attaches its manager per connection.
GpuOutput g_gpu;

SOCKET g_listen_control = INVALID_SOCKET;
SOCKET g_listen_video = INVALID_SOCKET;
std::thread g_thread_control;
std::thread g_thread_video;
std::thread g_thread_discovery;
std::atomic<bool> g_running{false};
bool g_control_only = false;

std::mutex g_auth_mu;
int g_auth_failures = 0;
uint64_t g_auth_lock_until = 0;

void PostSessionChanged() {
  if (g_app.hwnd) PostMessageW(g_app.hwnd, WM_APP_SESSION, 0, 0);
}

void PostFrame() {
  if (g_app.hwnd) PostMessageW(g_app.hwnd, WM_APP_FRAME, 0, 0);
}

std::shared_ptr<Session> FindSession(const std::string& sid) {
  std::lock_guard<std::mutex> lock(g_session_mu);
  if (g_session && g_session->sid == sid && !g_session->closed.load()) {
    return g_session;
  }
  return nullptr;
}

std::shared_ptr<Session> CurrentSession() {
  std::lock_guard<std::mutex> lock(g_session_mu);
  return g_session;
}

void ClearSession(const std::shared_ptr<Session>& s) {
  bool changed = false;
  {
    std::lock_guard<std::mutex> lock(g_session_mu);
    if (g_session == s) {
      g_session.reset();
      changed = true;
    }
  }
  if (changed) {
    {
      std::lock_guard<std::mutex> lock(g_app.state_mu);
      g_app.session_live = false;
      g_app.device.clear();
      g_app.surface.Clear();
    }
    PostSessionChanged();
  }
}

bool PinLockedOut() {
  std::lock_guard<std::mutex> lock(g_auth_mu);
  return g_auth_lock_until > NowMs();
}

void NoteAuthFailure() {
  std::lock_guard<std::mutex> lock(g_auth_mu);
  ++g_auth_failures;
  if (g_auth_failures >= 8) {
    g_auth_lock_until = NowMs() + 5 * 60 * 1000;
    g_auth_failures = 0;
    LogLine("auth: too many failures, locked for 5 minutes");
  }
}

void NoteAuthSuccess() {
  std::lock_guard<std::mutex> lock(g_auth_mu);
  g_auth_failures = 0;
  g_auth_lock_until = 0;
}

// ---------------------------------------------------------------- control

void HandleControl(Conn conn) {
  std::string line;
  if (!conn.ReadLine(line, 6000)) {
    // A bare connect and close is the phone asking whether anything is
    // listening (the USB probe); it is not an error worth a log line.
    return;
  }

  auto parts = SplitWs(line);
  if (parts.size() != 5 || parts[0] != "HELLO") {
    conn.WriteLine("DENY proto");
    return;
  }
  if (parts[1] != "1") {
    conn.WriteLine("DENY proto");
    return;
  }

  std::string device = Base64Decode(parts[2]);
  if (device.empty()) device = "phone";
  const std::string& nonce = parts[3];
  const std::string& auth = parts[4];

  bool ok = false;
  bool send_token = false;

  if (StartsWith(auth, "pin:")) {
    if (PinLockedOut()) {
      conn.WriteLine("DENY locked");
      LogLine("control: %s tried the pin while locked", conn.peer().c_str());
      return;
    }
    if (ConstantTimeEquals(auth.substr(4), g_app.settings.pin)) {
      ok = true;
      send_token = true;
    } else {
      NoteAuthFailure();
      conn.WriteLine("DENY pin");
      LogLine("control: wrong pin from %s (%s)", conn.peer().c_str(),
              device.c_str());
      return;
    }
  } else if (StartsWith(auth, "hmac:")) {
    std::string expect = HmacSha256Hex(g_app.settings.token, nonce);
    if (!expect.empty() && ConstantTimeEquals(auth.substr(5), expect)) {
      ok = true;
    } else {
      conn.WriteLine("DENY auth");
      LogLine("control: wrong token from %s (%s)", conn.peer().c_str(),
              device.c_str());
      return;
    }
  }

  if (!ok) {
    conn.WriteLine("DENY auth");
    return;
  }

  // A phone that is already connected and alive keeps the session; one that has
  // gone quiet is replaced rather than blocking the user with "busy".
  auto previous = CurrentSession();
  if (previous && !previous->closed.load() &&
      previous->last_active.load() + 10000 > NowMs()) {
    conn.WriteLine("DENY busy");
    LogLine("control: busy, rejected %s", device.c_str());
    return;
  }
  if (previous) previous->Close();

  std::string sid = RandomHex(16);
  if (sid.size() != 32) {
    conn.WriteLine("DENY auth");
    return;
  }

  NoteAuthSuccess();

  auto session = std::make_shared<Session>();
  session->sid = sid;
  session->device = device;
  session->control = std::move(conn);
  session->last_active.store(NowMs());

  std::string welcome =
      "WELCOME 1 " + sid + " " + Base64Encode(ComputerName()) + " VPORT " +
      std::to_string(g_app.settings.port_video) + " TPORT " +
      std::to_string(g_app.settings.port_tether);
  if (send_token) welcome += " TOKEN " + g_app.settings.token;
  session->Send(welcome);

  {
    std::lock_guard<std::mutex> lock(g_session_mu);
    g_session = session;
  }
  {
    std::lock_guard<std::mutex> lock(g_app.state_mu);
    g_app.device = device;
    g_app.session_live = true;
    g_app.surface.Clear();
  }
  {
    std::lock_guard<std::mutex> lock(g_app.state_mu);
    g_app.settings.last_device = device;
  }
  SaveSettings(g_app.settings);

  LogLine("control: %s connected as %s from %s", device.c_str(), sid.c_str(),
          session->control.peer().c_str());
  PostSessionChanged();

  std::string incoming;
  while (!session->closed.load()) {
    if (!session->control.ReadLine(incoming, 20000)) {
      LogLine("control: %s closed (timeout or reset)", device.c_str());
      break;
    }
    session->last_active.store(NowMs());

    auto p = SplitWs(incoming);
    if (p.empty()) continue;

    if (p[0] == "PING") {
      session->Send("PONG");
    } else if (p[0] == "SIZE" && p.size() >= 5) {
      session->w = atoi(p[1].c_str());
      session->h = atoi(p[2].c_str());
      session->rot = atoi(p[3].c_str());
      session->dpi = atoi(p[4].c_str());
      LogLine("control: screen %dx%d rot %d dpi %d", session->w, session->h,
              session->rot, session->dpi);
      PostSessionChanged();
    } else if (p[0] == "CLIP" && p.size() >= 2) {
      // The phone answered COPY with the text of its focused field.
      std::string text = Base64Decode(p[1]);
      if (!text.empty() && WriteClipboardUtf8(g_app.hwnd, text)) {
        LogLine("control: clipboard from phone (%zu bytes)", text.size());
      }
    } else if (p[0] == "FILE" && p.size() >= 3) {
      // A file follows on this same connection: the line reader has kept the
      // bytes behind the line, so they are still there to read exactly.
      uint64_t size = strtoull(p[2].c_str(), nullptr, 10);
      ReceiveFileFromPhone(session->control, Base64Decode(p[1]), size);
    } else if (p[0] == "FILESAVED" && p.size() >= 2) {
      LogLine("phone saved '%s'", Base64Decode(p[1]).c_str());
    } else if (p[0] == "FILEFAIL" && p.size() >= 2) {
      LogLine("phone could not save '%s'", Base64Decode(p[1]).c_str());
    } else {
      LogLine("control: ignored '%s'", incoming.c_str());
    }
  }

  session->Close();
  ClearSession(session);
  LogLine("control: %s gone", device.c_str());
}

void ControlAcceptLoop() {
  while (g_running.load()) {
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(g_listen_control, &rd);
    timeval tv{0, 200000};
    int ready = select(0, &rd, nullptr, nullptr, &tv);
    if (ready <= 0) continue;

    sockaddr_in from{};
    int len = sizeof(from);
    SOCKET c = accept(g_listen_control, (sockaddr*)&from, &len);
    if (c == INVALID_SOCKET) continue;

    char host[64] = {0};
    inet_ntop(AF_INET, &from.sin_addr, host, sizeof(host));
    LogLine("control: connection from %s", host);

    std::thread(HandleControl, Conn(c)).detach();
  }
}

// ---------------------------------------------------------------- video

void HandleVideo(Conn conn) {
  // Media Foundation decoders are COM objects, and this thread has its own COM
  // apartment: without this every CoCreateInstance returns CO_E_NOTINITIALIZED.
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);

  std::string line;
  if (!conn.ReadLine(line, 6000)) {
    CoUninitialize();
    return;
  }

  auto parts = SplitWs(line);
  if (parts.size() != 3 || parts[0] != "VIDEO" || parts[1] != "1") {
    LogLine("video: bad hello '%s'", line.c_str());
    CoUninitialize();
    return;
  }

  auto session = FindSession(parts[2]);
  if (!session) {
    LogLine("video: unknown session %s", parts[2].c_str());
    CoUninitialize();
    return;
  }

  // Tell the phone what this machine can decode, before it starts capturing.
  // A software-only decoder cannot keep up with 860x1920 at 30 fps; a GPU one
  // can, and the picture is sharper for it.
  {
    bool gpu = g_app.settings.gpu_decode && g_gpu.ready();
    std::string hint = "SCALE " + std::to_string(gpu ? 1920 : 1280) + "\n";
    conn.WriteAll(hint.data(), hint.size());
  }

  H264Decoder decoder;
  if (g_app.settings.gpu_decode && g_gpu.ready()) decoder.SetGpu(&g_gpu);
  std::vector<uint8_t> frame;
  std::vector<uint8_t> payload;
  int frames = 0;
  int last_w = 0, last_h = 0;
  uint64_t started = NowMs();

  // Only the newest video connection may clear the picture when it ends: a
  // reconnect starts before the old thread has finished.
  static std::atomic<int> generation{0};
  const int my_generation = ++generation;

  while (g_running.load() && !session->closed.load()) {
    unsigned char header[13];
    // No timeout: a still phone screen legitimately sends nothing for a while,
    // and the control link is what decides whether the session is over.
    if (!conn.ReadExact(header, sizeof(header), 0)) break;

    uint32_t len = (uint32_t)header[0] | ((uint32_t)header[1] << 8) |
                   ((uint32_t)header[2] << 16) | ((uint32_t)header[3] << 24);
    // len counts everything after the length field: flags, width, height and
    // the payload. The 13 header bytes have already been read.
    if (len < 9 || len > 8 * 1024 * 1024) {
      LogLine("video: implausible packet length %u (header %02x %02x %02x %02x "
              "%02x %02x %02x %02x ...)",
              len, header[0], header[1], header[2], header[3], header[4],
              header[5], header[6], header[7]);
      break;
    }
    uint32_t payload_len = len - 9;
    int w = (int)((uint32_t)header[5] | ((uint32_t)header[6] << 8) |
                  ((uint32_t)header[7] << 16) | ((uint32_t)header[8] << 24));
    int h = (int)((uint32_t)header[9] | ((uint32_t)header[10] << 8) |
                  ((uint32_t)header[11] << 16) | ((uint32_t)header[12] << 24));

    payload.resize(payload_len);
    if (!conn.ReadExact(payload.data(), payload_len, 0)) break;

    // A new size is a new stream: the decoder is rebuilt from the keyframe
    // that carries the new SPS and PPS, instead of being left to renegotiate
    // its output type mid-stream (which it does not do reliably).
    if ((w != last_w || h != last_h) && last_w != 0) {
      LogLine("video: picture %dx%d -> %dx%d, rebuilding the decoder",
              last_w, last_h, w, h);
      decoder.Reset();
      if (g_app.settings.gpu_decode && g_gpu.ready()) decoder.SetGpu(&g_gpu);
      RequestKeyframe();
      PostMessage(g_app.hwnd, WM_APP_PICTURE, 0, 0);
    }
    last_w = w;
    last_h = h;
    g_app.stream_w.store(w);
    g_app.stream_h.store(h);
    decoder.SetCrop(w, h);

    int ow = 0, oh = 0;
    decoder.SetPresentSize(g_app.present_w.load(), g_app.present_h.load());
    if (decoder.Feed(payload.data(), payload.size(), frame, ow, oh)) {
      if (ow > 0 && oh > 0) {
        g_app.surface.Set(frame.data(), ow, oh);
        PostFrame();
        ++frames;
      }
    } else if (decoder.GpuFailed()) {
      // The GPU path did not survive the first frame; rebuild without it and
      // ask the phone for a keyframe to start over.
      LogLine("video: GPU decode failed, switching to software");
      decoder.SetGpu(nullptr);
      decoder.Reset();
      RequestKeyframe();
    }

    if (frames == 1) {
      LogLine("video: first picture %dx%d from stream %dx%d", ow, oh, w, h);
    }

    (void)w;
    (void)h;
  }

  uint64_t span = NowMs() - started;
  LogLine("video: %s closed after %d frames in %llu ms", session->device.c_str(),
          frames, (unsigned long long)span);

  // A stream that ended leaves the last picture behind; that picture is no
  // longer true, so the window goes back to saying what is happening.
  if (generation.load() == my_generation) {
    g_app.surface.Clear();
    PostFrame();
  }
  CoUninitialize();
  // A dropped video stream means the phone stopped sharing; the control
  // connection decides whether the whole session is over.
}

void VideoAcceptLoop() {
  while (g_running.load()) {
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(g_listen_video, &rd);
    timeval tv{0, 200000};
    int ready = select(0, &rd, nullptr, nullptr, &tv);
    if (ready <= 0) continue;

    SOCKET c = accept(g_listen_video, nullptr, nullptr);
    if (c == INVALID_SOCKET) continue;
    std::thread(HandleVideo, Conn(c)).detach();
  }
}

// ---------------------------------------------------------------- discovery

std::string ComputerName() {
  wchar_t name[MAX_COMPUTERNAME_LENGTH + 1];
  DWORD len = MAX_COMPUTERNAME_LENGTH + 1;
  if (!GetComputerNameW(name, &len)) return "PC";
  return WideToUtf8(name);
}

void SendTo(SOCKET s, uint32_t addr, uint16_t port, const std::string& payload) {
  sockaddr_in to{};
  to.sin_family = AF_INET;
  to.sin_addr.s_addr = addr;
  to.sin_port = htons(port);
  sendto(s, payload.data(), (int)payload.size(), 0, (sockaddr*)&to, sizeof(to));
}

// A packet sent from a socket bound to a particular address leaves through that
// adapter. Without the bind Windows picks one interface by route metric, and on
// a machine with both a cable and Wi-Fi the phone can end up on the other one.
bool SendFrom(uint32_t local_addr, uint32_t dest_addr, uint16_t port,
              const std::string& payload) {
  SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET) return false;

  BOOL bcast = TRUE;
  setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char*)&bcast, sizeof(bcast));

  sockaddr_in from{};
  from.sin_family = AF_INET;
  from.sin_addr.s_addr = local_addr;
  from.sin_port = 0;
  bool ok = bind(s, (sockaddr*)&from, sizeof(from)) == 0;

  if (ok) {
    sockaddr_in to{};
    to.sin_family = AF_INET;
    to.sin_addr.s_addr = dest_addr;
    to.sin_port = htons(port);
    ok = sendto(s, payload.data(), (int)payload.size(), 0, (sockaddr*)&to,
                sizeof(to)) != SOCKET_ERROR;
  }
  closesocket(s);
  return ok;
}

void DiscoveryLoop() {
  SOCKET s = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
  if (s == INVALID_SOCKET) return;
  BOOL bcast = TRUE;
  setsockopt(s, SOL_SOCKET, SO_BROADCAST, (const char*)&bcast, sizeof(bcast));

  const std::string name = ComputerName();
  const std::string payload = "FINNPHONE 1 " + Base64Encode(name) + " " +
                              std::to_string(g_app.settings.port_control) + " 1";
  const uint16_t port = (uint16_t)g_app.settings.port_discovery;

  while (g_running.load()) {
    SendTo(s, htonl(INADDR_BROADCAST), port, payload);

    // Some adapters drop 255.255.255.255 but take the directed broadcast, and
    // a machine with two interfaces needs one send per interface.
    ULONG size = 16 * 1024;
    std::vector<uint8_t> buffer(size);
    auto* addrs = (IP_ADAPTER_ADDRESSES*)buffer.data();
    ULONG rc = GetAdaptersAddresses(
        AF_INET,
        GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
        nullptr, addrs, &size);
    static bool logged = false;
    if (rc == ERROR_SUCCESS) {
      for (auto* adapter = addrs; adapter; adapter = adapter->Next) {
        if (adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
        if (adapter->OperStatus != IfOperStatusUp) continue;
        for (auto* ua = adapter->FirstUnicastAddress; ua; ua = ua->Next) {
          if (!ua->Address.lpSockaddr) continue;
          if (ua->Address.lpSockaddr->sa_family != AF_INET) continue;
          uint32_t addr = ((sockaddr_in*)ua->Address.lpSockaddr)->sin_addr.s_addr;
          int prefix = (int)ua->OnLinkPrefixLength;
          if (prefix <= 0 || prefix >= 32) continue;
          uint32_t mask = prefix == 0 ? 0 : htonl(0xFFFFFFFFu << (32 - prefix));
          uint32_t bcast_addr = (addr & mask) | ~mask;
          bool ok = SendFrom(addr, bcast_addr, port, payload);
          if (!logged) {
            char text[64] = {0};
            inet_ntop(AF_INET, &bcast_addr, text, sizeof(text));
            LogLine("discovery: announcing to %s via %s -> %s", text,
                    WideToUtf8(adapter->FriendlyName).c_str(),
                    ok ? "sent" : "failed");
          }
        }
      }
      logged = true;
    } else if (!logged) {
      LogLine("discovery: GetAdaptersAddresses failed (%lu)", rc);
      logged = true;
    }

    for (int i = 0; i < 20 && g_running.load(); ++i) Sleep(100);
  }

  closesocket(s);
}

}  // namespace

// ---------------------------------------------------------------- public

bool StartAllServers() {
  bool expected = false;
  if (!g_running.compare_exchange_strong(expected, true)) return true;

  int bound = 0;
  g_listen_control = ListenTcp(g_app.settings.port_control, &bound);
  if (g_listen_control == INVALID_SOCKET) {
    g_running.store(false);
    return false;
  }
  g_listen_video = ListenTcp(g_app.settings.port_video, &bound);
  if (g_listen_video == INVALID_SOCKET) {
    closesocket(g_listen_control);
    g_listen_control = INVALID_SOCKET;
    g_running.store(false);
    return false;
  }

  g_thread_control = std::thread(ControlAcceptLoop);
  g_thread_video = std::thread(VideoAcceptLoop);
  g_thread_discovery = std::thread(DiscoveryLoop);

  // The tether listener is not fatal: the mirror works without it, and the
  // phone says so when it cannot reach it.
  if (!ProxyStart(g_app.settings.port_tether, nullptr)) {
    LogLine("proxy: tether port %d is busy", g_app.settings.port_tether);
  }

  if (g_app.settings.gpu_decode) {
    g_gpu.Init();
  }

  LogLine("servers: listening on %d (control) and %d (video), announcing on %d",
          g_app.settings.port_control, g_app.settings.port_video,
          g_app.settings.port_discovery);
  return true;
}

void StopAllServers() {
  if (!g_running.exchange(false)) return;

  ProxyStop();
  g_gpu.Shutdown();

  if (g_listen_control != INVALID_SOCKET) {
    closesocket(g_listen_control);
    g_listen_control = INVALID_SOCKET;
  }
  if (g_listen_video != INVALID_SOCKET) {
    closesocket(g_listen_video);
    g_listen_video = INVALID_SOCKET;
  }
  {
    auto s = CurrentSession();
    if (s) s->Close();
  }
  if (g_thread_control.joinable()) g_thread_control.join();
  if (g_thread_video.joinable()) g_thread_video.join();
  if (g_thread_discovery.joinable()) g_thread_discovery.join();
  LogLine("servers: stopped");
}

bool ServersListening() { return g_running.load(); }

bool StartControlServerOnly(int port, int* bound_port) {
  g_control_only = true;
  g_running.store(true);
  int bound = 0;
  g_listen_control = ListenTcp(port, &bound);
  if (g_listen_control == INVALID_SOCKET) {
    g_running.store(false);
    return false;
  }
  if (bound_port) *bound_port = bound;
  g_thread_control = std::thread(ControlAcceptLoop);
  return true;
}

void StopControlServerOnly() {
  if (!g_control_only) return;
  g_running.store(false);
  if (g_listen_control != INVALID_SOCKET) {
    closesocket(g_listen_control);
    g_listen_control = INVALID_SOCKET;
  }
  if (g_thread_control.joinable()) g_thread_control.join();
  g_control_only = false;
}

bool HasSession() {
  std::lock_guard<std::mutex> lock(g_session_mu);
  return g_session && !g_session->closed.load();
}

std::string CurrentDevice() {
  std::lock_guard<std::mutex> lock(g_session_mu);
  if (!g_session) return std::string();
  return g_session->device;
}

bool SessionSidMatches(const std::string& sid) {
  std::lock_guard<std::mutex> lock(g_session_mu);
  return g_session && !g_session->closed.load() && g_session->sid == sid;
}

void SendToPhone(const std::string& line) {
  auto s = CurrentSession();
  if (s) s->Send(line);
}

void RequestKeyframe() { SendToPhone("KEYFRAME"); }

void DisconnectSession() {
  auto s = CurrentSession();
  if (!s) return;
  s->Send("STOP user");
  s->Close();
  ClearSession(s);
}

struct PhoneFileWriter::Impl {
  std::shared_ptr<Session> session;
  std::unique_lock<std::mutex> lock;
};

PhoneFileWriter::PhoneFileWriter() {
  auto session = CurrentSession();
  if (!session || session->closed.load()) return;
  auto* impl = new Impl{session, std::unique_lock<std::mutex>(session->write_mu)};
  if (session->closed.load()) {
    delete impl;
    return;
  }
  impl_ = impl;
}

PhoneFileWriter::~PhoneFileWriter() { delete impl_; }

bool PhoneFileWriter::valid() const { return impl_ != nullptr; }

bool PhoneFileWriter::Write(const void* data, size_t n) {
  if (!impl_) return false;
  return impl_->session->control.WriteAll(data, n);
}

}  // namespace fp
