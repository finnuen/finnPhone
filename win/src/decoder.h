#pragma once

#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>

#include <cstdint>
#include <vector>

namespace fp {

class GpuOutput;

// Decodes H.264 Annex-B access units with the system decoder MFT and hands back
// BGRA frames. One instance per video connection; the phone's encoder sends
// SPS/PPS with every keyframe, so a fresh decoder never needs to look back.
class H264Decoder {
 public:
  H264Decoder() = default;
  ~H264Decoder();

  H264Decoder(const H264Decoder&) = delete;
  H264Decoder& operator=(const H264Decoder&) = delete;

  bool Init();
  void Reset();
  void SetCrop(int width, int height);

  // The size the window will show the picture at. The GPU path scales to it, so
  // the window's blit is one to one.
  void SetPresentSize(int width, int height) {
    present_w_ = width;
    present_h_ = height;
  }

  // When set (and ready), the MFT decodes on the GPU and the frames come back
  // through the video processor instead of the scalar NV12 conversion.
  void SetGpu(GpuOutput* gpu) { gpu_ = gpu; }

  // True when the GPU path was attached but a sample turned out not to be a
  // D3D surface: the caller should rebuild the decoder without the GPU.
  bool GpuFailed() const { return gpu_failed_; }

  // Returns true when a picture came out. The newest picture wins: older
  // frames produced by the same call are dropped, which is what a mirror wants.
  bool Feed(const uint8_t* annexb, size_t n, std::vector<uint8_t>& out, int& w,
            int& h);

  bool ready() const { return mft_ != nullptr; }

 private:
  bool SetOutputType();
  bool Drain(std::vector<uint8_t>& out, int& w, int& h, bool& produced);
  bool ConvertSample(IMFSample* sample, std::vector<uint8_t>& out, int& w,
                     int& h);

  IMFTransform* mft_ = nullptr;
  bool output_set_ = false;
  int width_ = 0;
  int height_ = 0;
  int crop_width_ = 0;
  int crop_height_ = 0;
  int present_w_ = 0;
  int present_h_ = 0;
  GpuOutput* gpu_ = nullptr;
  bool using_gpu_ = false;
  bool gpu_failed_ = false;
  LONGLONG time_ = 0;
  bool logged_first_ = false;
};

}  // namespace fp
