#include "any360/sys/camera.h"

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>

#include "any360/sys/objects.h"

namespace any360::sys {

namespace {

constexpr uint32_t kErrorSuccess = 0, kErrorNotSupported = 50, kErrorInvalidParameter = 87,
                   kErrorInsufficientBuffer = 122, kErrorNotReady = 21, kErrorTimeout = 1460,
                   kErrorOperationAborted = 995, kErrorIoPending = 997, kErrorInvalidHandle = 6;

constexpr uint8_t kSubtypeTail[12] = {0x00, 0x00, 0x00, 0x10, 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71};

constexpr uint32_t FourCc(char a, char b, char c, char d) {
  return uint32_t(uint8_t(a)) | uint32_t(uint8_t(b)) << 8 | uint32_t(uint8_t(c)) << 16 | uint32_t(uint8_t(d)) << 24;
}

struct Yuv {
  uint8_t y, u, v;
};

uint8_t Clamp(int value) { return uint8_t(std::clamp(value, 0, 255)); }

Yuv FromBgra(const uint8_t* p) {
  const int b = p[0], g = p[1], r = p[2];
  return {Clamp(((66 * r + 129 * g + 25 * b + 128) >> 8) + 16), Clamp(((-38 * r - 74 * g + 112 * b + 128) >> 8) + 128),
          Clamp(((112 * r - 94 * g - 18 * b + 128) >> 8) + 128)};
}

// The sample at (x, y) of the source: luma of that pixel, chroma of the pair or block it belongs to.
template <PixelFormat kFormat>
Yuv Sample(const HostFrame& s, uint32_t x, uint32_t y) {
  const uint8_t* row = s.data + ptrdiff_t(y) * s.stride;
  if constexpr (kFormat == PixelFormat::kBgra) {
    return FromBgra(row + 4 * x);
  } else if constexpr (kFormat == PixelFormat::kYuy2) {
    const uint8_t* pair = row + 4 * (x / 2);
    return {row[2 * x], pair[1], pair[3]};
  } else if constexpr (kFormat == PixelFormat::kUyvy) {
    const uint8_t* pair = row + 4 * (x / 2);
    return {row[2 * x + 1], pair[0], pair[2]};
  } else {
    const uint8_t* uv = s.data + ptrdiff_t(s.stride) * s.height + ptrdiff_t(y / 2) * s.stride + (x & ~1u);
    return {row[x], uv[0], uv[1]};
  }
}

uint8_t Luma(const uint8_t* p) { return Clamp(((66 * p[2] + 129 * p[1] + 25 * p[0] + 128) >> 8) + 16); }

template <PixelFormat kFormat>
uint8_t SampleLuma(const HostFrame& s, uint32_t x, uint32_t y) {
  const uint8_t* row = s.data + ptrdiff_t(y) * s.stride;
  if constexpr (kFormat == PixelFormat::kBgra) return Luma(row + 4 * x);
  else if constexpr (kFormat == PixelFormat::kYuy2) return row[2 * x];
  else if constexpr (kFormat == PixelFormat::kUyvy) return row[2 * x + 1];
  else return row[x];
}

template <PixelFormat kSource>
void Convert(const HostFrame& s, PixelFormat format, uint32_t width, uint32_t height, uint8_t* out) {
  const uint64_t step = (uint64_t(s.width) << 32) / width;
  const auto xs = [&](uint32_t x) { return uint32_t((x * step) >> 32); };
  const auto source_y = [&](uint32_t y) { return uint32_t(uint64_t(y) * s.height / height); };
  if (format == PixelFormat::kNv12) {
    uint8_t* uv = out + size_t(width) * height;
    const uint32_t chroma_width = (width + 1) / 2;
    for (uint32_t y = 0; y < height; ++y) {
      const uint32_t sy = source_y(y);
      uint8_t* luma = out + size_t(y) * width;
      for (uint32_t x = 0; x < width; ++x) luma[x] = SampleLuma<kSource>(s, xs(x), sy);
      if (y & 1) continue;
      uint8_t* row = uv + size_t(y / 2) * 2 * chroma_width;
      for (uint32_t x = 0; x < width; x += 2) {
        const Yuv c = Sample<kSource>(s, xs(x), sy);
        row[x] = c.u;
        row[x + 1] = c.v;
      }
    }
    return;
  }
  const bool uyvy = format == PixelFormat::kUyvy;
  const uint32_t pairs = (width + 1) / 2;
  for (uint32_t y = 0; y < height; ++y) {
    const uint32_t sy = source_y(y);
    uint8_t* row = out + size_t(y) * 4 * pairs;
    for (uint32_t p = 0; p < pairs; ++p) {
      const uint32_t x0 = 2 * p, x1 = std::min(x0 + 1, width - 1);
      const Yuv a = Sample<kSource>(s, xs(x0), sy);
      const uint8_t b = SampleLuma<kSource>(s, xs(x1), sy);
      uint8_t* q = row + 4 * p;
      if (uyvy) {
        q[0] = a.u, q[1] = a.y, q[2] = a.v, q[3] = b;
      } else {
        q[0] = a.y, q[1] = a.u, q[2] = b, q[3] = a.v;
      }
    }
  }
}

}  // namespace

uint32_t FrameBytes(PixelFormat format, uint32_t width, uint32_t height) {
  switch (format) {
    case PixelFormat::kNv12:
      return width * height + 2 * ((width + 1) / 2) * ((height + 1) / 2);
    case PixelFormat::kYuy2:
    case PixelFormat::kUyvy:
      return 2 * ((width + 1) & ~1u) * height;
    case PixelFormat::kBgra:
      return 4 * width * height;
    case PixelFormat::kNone:
      break;
  }
  return 0;
}

void ConvertFrame(const HostFrame& s, PixelFormat format, uint32_t width, uint32_t height, uint8_t* out) {
  if (!width || !height) return;
  switch (s.format) {
    case PixelFormat::kBgra:
      return Convert<PixelFormat::kBgra>(s, format, width, height, out);
    case PixelFormat::kYuy2:
      return Convert<PixelFormat::kYuy2>(s, format, width, height, out);
    case PixelFormat::kUyvy:
      return Convert<PixelFormat::kUyvy>(s, format, width, height, out);
    case PixelFormat::kNv12:
      return Convert<PixelFormat::kNv12>(s, format, width, height, out);
    case PixelFormat::kNone:
      break;
  }
}

PixelFormat GuestSubtype(Guest g, uint32_t subtype) {
  if (!subtype || std::memcmp(g.host(subtype + 4), kSubtypeTail, sizeof(kSubtypeTail)) != 0) return PixelFormat::kNone;
  switch (g.Load32(subtype)) {
    case FourCc('N', 'V', '1', '2'):
      return PixelFormat::kNv12;
    case FourCc('Y', 'U', 'Y', '2'):
      return PixelFormat::kYuy2;
    case FourCc('U', 'Y', 'V', 'Y'):
      return PixelFormat::kUyvy;
  }
  return PixelFormat::kNone;
}

#if !defined(_WIN32) && !defined(__linux__)
std::vector<std::string> ListCameraDevices() { return {}; }
std::unique_ptr<CameraDevice> OpenCameraDevice(const std::string&) { return nullptr; }
#endif

static const char* FormatName(PixelFormat format) {
  switch (format) {
    case PixelFormat::kNv12: return "NV12";
    case PixelFormat::kYuy2: return "YUY2";
    case PixelFormat::kUyvy: return "UYVY";
    case PixelFormat::kBgra: return "BGRA";
    case PixelFormat::kNone: break;
  }
  return "none";
}

void UsbCamera::SetLog(std::function<void(const std::string&)> log) { log_ = std::move(log); }

uint32_t UsbCamera::Unsupported(const char* call) {
  if (device_) {
    std::lock_guard lock(mutex_);
    if (std::find(noted_.begin(), noted_.end(), call) == noted_.end()) {
      noted_.emplace_back(call);
      Note(std::string("camera: ") + call + " is not implemented: STATUS_DEVICE_NOT_CONNECTED");
    }
  }
  return kStatusDeviceNotConnected;
}

void UsbCamera::SetDevice(CameraDevice* device) {
  Reset();
  device_ = device;
}

uint32_t UsbCamera::Create(Guest g, uint32_t, uint32_t, uint32_t handle_out) {
  if (!device_) return kErrorSuccess;
  if (!handle_out) return kErrorInvalidParameter;
  created_ = true;
  StartWorker(g);
  g.Store32(handle_out, kUsbcamHandle);
  return kErrorSuccess;
}

uint32_t UsbCamera::Destroy(Guest, uint32_t handle) {
  if (!device_) return kErrorSuccess;
  if (!Valid(handle)) return kErrorInvalidHandle;
  StopCapture();
  {
    std::unique_lock lock(mutex_);
    for (const Read& r : reads_) completions_.push_back({r.routine, r.context, kErrorOperationAborted, 0});
    reads_.clear();
    wake_.notify_all();
    wake_.wait(lock, [this] { return (completions_.empty() && !dispatching_) || !worker_.joinable(); });
  }
  created_ = false;
  format_ = PixelFormat::kNone;
  controls_.clear();
  return kErrorSuccess;
}

uint32_t UsbCamera::GetState() const { return device_ ? kUsbcamReady : kUsbcamNotConnected; }

uint32_t UsbCamera::Finish(uint32_t routine, uint32_t context, uint32_t result, uint32_t bytes) {
  if (!routine) return result;
  std::lock_guard lock(mutex_);
  completions_.push_back({routine, context, result, bytes});
  wake_.notify_all();
  return kErrorIoPending;
}

uint32_t UsbCamera::SetCaptureMode(Guest g, uint32_t handle, uint32_t, uint32_t subtype, uint32_t width,
                                   uint32_t height, uint32_t interval, uint32_t completion, uint32_t context) {
  if (!device_) return kStatusDeviceNotConnected;
  if (!Valid(handle)) return kErrorInvalidHandle;
  const PixelFormat format = GuestSubtype(g, subtype);
  const std::string asked = std::string("camera: capture mode ") +
                            (subtype ? std::to_string(g.Load32(subtype)) : std::string("0")) + " (" +
                            FormatName(format) + ") " + std::to_string(width) + "x" + std::to_string(height) +
                            ", interval " + std::to_string(interval) + ": ";
  if (format == PixelFormat::kNone) {
    Note(asked + "subtype not supported");
    return kErrorNotSupported;
  }
  if (!width || !height || width > 4096 || height > 4096) {
    Note(asked + "invalid size");
    return kErrorInvalidParameter;
  }
  StopCapture();
  {
    std::lock_guard lock(mutex_);
    format_ = format;
    width_ = width;
    height_ = height;
    frame_.assign(FrameBytes(PixelFormat::kYuy2, width, height), 0);
    sequence_ = 0;
    first_frame_ = true;
  }
  const uint32_t fps = interval ? std::clamp(10000000u / interval, 1u, 120u) : 30u;
  capturing_ = device_->Start(width, height, fps, this);
  Note(asked + (capturing_ ? "capturing" : "the host device did not start"));
  return Finish(completion, context, capturing_ ? kErrorSuccess : kErrorNotReady, 0);
}

uint32_t UsbCamera::SetConfig(Guest g, uint32_t handle, uint32_t unit, uint32_t selector, uint32_t value,
                              uint32_t size, uint32_t completion, uint32_t context) {
  if (!device_) return kStatusDeviceNotConnected;
  if (!Valid(handle)) return kErrorInvalidHandle;
  if (!value || (size != 1 && size != 2 && size != 4)) return kErrorInvalidParameter;
  const uint32_t v = size == 1 ? g.Load8(value) : size == 2 ? g.Load16(value) : g.Load32(value);
  auto it = std::find_if(controls_.begin(), controls_.end(),
                         [&](const Control& c) { return c.unit == unit && c.selector == selector; });
  Note("camera: control unit " + std::to_string(unit) + " selector " + std::to_string(selector) + " = " +
       std::to_string(v));
  if (it == controls_.end()) {
    controls_.push_back({unit, selector, v});
  } else {
    it->value = v;
  }
  return Finish(completion, context, kErrorSuccess, 0);
}

uint32_t UsbCamera::Config(uint32_t unit, uint32_t selector) const {
  for (const Control& c : controls_) {
    if (c.unit == unit && c.selector == selector) return c.value;
  }
  return 0;
}

uint32_t UsbCamera::ReadFrame(Guest g, uint32_t handle, uint32_t buffer, uint32_t pitch, uint32_t completion,
                              uint32_t context) {
  if (!device_) return kStatusDeviceNotConnected;
  const uint32_t result = ReadFrameNow(g, handle, buffer, pitch, completion, context);
  if (result != kErrorSuccess && result != kErrorIoPending) {
    const std::string key = "read " + std::to_string(result);
    std::lock_guard lock(mutex_);
    ++reads_failed_;
    if (std::find(noted_.begin(), noted_.end(), key) == noted_.end()) {
      noted_.push_back(key);
      Note("camera: a frame read answered " + std::to_string(result) + " (pitch " + std::to_string(pitch) +
           " bytes, width " + std::to_string(width_) + ")");
    }
  } else if (result == kErrorSuccess) {
    std::lock_guard lock(mutex_);
    Completed(1);
  }
  return result;
}

void UsbCamera::Completed(uint64_t count) {
  const uint64_t before = reads_done_;
  reads_done_ += count;
  for (uint64_t mark = 1; mark <= reads_done_; mark *= 10) {
    if (mark > before) {
      Note("camera: " + std::to_string(reads_done_) + " frame reads completed, " + std::to_string(reads_failed_) +
           " refused");
      break;
    }
  }
}

uint32_t UsbCamera::CopyFrame(Guest g, uint32_t buffer, uint32_t pitch) const {
  const uint32_t row = 2 * width_, stride = pitch ? pitch : row;
  for (uint32_t y = 0; y < height_; ++y) {
    std::memcpy(g.host(buffer + y * stride), frame_.data() + size_t(y) * row, row);
  }
  return row * height_;
}

uint32_t UsbCamera::ReadFrameNow(Guest g, uint32_t handle, uint32_t buffer, uint32_t pitch, uint32_t completion,
                                 uint32_t context) {
  if (!Valid(handle)) return kErrorInvalidHandle;
  if (format_ == PixelFormat::kNone || !capturing_) return kErrorNotReady;
  if (!buffer) return kErrorInvalidParameter;
  if (pitch && pitch < 2 * width_) return kErrorInsufficientBuffer;
  std::unique_lock lock(mutex_);
  if (completion) {
    reads_.push_back({buffer, completion, context, pitch, sequence_});
    return kErrorIoPending;
  }
  const uint64_t after = sequence_;
  if (!wake_.wait_for(lock, std::chrono::seconds(1), [&] { return sequence_ > after || !capturing_; }) || !capturing_) {
    return kErrorTimeout;
  }
  CopyFrame(g, buffer, pitch);
  return kErrorSuccess;
}

void UsbCamera::Frame(const HostFrame& frame) {
  if (!frame.data || !frame.width || !frame.height || frame.format == PixelFormat::kNone) return;
  std::lock_guard lock(mutex_);
  if (format_ == PixelFormat::kNone) return;
  ConvertFrame(frame, PixelFormat::kYuy2, width_, height_, frame_.data());
  ++sequence_;
  if (first_frame_ || sequence_ == 31) {
    first_frame_ = false;
    uint64_t sum = 0, n = 0;
    for (size_t i = 0; i < frame_.size(); i += 2) sum += frame_[i], ++n;
    Note(std::string(sequence_ == 1 ? "camera: first frame " : "camera: frame 31 ") + FormatName(frame.format) + " " +
         std::to_string(frame.width) + "x" +
         std::to_string(frame.height) + ", stride " + std::to_string(frame.stride) + ", mean luma " +
         std::to_string(n ? sum / n : 0) + " as YUY2 rows");
  }
  wake_.notify_all();
}

void UsbCamera::StartWorker(Guest g) {
  if (worker_.joinable()) return;
  if (!context_.pcr) Threads().CreateContext(g, 0x10000, context_);
  stop_ = false;
  worker_ = std::thread([this] {
    Threads().RunAsGuestThread([](void* self) { static_cast<UsbCamera*>(self)->Run(); }, this);
  });
}

void UsbCamera::Run() {
  const Guest g = Objects().guest();
  std::unique_lock lock(mutex_);
  for (;;) {
    wake_.wait(lock, [this] {
      return stop_ || !completions_.empty() || (!reads_.empty() && reads_.front().after < sequence_);
    });
    if (stop_) return;
    while (!reads_.empty() && reads_.front().after < sequence_) {
      const Read r = reads_.front();
      reads_.pop_front();
      const uint32_t bytes = CopyFrame(g, r.buffer, r.pitch);
      completions_.push_back({r.routine, r.context, kErrorSuccess, bytes});
      Completed(1);
    }
    while (!completions_.empty()) {
      const Completion c = completions_.front();
      completions_.pop_front();
      ++dispatching_;
      lock.unlock();
      Threads().Dispatch(c.routine, context_, {c.context, c.result, c.bytes});
      lock.lock();
      --dispatching_;
    }
    wake_.notify_all();
  }
}

void UsbCamera::StopCapture() {
  if (capturing_ && device_) device_->Stop();
  std::lock_guard lock(mutex_);
  capturing_ = false;
  wake_.notify_all();
}

void UsbCamera::Reset() {
  StopCapture();
  {
    std::unique_lock lock(mutex_);
    if (worker_.joinable()) {
      for (const Read& r : reads_) completions_.push_back({r.routine, r.context, kErrorOperationAborted, 0});
      reads_.clear();
      wake_.notify_all();
      wake_.wait(lock, [this] { return completions_.empty() && !dispatching_; });
    }
    stop_ = true;
    wake_.notify_all();
  }
  if (worker_.joinable()) worker_.join();
  std::lock_guard lock(mutex_);
  completions_.clear();
  reads_.clear();
  created_ = false;
  format_ = PixelFormat::kNone;
  controls_.clear();
  stop_ = false;
}

void UsbCamera::Shutdown() {
  StopCapture();
  std::lock_guard lock(mutex_);
  stop_ = true;
  wake_.notify_all();
}

UsbCamera::~UsbCamera() {
  stop_ = true;
  wake_.notify_all();
  if (worker_.joinable()) worker_.detach();
}

}  // namespace any360::sys
