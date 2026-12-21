#pragma once

namespace fp {

class FrameSurface;

// Serves the picture the window is showing as an MJPEG stream over HTTP, on
// 127.0.0.1 only: this is not an authenticated service, so it must not be
// reachable from the network. OBS, VLC and a browser can open
// http://127.0.0.1:<port>/ ; http://127.0.0.1:<port>/snapshot answers one JPEG.
bool StartStreamServer(FrameSurface* surface, int port);
void StopStreamServer();

}  // namespace fp
