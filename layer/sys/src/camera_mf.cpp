// The host capture devices on Windows: Media Foundation's video capture sources, read through a source reader on a
// thread of their own.
#ifdef _WIN32

#include "any360/sys/camera.h"

#define NOMINMAX
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <atomic>
#include <cmath>
#include <limits>

namespace any360::sys {

namespace {

template <class T>
void Release(T*& p) {
  if (p) p->Release();
  p = nullptr;
}

std::string Narrow(const wchar_t* text) {
  if (!text) return {};
  const int n = WideCharToMultiByte(CP_UTF8, 0, text, -1, nullptr, 0, nullptr, nullptr);
  std::string out(n > 0 ? n - 1 : 0, '\0');
  if (n > 1) WideCharToMultiByte(CP_UTF8, 0, text, -1, out.data(), n, nullptr, nullptr);
  return out;
}

// Media Foundation started on the calling thread (COM in the multithreaded apartment) for the object's lifetime.
struct MfScope {
  bool com = false, mf = false;
  MfScope() {
    com = SUCCEEDED(CoInitializeEx(nullptr, COINIT_MULTITHREADED));
    mf = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
  }
  ~MfScope() {
    if (mf) MFShutdown();
    if (com) CoUninitialize();
  }
};

// The capture sources' activation objects (caller releases each and frees the array).
std::vector<IMFActivate*> Sources() {
  std::vector<IMFActivate*> out;
  IMFAttributes* attributes = nullptr;
  if (FAILED(MFCreateAttributes(&attributes, 1))) return out;
  IMFActivate** devices = nullptr;
  UINT32 count = 0;
  if (SUCCEEDED(attributes->SetGUID(MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE, MF_DEVSOURCE_ATTRIBUTE_SOURCE_TYPE_VIDCAP_GUID)) &&
      SUCCEEDED(MFEnumDeviceSources(attributes, &devices, &count))) {
    out.assign(devices, devices + count);
    CoTaskMemFree(devices);
  }
  Release(attributes);
  return out;
}

std::string Name(IMFActivate* device) {
  wchar_t* name = nullptr;
  UINT32 length = 0;
  if (FAILED(device->GetAllocatedString(MF_DEVSOURCE_ATTRIBUTE_FRIENDLY_NAME, &name, &length))) return {};
  std::string out = Narrow(name);
  CoTaskMemFree(name);
  return out;
}

PixelFormat FormatOf(const GUID& subtype) {
  if (subtype == MFVideoFormat_NV12) return PixelFormat::kNv12;
  if (subtype == MFVideoFormat_YUY2) return PixelFormat::kYuy2;
  if (subtype == MFVideoFormat_UYVY) return PixelFormat::kUyvy;
  if (subtype == MFVideoFormat_RGB32 || subtype == MFVideoFormat_ARGB32) return PixelFormat::kBgra;
  return PixelFormat::kNone;
}

class MfCamera : public CameraDevice {
 public:
  explicit MfCamera(std::string name) : name_(std::move(name)) {}
  ~MfCamera() override { Stop(); }

  bool Start(uint32_t width, uint32_t height, uint32_t fps, CameraSink* sink) override {
    Stop();
    sink_ = sink;
    stop_ = false;
    result_ = 0;
    thread_ = std::thread([this, width, height, fps] { Run(width, height, fps); });
    std::unique_lock lock(mutex_);
    ready_.wait(lock, [this] { return result_ != 0; });
    if (result_ > 0) return true;
    lock.unlock();
    thread_.join();
    return false;
  }

  void Stop() override {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
  }

 private:
  void Opened(bool ok) {
    std::lock_guard lock(mutex_);
    result_ = ok ? 1 : -1;
    ready_.notify_all();
  }

