#pragma once

#include <windows.h>

#include <d3d11.h>
#include <mfidl.h>

#include <cstdint>
#include <vector>

namespace fp {

// Hardware decode support: one D3D11 device the H.264 decoder MFT renders into,
// and a video processor that turns its NV12 surface into the BGRA the window
// blits. The picture is read back once per frame at the size it is displayed,
// which keeps the whole rendering path (GDI, idle screen, input) unchanged.
class GpuOutput {
 public:
  ~GpuOutput();

  bool Init();
  void Shutdown();
  bool ready() const { return device_ != nullptr && manager_ != nullptr; }
  IMFDXGIDeviceManager* manager() const { return manager_; }

  // texture is the decoder's surface; crop_width/height cut the codec's padding
  // (the same green strip the software path crops). out_width/height is the size
  // it will be shown at, so the video processor scales as well and the window
  // can blit one to one.
  bool Convert(ID3D11Texture2D* texture, UINT subresource, int texture_width,
               int texture_height, int crop_width, int crop_height,
               int out_width, int out_height, std::vector<uint8_t>& out);

 private:
  bool EnsureProcessor(int texture_width, int texture_height, int crop_width,
                       int crop_height, int out_width, int out_height);

  ID3D11Device* device_ = nullptr;
  ID3D11DeviceContext* context_ = nullptr;
  IMFDXGIDeviceManager* manager_ = nullptr;
  UINT token_ = 0;
  ID3D11VideoDevice* video_device_ = nullptr;
  ID3D11VideoContext* video_context_ = nullptr;
  ID3D11VideoProcessorEnumerator* enumerator_ = nullptr;
  ID3D11VideoProcessor* processor_ = nullptr;
  ID3D11Texture2D* output_texture_ = nullptr;
  ID3D11Texture2D* staging_ = nullptr;
  int texture_width_ = 0;
  int texture_height_ = 0;
  int crop_width_ = 0;
  int crop_height_ = 0;
  int out_width_ = 0;
  int out_height_ = 0;
};

}  // namespace fp
