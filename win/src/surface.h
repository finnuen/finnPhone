#pragma once

#include <cstdint>
#include <mutex>
#include <vector>

namespace fp {

struct Frame {
  std::vector<uint8_t> bgra;  // top-down, 4 bytes per pixel, BGRA order
  int width = 0;
  int height = 0;
};

// The one place the latest picture lives. The video thread writes it, the
// window reads it, and neither waits for the other for longer than a memcpy.
class FrameSurface {
 public:
  void Set(const uint8_t* bgra, int w, int h);
  void Clear();
  bool Copy(Frame& out) const;
  bool Size(int* w, int* h) const;
  bool Empty() const;

  // Rises whenever the picture changes. A reader that remembers the last
  // value can tell a new frame from the same one without comparing megabytes.
  uint64_t Version() const;

 private:
  mutable std::mutex mu_;
  Frame frame_;
  uint64_t version_ = 0;
};

// NV12 (limited range, 8 bit) to BGRA, per pixel, no libraries. Only the first
// out_width x out_height pixels are converted: the decoder pads a frame to a
// multiple of 16, and the padding decodes as bright green (Y=0, U=V=0).
void Nv12ToBgra(const uint8_t* y_plane, int y_stride, const uint8_t* uv_plane,
                int uv_stride, int out_width, int out_height,
                std::vector<uint8_t>& out);

}  // namespace fp
