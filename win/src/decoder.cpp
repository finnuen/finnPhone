#include "decoder.h"

#include <codecapi.h>
#include <mferror.h>

#include <cstdlib>
#include <cstring>

#include "common.h"
#include "gpu.h"
#include "surface.h"

namespace fp {
namespace {

// CLSID_CMSH264DecoderMFT. Declared by hand so the build does not depend on
// which SDK header happens to carry it.
const GUID kH264DecoderClsid = {
    0x62ce7e72, 0x4c71, 0x4d20, {0xb1, 0x5d, 0x45, 0x28, 0x31, 0xa8, 0x7d, 0x9d}};

}  // namespace

H264Decoder::~H264Decoder() { Reset(); }

void H264Decoder::Reset() {
  if (mft_) {
    mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_END_OF_STREAM, 0);
    mft_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
    mft_->Release();
    mft_ = nullptr;
  }
  output_set_ = false;
  width_ = 0;
  height_ = 0;
  time_ = 0;
  logged_first_ = false;
  using_gpu_ = false;
  gpu_failed_ = false;
}

bool H264Decoder::Init() {
  if (mft_) return true;

  HRESULT hr = CoCreateInstance(kH264DecoderClsid, nullptr, CLSCTX_INPROC_SERVER,
                                IID_PPV_ARGS(&mft_));
  if (FAILED(hr) || !mft_) {
    mft_ = nullptr;
    LogLine("decoder: CoCreateInstance failed 0x%08lx", (unsigned long)hr);
    return false;
  }

  IMFAttributes* attr = nullptr;
  if (SUCCEEDED(mft_->GetAttributes(&attr)) && attr) {
    // The decoder reports itself asynchronous. Unlocking it lets this thread
    // drive it with plain ProcessInput/ProcessOutput instead of an event loop.
    attr->SetUINT32(MF_TRANSFORM_ASYNC_UNLOCK, TRUE);
    attr->SetUINT32(MF_LOW_LATENCY, TRUE);
    attr->Release();
  }

  if (gpu_ && gpu_->ready()) {
    // Must be set before the output type, or the decoder allocates system
    // memory samples and never touches the GPU.
    HRESULT gpu_hr = mft_->ProcessMessage(MFT_MESSAGE_SET_D3D_MANAGER,
                                         (ULONG_PTR)gpu_->manager());
    if (SUCCEEDED(gpu_hr)) {
      using_gpu_ = true;
      LogLine("decoder: GPU decode attached");
    } else {
      LogLine("decoder: GPU decode refused (0x%08lx), software", (unsigned long)gpu_hr);
    }
  }

  IMFMediaType* in = nullptr;
  MFCreateMediaType(&in);
  in->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
  in->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_H264);  hr = mft_->SetInputType(0, in, 0);
  in->Release();
  if (FAILED(hr)) {
    LogLine("decoder: SetInputType(H264) failed 0x%08lx", (unsigned long)hr);
    Reset();
    return false;
  }

  mft_->ProcessMessage(MFT_MESSAGE_COMMAND_FLUSH, 0);
  mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
  mft_->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
  LogLine("decoder: ready");
  return true;
}

bool H264Decoder::SetOutputType() {
  if (!mft_) return false;

  for (DWORD i = 0;; ++i) {
    IMFMediaType* type = nullptr;
    HRESULT hr = mft_->GetOutputAvailableType(0, i, &type);
    if (FAILED(hr) || !type) break;

    GUID sub = {};
    type->GetGUID(MF_MT_SUBTYPE, &sub);
    if (sub == MFVideoFormat_NV12) {
      hr = mft_->SetOutputType(0, type, 0);
      UINT32 w = 0, h = 0;
      MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &w, &h);
      width_ = (int)w;
      height_ = (int)h;
      type->Release();
      if (SUCCEEDED(hr)) {
        output_set_ = true;
        if (!logged_first_) {
          LogLine("decoder: output %dx%d NV12", width_, height_);
          logged_first_ = true;
        }
        return true;
      }
      LogLine("decoder: SetOutputType failed 0x%08lx", (unsigned long)hr);
      return false;
    }
    type->Release();
  }

  return false;
}