  // The native type closest to width x height (then to fps), made current; the output is that type when it is
  // NV12, YUY2 or UYVY, else RGB32 through the reader's converter.
  bool Configure(IMFSourceReader* reader, uint32_t width, uint32_t height, uint32_t fps, PixelFormat& format) {
    constexpr DWORD kStream = DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM);
    IMFMediaType* best = nullptr;
    double best_score = std::numeric_limits<double>::max();
    for (DWORD i = 0;; ++i) {
      IMFMediaType* type = nullptr;
      if (FAILED(reader->GetNativeMediaType(kStream, i, &type))) break;
      UINT32 w = 0, h = 0, num = 0, den = 1;
      MFGetAttributeSize(type, MF_MT_FRAME_SIZE, &w, &h);
      MFGetAttributeRatio(type, MF_MT_FRAME_RATE, &num, &den);
      const double rate = den ? double(num) / den : 0.0;
      const double score = std::fabs(double(w) * h - double(width) * height) + 1000.0 * std::fabs(rate - fps);
      if (w && h && score < best_score) {
        Release(best);
        best = type;
        best_score = score;
      } else {
        Release(type);
      }
    }
    if (!best) return false;
    bool ok = SUCCEEDED(reader->SetCurrentMediaType(kStream, nullptr, best));
    GUID native{};
    best->GetGUID(MF_MT_SUBTYPE, &native);
    Release(best);
    if (!ok) return false;
    format = FormatOf(native);
    if (format == PixelFormat::kNone || format == PixelFormat::kBgra) {
      IMFMediaType* output = nullptr;
      ok = SUCCEEDED(MFCreateMediaType(&output)) && SUCCEEDED(output->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video)) &&
           SUCCEEDED(output->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_RGB32)) &&
           SUCCEEDED(reader->SetCurrentMediaType(kStream, nullptr, output));
      Release(output);
      format = PixelFormat::kBgra;
    }
    return ok;
  }

  void Run(uint32_t width, uint32_t height, uint32_t fps) {
    MfScope scope;
    IMFMediaSource* source = nullptr;
    IMFSourceReader* reader = nullptr;
    IMFAttributes* attributes = nullptr;
    PixelFormat format = PixelFormat::kNone;
    for (IMFActivate* device : Sources()) {
      if (!source && Name(device).find(name_) != std::string::npos) device->ActivateObject(IID_PPV_ARGS(&source));
      device->Release();
    }
    const bool ok = source && SUCCEEDED(MFCreateAttributes(&attributes, 1)) &&
                    SUCCEEDED(attributes->SetUINT32(MF_SOURCE_READER_ENABLE_VIDEO_PROCESSING, TRUE)) &&
                    SUCCEEDED(MFCreateSourceReaderFromMediaSource(source, attributes, &reader)) &&
                    Configure(reader, width, height, fps, format);
    UINT32 w = 0, h = 0;
    LONG default_stride = 0;
    if (ok) {
      IMFMediaType* current = nullptr;
      if (SUCCEEDED(reader->GetCurrentMediaType(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), &current))) {
        MFGetAttributeSize(current, MF_MT_FRAME_SIZE, &w, &h);
        default_stride = LONG(MFGetAttributeUINT32(current, MF_MT_DEFAULT_STRIDE, 0));
        Release(current);
      }
    }
    Opened(ok && w && h);
    while (ok && w && h && !stop_) {
      DWORD flags = 0;
      LONGLONG time = 0;
      IMFSample* sample = nullptr;
      if (FAILED(reader->ReadSample(DWORD(MF_SOURCE_READER_FIRST_VIDEO_STREAM), 0, nullptr, &flags, &time, &sample)) ||
          (flags & (MF_SOURCE_READERF_ERROR | MF_SOURCE_READERF_ENDOFSTREAM))) {
        Release(sample);
        break;
      }
      IMFMediaBuffer* buffer = nullptr;
      if (sample && SUCCEEDED(sample->GetBufferByIndex(0, &buffer))) Deliver(buffer, format, w, h, default_stride);
      Release(buffer);
      Release(sample);
    }
    if (source) source->Shutdown();
    Release(reader);
    Release(attributes);
    Release(source);
  }

  void Deliver(IMFMediaBuffer* buffer, PixelFormat format, UINT32 w, UINT32 h, LONG default_stride) {
    HostFrame frame{format, w, h, 0, nullptr, 0};
    IMF2DBuffer* planar = nullptr;
    BYTE* scanline = nullptr;
    LONG pitch = 0;
    if (SUCCEEDED(buffer->QueryInterface(IID_PPV_ARGS(&planar))) && SUCCEEDED(planar->Lock2D(&scanline, &pitch))) {
      frame.data = scanline;
      frame.stride = pitch;
      frame.size = size_t(std::abs(pitch)) * h * (format == PixelFormat::kNv12 ? 3 : 2) / 2;
      sink_->Frame(frame);
      planar->Unlock2D();
      Release(planar);
      return;
    }
    Release(planar);
    BYTE* data = nullptr;
    DWORD length = 0;
    if (FAILED(buffer->Lock(&data, nullptr, &length))) return;
    const LONG stride = default_stride ? default_stride : LONG(format == PixelFormat::kBgra ? 4 * w : format == PixelFormat::kNv12 ? w : 2 * w);
    frame.stride = stride;
    frame.data = stride < 0 ? data + size_t(-stride) * (h - 1) : data;
    frame.size = length;
    if (FrameBytes(format == PixelFormat::kBgra ? PixelFormat::kBgra : format, w, h) <= length) sink_->Frame(frame);
    buffer->Unlock();
  }

  std::string name_;
  CameraSink* sink_ = nullptr;
  std::atomic<bool> stop_{false};
  std::thread thread_;
  std::mutex mutex_;
  std::condition_variable ready_;
  int result_ = 0;
};

}  // namespace

std::vector<std::string> ListCameraDevices() {
  MfScope scope;
  std::vector<std::string> names;
  for (IMFActivate* device : Sources()) {
    names.push_back(Name(device));
    device->Release();
  }
  return names;
}

std::unique_ptr<CameraDevice> OpenCameraDevice(const std::string& name) {
  if (name.empty()) return nullptr;
  for (const std::string& device : ListCameraDevices()) {
    if (device.find(name) != std::string::npos) return std::make_unique<MfCamera>(device);
  }
  return nullptr;
}

}  // namespace any360::sys

#endif
