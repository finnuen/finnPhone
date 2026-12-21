// The picture as an MJPEG stream over HTTP, so a program on this computer can
// read what the window shows - OBS as a media source, VLC, a browser. Bound to
// 127.0.0.1 on purpose: nothing here authenticates, and the phone's screen is
// private.
//
// One thread accepts, one encodes the latest frame to JPEG, one per client
// writes it. The encode thread only works when a client is connected, and all
// clients share the one JPEG instead of each encoding its own.

#include "stream_server.h"

#include <winsock2.h>
#include <windows.h>
#include <wincodec.h>

#include <atomic>
#include <mutex>
#include <thread>
#include <vector>

#include "common.h"
#include "net.h"
#include "surface.h"

namespace fp {
namespace {

FrameSurface* g_surface = nullptr;
SOCKET g_listen = INVALID_SOCKET;
std::atomic<bool> g_run{false};
std::thread g_accept;
std::thread g_encode;

// The newest JPEG, guarded by g_jpeg_mu, and the picture version it is of.
std::mutex g_jpeg_mu;
std::vector<uint8_t> g_jpeg;
uint64_t g_jpeg_version = 0;

// Client sockets, so StopStreamServer can unblock a thread stuck in send().
std::mutex g_clients_mu;
std::vector<SOCKET> g_clients;
std::atomic<int> g_client_count{0};

bool EncodeJpeg(IWICImagingFactory* factory, const Frame& frame,
                std::vector<uint8_t>& out) {
  out.clear();
  IStream* stream = nullptr;
  if (FAILED(CreateStreamOnHGlobal(nullptr, TRUE, &stream))) return false;

  IWICBitmapEncoder* encoder = nullptr;
  IWICBitmapFrameEncode* wic_frame = nullptr;
  IWICBitmap* bitmap = nullptr;
  bool ok = false;
  do {
    if (FAILED(factory->CreateEncoder(GUID_ContainerFormatJpeg, nullptr, &encoder))) break;
    if (FAILED(encoder->Initialize(stream, WICBitmapEncoderNoCache))) break;

    IPropertyBag2* props = nullptr;
    if (FAILED(encoder->CreateNewFrame(&wic_frame, &props))) break;
    if (props) {
      PROPBAG2 option = {};
      option.pstrName = const_cast<LPOLESTR>(L"ImageQuality");
      VARIANT value;
      VariantInit(&value);
      value.vt = VT_R4;
      value.fltVal = 0.85f;
      props->Write(1, &option, &value);
    }
    if (FAILED(wic_frame->Initialize(props))) {
      if (props) props->Release();
      break;
    }
    if (props) props->Release();

    if (FAILED(wic_frame->SetSize((UINT)frame.width, (UINT)frame.height))) break;
    WICPixelFormatGUID format = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(wic_frame->SetPixelFormat(&format))) break;
    if (FAILED(factory->CreateBitmapFromMemory(
            (UINT)frame.width, (UINT)frame.height, GUID_WICPixelFormat32bppBGRA,
            (UINT)frame.width * 4, (UINT)frame.bgra.size(),
            const_cast<BYTE*>(frame.bgra.data()), &bitmap))) {
      break;
    }
    if (FAILED(wic_frame->WriteSource(bitmap, nullptr))) break;
    if (FAILED(wic_frame->Commit())) break;
    if (FAILED(encoder->Commit())) break;

    // Read the JPEG back out of the stream: exact length from the stream
    // itself, not from the allocation size.
    STATSTG stat = {};
    if (FAILED(stream->Stat(&stat, STATFLAG_NONAME))) break;
    ULONG size = (ULONG)stat.cbSize.QuadPart;
    LARGE_INTEGER zero = {};
    if (FAILED(stream->Seek(zero, STREAM_SEEK_SET, nullptr))) break;
    out.resize(size);
    ULONG read = 0;
    if (FAILED(stream->Read(out.data(), size, &read)) || read != size) {
      out.clear();
      break;
    }
    ok = true;
  } while (false);

