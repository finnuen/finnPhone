#include "gpu.h"

#include <d3d10.h>
#include <mfapi.h>
#include <mfidl.h>

#include <cstring>

#include "common.h"

namespace fp {

GpuOutput::~GpuOutput() { Shutdown(); }

bool GpuOutput::Init() {
  if (device_) return true;

  D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0,
                                D3D_FEATURE_LEVEL_10_1};
  UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT | D3D11_CREATE_DEVICE_VIDEO_SUPPORT;
  D3D_FEATURE_LEVEL got = D3D_FEATURE_LEVEL_11_0;

  HRESULT hr = D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr,
                                 flags, levels, ARRAYSIZE(levels),
                                 D3D11_SDK_VERSION, &device_, &got, &context_);
  if (FAILED(hr) || !device_) {
    LogLine("gpu: no D3D11 device (0x%08lx)", (unsigned long)hr);
    Shutdown();
    return false;
  }

  // The decoder MFT and this thread both use the immediate context.
  ID3D10Multithread* multithread = nullptr;
  if (SUCCEEDED(device_->QueryInterface(__uuidof(ID3D10Multithread),
                                        (void**)&multithread)) &&
      multithread) {
    multithread->SetMultithreadProtected(TRUE);
    multithread->Release();
  }

  hr = MFCreateDXGIDeviceManager(&token_, &manager_);
  if (FAILED(hr) || !manager_) {
    LogLine("gpu: MFCreateDXGIDeviceManager failed (0x%08lx)", (unsigned long)hr);
    Shutdown();
    return false;
  }
  hr = manager_->ResetDevice(device_, token_);
  if (FAILED(hr)) {
    LogLine("gpu: ResetDevice failed (0x%08lx)", (unsigned long)hr);
    Shutdown();
    return false;
  }

  if (FAILED(device_->QueryInterface(IID_PPV_ARGS(&video_device_))) ||
      !video_device_) {
    LogLine("gpu: no ID3D11VideoDevice");
    Shutdown();
    return false;
  }
  if (FAILED(context_->QueryInterface(IID_PPV_ARGS(&video_context_))) ||
      !video_context_) {
    LogLine("gpu: no ID3D11VideoContext");
    Shutdown();
    return false;
  }

  LogLine("gpu: ready, feature level 0x%x", (unsigned)got);
  return true;
}

void GpuOutput::Shutdown() {
  if (staging_) {
    staging_->Release();
    staging_ = nullptr;
  }
  if (output_texture_) {
    output_texture_->Release();
    output_texture_ = nullptr;
  }
  if (processor_) {
    processor_->Release();
    processor_ = nullptr;
  }
  if (enumerator_) {
    enumerator_->Release();
    enumerator_ = nullptr;
  }
  if (video_context_) {
    video_context_->Release();
    video_context_ = nullptr;
  }
  if (video_device_) {
    video_device_->Release();
    video_device_ = nullptr;
  }
  if (manager_) {
    manager_->Release();
    manager_ = nullptr;
  }
  if (context_) {
    context_->Release();
    context_ = nullptr;
  }
  if (device_) {
    device_->Release();
    device_ = nullptr;
  }
  texture_width_ = texture_height_ = crop_width_ = crop_height_ = 0;
}