bool H264Decoder::ConvertSample(IMFSample* sample, std::vector<uint8_t>& out,
                                int& w, int& h) {
  if (using_gpu_ && gpu_) {
    IMFMediaBuffer* dxgi_buffer = nullptr;
    if (SUCCEEDED(sample->GetBufferByIndex(0, &dxgi_buffer)) && dxgi_buffer) {
      IMFDXGIBuffer* dxgi = nullptr;
      if (SUCCEEDED(dxgi_buffer->QueryInterface(IID_PPV_ARGS(&dxgi))) && dxgi) {
        ID3D11Texture2D* texture = nullptr;
        UINT subresource = 0;
        HRESULT hr = dxgi->GetResource(IID_PPV_ARGS(&texture));
        dxgi->GetSubresourceIndex(&subresource);
        bool ok = false;
        if (SUCCEEDED(hr) && texture) {
          int cw = crop_width_ > 0 && crop_width_ < width_ ? crop_width_ : width_;
          int ch = crop_height_ > 0 && crop_height_ < height_ ? crop_height_ : height_;
          int out_w = present_w_ > 0 ? present_w_ : cw;
          int out_h = present_h_ > 0 ? present_h_ : ch;
          ok = gpu_->Convert(texture, subresource, width_, height_, cw, ch, out_w,
                             out_h, out);
          texture->Release();
          if (ok) {
            w = out_w;
            h = out_h;
          }
        }
        dxgi->Release();
        dxgi_buffer->Release();
        if (ok) return true;
        LogLine("decoder: GPU frame failed, falling back to software");
        gpu_failed_ = true;
        return false;
      }
      dxgi_buffer->Release();
    }
    LogLine("decoder: expected a D3D sample, got system memory");
    gpu_failed_ = true;
    return false;
  }

  IMFMediaBuffer* buffer = nullptr;
  if (FAILED(sample->ConvertToContiguousBuffer(&buffer)) || !buffer) {
    return false;
  }

  BYTE* data = nullptr;
  DWORD length = 0;
  if (FAILED(buffer->Lock(&data, nullptr, &length)) || !data) {
    buffer->Release();
    return false;
  }

  int width = width_;
  int height = height_;
  if (width <= 0 || height <= 0) {
    buffer->Unlock();
    buffer->Release();
    return false;
  }

  LONG stride = width;
  if (SUCCEEDED(MFGetStrideForBitmapInfoHeader(MFVideoFormat_NV12.Data1,
                                               (DWORD)width, &stride))) {
    stride = abs(stride);
  } else {
    stride = width;
  }

  size_t y_size = (size_t)stride * (size_t)height;
  if ((size_t)length < y_size + y_size / 2) {
    static bool logged_once = false;
    if (!logged_once) {
      LogLine("decoder: buffer %lu bytes, need %llu for %dx%d stride %ld",
              (unsigned long)length, (unsigned long long)(y_size + y_size / 2),
              width, height, (long)stride);
      logged_once = true;
    }
    buffer->Unlock();
    buffer->Release();
    return false;
  }

  int out_w = width;
  int out_h = height;
  if (crop_width_ > 0 && crop_width_ < out_w) out_w = crop_width_;
  if (crop_height_ > 0 && crop_height_ < out_h) out_h = crop_height_;

  Nv12ToBgra(data, (int)stride, data + y_size, (int)stride, out_w, out_h, out);
  buffer->Unlock();
  buffer->Release();

  w = out_w;
  h = out_h;
  return true;
}

void H264Decoder::SetCrop(int width, int height) {
  crop_width_ = width;
  crop_height_ = height;
}

