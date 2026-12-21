#include "surface.h"

#include <cstring>

namespace fp {

void FrameSurface::Set(const uint8_t* bgra, int w, int h) {
  if (!bgra || w <= 0 || h <= 0) return;
  std::lock_guard<std::mutex> lock(mu_);
  size_t bytes = (size_t)w * (size_t)h * 4;
  frame_.bgra.resize(bytes);
  memcpy(frame_.bgra.data(), bgra, bytes);
  frame_.width = w;
  frame_.height = h;
  ++version_;
}

void FrameSurface::Clear() {
  std::lock_guard<std::mutex> lock(mu_);
  frame_.bgra.clear();
  frame_.width = 0;
  frame_.height = 0;
  ++version_;
}

bool FrameSurface::Copy(Frame& out) const {
  std::lock_guard<std::mutex> lock(mu_);
  if (frame_.bgra.empty()) return false;
  out = frame_;
  return true;
}

bool FrameSurface::Empty() const {
  std::lock_guard<std::mutex> lock(mu_);
  return frame_.bgra.empty();
}

bool FrameSurface::Size(int* w, int* h) const {
  std::lock_guard<std::mutex> lock(mu_);
  if (frame_.bgra.empty()) return false;
  if (w) *w = frame_.width;
  if (h) *h = frame_.height;
  return true;
}

uint64_t FrameSurface::Version() const {
  std::lock_guard<std::mutex> lock(mu_);
  return version_;
}

namespace {
inline uint8_t Clamp8(int v) {
  if (v < 0) return 0;
  if (v > 255) return 255;
  return (uint8_t)v;
}
}  // namespace

// The classic integer BT.601 matrix, limited range. The phone's encoder is 8-bit
// 4:2:0 and its output is what the eye judges, not a colourimeter.
void Nv12ToBgra(const uint8_t* y_plane, int y_stride, const uint8_t* uv_plane,
                int uv_stride, int out_width, int out_height,
                std::vector<uint8_t>& out) {
  out.resize((size_t)out_width * (size_t)out_height * 4);

  for (int y = 0; y < out_height; ++y) {
    const uint8_t* row_y = y_plane + (size_t)y * y_stride;
    const uint8_t* row_uv = uv_plane + (size_t)(y / 2) * uv_stride;
    uint8_t* dst = out.data() + (size_t)y * out_width * 4;

    for (int x = 0; x < out_width; ++x) {
      int c = (int)row_y[x] - 16;
      if (c < 0) c = 0;
      int u = (int)row_uv[(x / 2) * 2] - 128;
      int v = (int)row_uv[(x / 2) * 2 + 1] - 128;

      int r = (298 * c + 409 * v + 128) >> 8;
      int g = (298 * c - 100 * u - 208 * v + 128) >> 8;
      int b = (298 * c + 516 * u + 128) >> 8;

      dst[0] = Clamp8(b);
      dst[1] = Clamp8(g);
      dst[2] = Clamp8(r);
      dst[3] = 255;
      dst += 4;
    }
  }
}

}  // namespace fp