bool GpuOutput::EnsureProcessor(int texture_width, int texture_height, int crop_width, int crop_height, int out_width, int out_height) {
  if (processor_ && texture_width == texture_width_ && texture_height == texture_height_ && crop_width == crop_width_ && crop_height == crop_height_ && out_width == out_width_ && out_height == out_height_) {
    return true;
  }
  if (processor_) {
    processor_->Release();
    processor_ = nullptr;
  }
  if (enumerator_) {
    enumerator_->Release();
    enumerator_ = nullptr;
  }
  if (output_texture_) {
    output_texture_->Release();
    output_texture_ = nullptr;
  }
  if (staging_) {
    staging_->Release();
    staging_ = nullptr;
  }

  D3D11_VIDEO_PROCESSOR_CONTENT_DESC desc = {};
  desc.InputFrameFormat = D3D11_VIDEO_FRAME_FORMAT_PROGRESSIVE;
  desc.InputFrameRate.Numerator = 30;
  desc.InputFrameRate.Denominator = 1;
  desc.InputWidth = (UINT)texture_width;
  desc.InputHeight = (UINT)texture_height;
  desc.OutputWidth = (UINT)out_width;
desc.OutputHeight = (UINT)out_height;
  desc.Usage = D3D11_VIDEO_USAGE_PLAYBACK_NORMAL;

  HRESULT hr = video_device_->CreateVideoProcessorEnumerator(&desc, &enumerator_);
  if (FAILED(hr) || !enumerator_) {
    LogLine("gpu: enumerator failed (0x%08lx)", (unsigned long)hr);
    return false;
  }
  hr = video_device_->CreateVideoProcessor(enumerator_, 0, &processor_);
  if (FAILED(hr) || !processor_) {
    LogLine("gpu: processor failed (0x%08lx)", (unsigned long)hr);
    return false;
  }

  D3D11_TEXTURE2D_DESC td = {};
  td.Width = (UINT)out_width;
td.Height = (UINT)out_height;
  td.MipLevels = 1;
  td.ArraySize = 1;
  td.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
  td.SampleDesc.Count = 1;
  td.Usage = D3D11_USAGE_DEFAULT;
  td.BindFlags = D3D11_BIND_RENDER_TARGET;
  hr = device_->CreateTexture2D(&td, nullptr, &output_texture_);
  if (FAILED(hr) || !output_texture_) {
    LogLine("gpu: output texture failed (0x%08lx)", (unsigned long)hr);
    return false;
  }

  td.Usage = D3D11_USAGE_STAGING;
  td.BindFlags = 0;
  td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
  hr = device_->CreateTexture2D(&td, nullptr, &staging_);
  if (FAILED(hr) || !staging_) {
    LogLine("gpu: staging texture failed (0x%08lx)", (unsigned long)hr);
    return false;
  }

  texture_width_ = texture_width;
texture_height_ = texture_height;
crop_width_ = crop_width;
crop_height_ = crop_height;
out_width_ = out_width;
out_height_ = out_height;
  return true;
}

bool GpuOutput::Convert(ID3D11Texture2D* texture, UINT subresource, int texture_width, int texture_height, int crop_width, int crop_height, int out_width, int out_height, std::vector<uint8_t>& out) {
  if (!device_ || !texture) return false;
  if (!EnsureProcessor(texture_width, texture_height, crop_width, crop_height, out_width, out_height)) {
    return false;
  }

  D3D11_VIDEO_PROCESSOR_INPUT_VIEW_DESC ivd = {};
  ivd.FourCC = 0;
  ivd.ViewDimension = D3D11_VPIV_DIMENSION_TEXTURE2D;
  ivd.Texture2D.MipSlice = 0;
  // The decoder hands back an array slice; that is the subresource.
  ivd.Texture2D.ArraySlice = subresource;

  ID3D11VideoProcessorInputView* input = nullptr;
  HRESULT hr = video_device_->CreateVideoProcessorInputView(texture, enumerator_, &ivd,
                                                      &input);
  if (FAILED(hr) || !input) {
    LogLine("gpu: input view failed (0x%08lx)", (unsigned long)hr);
    return false;
  }

  D3D11_VIDEO_PROCESSOR_OUTPUT_VIEW_DESC ovd = {};
  ovd.ViewDimension = D3D11_VPOV_DIMENSION_TEXTURE2D;
  ovd.Texture2D.MipSlice = 0;

  ID3D11VideoProcessorOutputView* output = nullptr;
  hr = video_device_->CreateVideoProcessorOutputView(output_texture_, enumerator_, &ovd,
                                               &output);
  if (FAILED(hr) || !output) {
    input->Release();
    LogLine("gpu: output view failed (0x%08lx)", (unsigned long)hr);
    return false;
  }

  // Crop the codec's padding with the source rectangle rather than scaling it in.
  RECT source = {0, 0, crop_width, crop_height};
  video_context_->VideoProcessorSetStreamSourceRect(processor_, 0, TRUE, &source);

  D3D11_VIDEO_PROCESSOR_STREAM stream = {};
  stream.Enable = TRUE;
  stream.pInputSurface = input;

  hr = video_context_->VideoProcessorBlt(processor_, output, 0, 1, &stream);
  output->Release();
  input->Release();
  if (FAILED(hr)) {
    LogLine("gpu: VideoProcessorBlt failed (0x%08lx)", (unsigned long)hr);
    return false;
  }

  context_->CopyResource(staging_, output_texture_);

  D3D11_MAPPED_SUBRESOURCE mapped = {};
  hr = context_->Map(staging_, 0, D3D11_MAP_READ, 0, &mapped);
  if (FAILED(hr)) {
    LogLine("gpu: Map failed (0x%08lx)", (unsigned long)hr);
    return false;
  }

  out.resize((size_t)out_width * (size_t)out_height * 4);
  const uint8_t* src = (const uint8_t*)mapped.pData;
  for (int y = 0; y < out_height; ++y) {
    memcpy(out.data() + (size_t)y * out_width * 4, src + (size_t)y * mapped.RowPitch, (size_t)out_width * 4);
  }
  context_->Unmap(staging_, 0);
  return true;
}

}  // namespace fp