bool H264Decoder::Drain(std::vector<uint8_t>& out, int& w, int& h,
                        bool& produced) {
  produced = false;
  if (!mft_) return false;

  MFT_OUTPUT_STREAM_INFO info{};
  if (FAILED(mft_->GetOutputStreamInfo(0, &info))) return false;
  const bool provides =
      (info.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) != 0;

  for (int guard = 0; guard < 8; ++guard) {
    if (!output_set_) {
      // Before the first SPS the decoder has no output type to offer.
      if (!SetOutputType()) return true;
    }

    IMFSample* mine = nullptr;
    if (!provides) {
      DWORD need = info.cbSize;
      if (need == 0) {
        int cw = width_ > 0 ? width_ : 1920;
        int chh = height_ > 0 ? height_ : 1088;
        need = (DWORD)((size_t)cw * (size_t)chh * 3 / 2 + 4096);
      }
      IMFMediaBuffer* target = nullptr;
      if (FAILED(MFCreateMemoryBuffer(need, &target))) return false;
      if (FAILED(MFCreateSample(&mine))) {
        target->Release();
        return false;
      }
      mine->AddBuffer(target);
      target->Release();
    }

    MFT_OUTPUT_DATA_BUFFER ob{};
    ob.dwStreamID = 0;
    ob.pSample = mine;
    DWORD status = 0;

    HRESULT hr = mft_->ProcessOutput(0, 1, &ob, &status);

    if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
      if (mine) mine->Release();
      if (ob.pEvents) ob.pEvents->Release();
      return true;
    }
    if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
      if (mine) mine->Release();
      if (ob.pEvents) ob.pEvents->Release();
      output_set_ = false;
      if (!SetOutputType()) return true;
      continue;
    }
    if (FAILED(hr)) {
      if (mine) mine->Release();
      if (ob.pEvents) ob.pEvents->Release();
      LogLine("decoder: ProcessOutput failed 0x%08lx", (unsigned long)hr);
      return false;
    }

    // When the caller supplies the sample, ob.pSample is that same sample and
    // the decoder filled its buffer. Release it only after reading it.
    IMFSample* picture = provides ? ob.pSample : mine;
    if (picture && ConvertSample(picture, out, w, h)) produced = true;

    if (provides && ob.pSample) ob.pSample->Release();
    if (mine) mine->Release();
    if (ob.pEvents) ob.pEvents->Release();
    if (produced) return true;
  }
  return true;
}

bool H264Decoder::Feed(const uint8_t* annexb, size_t n, std::vector<uint8_t>& out,
                       int& w, int& h) {
  if (!mft_ && !Init()) return false;
  if (!annexb || n == 0) return false;

  IMFMediaBuffer* buffer = nullptr;
  if (FAILED(MFCreateMemoryBuffer((DWORD)n, &buffer))) return false;
  BYTE* dst = nullptr;
  if (FAILED(buffer->Lock(&dst, nullptr, nullptr))) {
    buffer->Release();
    return false;
  }
  memcpy(dst, annexb, n);
  buffer->Unlock();
  buffer->SetCurrentLength((DWORD)n);

  IMFSample* sample = nullptr;
  if (FAILED(MFCreateSample(&sample))) {
    buffer->Release();
    return false;
  }
  sample->AddBuffer(buffer);
  buffer->Release();
  sample->SetSampleTime(time_);
  sample->SetSampleDuration(1);
  time_ += 1;

  HRESULT hr = mft_->ProcessInput(0, sample, 0);
  if (hr == MF_E_NOTACCEPTING) {
    std::vector<uint8_t> discard;
    int dw = 0, dh = 0;
    bool produced = false;
    Drain(discard, dw, dh, produced);
    hr = mft_->ProcessInput(0, sample, 0);
  }
  sample->Release();

  if (FAILED(hr)) {
    LogLine("decoder: ProcessInput failed 0x%08lx", (unsigned long)hr);
    return false;
  }

  bool produced = false;
  if (!Drain(out, w, h, produced)) {
    Reset();
    return false;
  }
  return produced;
}

}  // namespace fp
