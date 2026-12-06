#pragma once

#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>

#include <cstdint>
#include <vector>

namespace fp {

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
  LONGLONG time_ = 0;
  bool logged_first_ = false;
};

}  // namespace fp