  if (bitmap) bitmap->Release();
  if (wic_frame) wic_frame->Release();
  if (encoder) encoder->Release();
  if (stream) stream->Release();
  return ok;
}

void EncodeLoop() {
  CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  IWICImagingFactory* factory = nullptr;
  CoCreateInstance(
      CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
      IID_PPV_ARGS(&factory));

  Frame frame;
  std::vector<uint8_t> jpeg;
  uint64_t last = 0;
  while (g_run.load()) {
    if (!g_surface || g_client_count.load() == 0 || !factory) {
      Sleep(20);
      continue;
    }
    uint64_t version = g_surface->Version();
    if (version == last) {
      Sleep(10);
      continue;
    }
    if (!g_surface->Copy(frame)) {
      last = version;
      Sleep(10);
      continue;
    }
    last = version;
    if (EncodeJpeg(factory, frame, jpeg)) {
      std::lock_guard<std::mutex> lock(g_jpeg_mu);
      g_jpeg.swap(jpeg);
      g_jpeg_version = version;
    } else {
      static bool logged = false;
      if (!logged) {
        logged = true;
        LogLine("stream: JPEG encoding failed");
      }
      Sleep(100);
    }
  }
  if (factory) factory->Release();
  CoUninitialize();
}

std::string HttpHead(const char* type, size_t length) {
  std::string head = "HTTP/1.1 200 OK\r\nConnection: close\r\nContent-Type: ";
  head += type;
  head += "\r\n";
  if (length > 0) head += "Content-Length: " + std::to_string(length) + "\r\n";
  head += "\r\n";
  return head;
}

void ClientLoop(SOCKET s) {
  g_client_count.fetch_add(1);
  {
    std::lock_guard<std::mutex> lock(g_clients_mu);
    g_clients.push_back(s);
  }

  Conn conn(s);
  std::string line;
  std::string path = "/";
  if (conn.ReadLine(line, 3000)) {
    auto parts = SplitWs(line);
    if (parts.size() >= 2) path = parts[1];
  }
  // The request headers are not read for anything, but they are drained so the
  // socket starts clean.
  while (conn.ReadLine(line, 1000) && !line.empty() && line != "\r") {
  }

  if (path.find("snapshot") != std::string::npos) {
    // The encoder thread may not have produced anything yet: this client could
    // be the first one. Wait briefly for a picture rather than say "none".
    std::vector<uint8_t> jpeg;
    for (int i = 0; i < 150; ++i) {
      {
        std::lock_guard<std::mutex> lock(g_jpeg_mu);
        if (!g_jpeg.empty()) jpeg = g_jpeg;
      }
      if (!jpeg.empty()) break;
      Sleep(10);
    }
    if (jpeg.empty()) {
      const char* msg = "HTTP/1.1 503 Service Unavailable\r\nConnection: close\r\n"
                        "Content-Type: text/plain\r\n\r\nno picture yet\n";
      conn.WriteAll(msg, strlen(msg));
    } else {
      std::string head = HttpHead("image/jpeg", jpeg.size());
      if (conn.WriteAll(head.data(), head.size())) {
        conn.WriteAll(jpeg.data(), jpeg.size());
      }
    }
  } else {
    std::string head = HttpHead("multipart/x-mixed-replace; boundary=frame", 0);
    if (conn.WriteAll(head.data(), head.size())) {
      std::vector<uint8_t> jpeg;
      uint64_t sent = 0;
      while (g_run.load()) {
        uint64_t version = 0;
        {
          std::lock_guard<std::mutex> lock(g_jpeg_mu);
          version = g_jpeg_version;
          if (version != sent && !g_jpeg.empty()) jpeg = g_jpeg;
        }
        if (version == sent || jpeg.empty()) {
          Sleep(10);
          continue;
        }
        sent = version;
        std::string part = "--frame\r\nContent-Type: image/jpeg\r\nContent-Length: " +
                           std::to_string(jpeg.size()) + "\r\n\r\n";
        if (!conn.WriteAll(part.data(), part.size())) break;
        if (!conn.WriteAll(jpeg.data(), jpeg.size())) break;
        if (!conn.WriteAll("\r\n", 2)) break;
      }
    }
  }

  {
    std::lock_guard<std::mutex> lock(g_clients_mu);
    for (auto it = g_clients.begin(); it != g_clients.end(); ++it) {
      if (*it == s) {
        g_clients.erase(it);
        break;
      }
    }
  }
  g_client_count.fetch_sub(1);
}

void AcceptLoop() {
  while (g_run.load()) {
    fd_set rd;
    FD_ZERO(&rd);
    FD_SET(g_listen, &rd);
    timeval tv{0, 200000};
    if (select(0, &rd, nullptr, nullptr, &tv) <= 0) continue;
    SOCKET c = accept(g_listen, nullptr, nullptr);
    if (c == INVALID_SOCKET) continue;
    std::thread(ClientLoop, c).detach();
  }
}

}  // namespace

bool StartStreamServer(FrameSurface* surface, int port) {
  if (g_run.load()) return true;
  if (!surface || port <= 0 || port > 65535) return false;

  SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
  if (s == INVALID_SOCKET) {
    LogLine("stream: no socket (%d)", WSAGetLastError());
    return false;
  }
  sockaddr_in addr = {};
  addr.sin_family = AF_INET;
  addr.sin_port = htons((u_short)port);
  addr.sin_addr.s_addr = inet_addr("127.0.0.1");
  if (bind(s, (sockaddr*)&addr, sizeof(addr)) != 0 || listen(s, SOMAXCONN) != 0) {
    LogLine("stream: cannot listen on 127.0.0.1:%d (%d)", port, WSAGetLastError());
    closesocket(s);
    return false;
  }

  g_surface = surface;
  g_listen = s;
  g_run = true;
  g_accept = std::thread(AcceptLoop);
  g_encode = std::thread(EncodeLoop);
  LogLine("stream: http://127.0.0.1:%d/ (MJPEG), /snapshot for one JPEG", port);
  return true;
}

void StopStreamServer() {
  if (!g_run.exchange(false)) return;
  if (g_listen != INVALID_SOCKET) {
    closesocket(g_listen);
    g_listen = INVALID_SOCKET;
  }
  // A client thread blocked in send() on a stopped reader would never see
  // g_run; shutting the socket down wakes it.
  {
    std::lock_guard<std::mutex> lock(g_clients_mu);
    for (SOCKET c : g_clients) shutdown(c, SD_BOTH);
  }
  if (g_accept.joinable()) g_accept.join();
  if (g_encode.joinable()) g_encode.join();
}

}  // namespace fp
