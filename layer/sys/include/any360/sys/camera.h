// The USB camera (the Xbox Live Vision camera's kernel side, XUsbcam*) fed by a host capture device, and the host
// capture devices themselves (Media Foundation on Windows, V4L2 on Linux).
//
// The calls a title makes, as Burnout Paradise's camera library makes them (docs/perf/archive/2026-12-18-camera):
//   XUsbcamCreate(buffer, size, handle_out)                    the driver's working block; the handle written
//   XUsbcamDestroy(handle)
//   XUsbcamGetState()                                          0 not connected, 1 not ready, 2 ready
//   XUsbcamSetCaptureMode(handle, mode, subtype, width, height, interval, r9, completion, context)
//       subtype: the address of a big-endian media subtype GUID (NV12, YUY2, UYVY); interval in 100 ns units
//   XUsbcamSetConfig(handle, unit, selector, value, size, completion, context)   a UVC control's current value
//   XUsbcamReadFrame(handle, buffer, pitch, completion, context) the next frame, width x height, as YUY2 rows (Y0 U
//       Y1 V, 2 bytes a pixel) whatever the subtype set, row y at buffer + y x pitch; pitch: the caller's bytes a
//       row, at least 2 x width (0 taken as that); the completion's byte count is 2 x width x height
// Results are Win32 codes. With a completion routine the call answers ERROR_IO_PENDING and the routine runs once,
// later, as routine(context, result, bytes) on the camera's own guest context; without one the call answers the
// result itself.
#pragma once

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#include "guest.h"
#include "instance.h"
#include "scheduler.h"

namespace any360::sys {

enum class PixelFormat : uint8_t { kNone, kNv12, kYuy2, kUyvy, kBgra };

// One frame of a host device, valid during the Frame call that hands it over. `data` is the top row and rows are
// `stride` bytes apart (negative for a bottom-up image); NV12's interleaved chroma plane follows the luma plane at
// `stride * height`.
struct HostFrame {
  PixelFormat format = PixelFormat::kNone;
  uint32_t width = 0, height = 0;
  int32_t stride = 0;
  const uint8_t* data = nullptr;
  size_t size = 0;
};

class CameraSink {
 public:
  virtual ~CameraSink() = default;
  virtual void Frame(const HostFrame& frame) = 0;
};

class CameraDevice {
 public:
  virtual ~CameraDevice() = default;
  // Starts delivering frames to `sink` from a thread of the device's own, in the device's mode closest to width x
  // height at `fps`; false when the device cannot be opened.
  virtual bool Start(uint32_t width, uint32_t height, uint32_t fps, CameraSink* sink) = 0;
  // Stops capturing; no Frame call follows its return.
  virtual void Stop() = 0;
};

// The host's capture devices by name (Media Foundation's friendly names, V4L2's card names), and the first whose name
// contains `name` opened (null when none does, or on a host without a capture backend).
std::vector<std::string> ListCameraDevices();
std::unique_ptr<CameraDevice> OpenCameraDevice(const std::string& name);

// Bytes of one frame in `format` at width x height (NV12: a luma plane, then a half-size interleaved chroma plane).
uint32_t FrameBytes(PixelFormat format, uint32_t width, uint32_t height);
// `source` scaled (nearest sample) to width x height and converted to `format` (BT.601 limited range from BGRA).
void ConvertFrame(const HostFrame& source, PixelFormat format, uint32_t width, uint32_t height, uint8_t* out);
// The guest media subtype GUID at `subtype` (big-endian, Data1 the FourCC) as a format; kNone when not NV12, YUY2 or
// UYVY.
PixelFormat GuestSubtype(Guest g, uint32_t subtype);

constexpr uint32_t kUsbcamHandle = 0x55434D31;  // 'UCM1'
constexpr uint32_t kUsbcamNotConnected = 0, kUsbcamReady = 2;
constexpr uint32_t kStatusDeviceNotConnected = 0xC000009D;

class UsbCamera : public CameraSink {
 public:
  // The host device titles see; null (the default) is a console with no camera: Create and Destroy answer 0,
  // GetState 0 and every other call STATUS_DEVICE_NOT_CONNECTED, nothing written. The caller keeps the device alive
  // while it is set.
  void SetDevice(CameraDevice* device);
  bool connected() const { return device_ != nullptr; }

  uint32_t Create(Guest g, uint32_t buffer, uint32_t size, uint32_t handle_out);
  uint32_t Destroy(Guest g, uint32_t handle);
  uint32_t GetState() const;
  uint32_t SetCaptureMode(Guest g, uint32_t handle, uint32_t mode, uint32_t subtype, uint32_t width, uint32_t height,
                          uint32_t interval, uint32_t completion, uint32_t context);
  uint32_t SetConfig(Guest g, uint32_t handle, uint32_t unit, uint32_t selector, uint32_t value, uint32_t size,
                     uint32_t completion, uint32_t context);
  uint32_t ReadFrame(Guest g, uint32_t handle, uint32_t buffer, uint32_t pitch, uint32_t completion, uint32_t context);

  // A call the camera does not implement (GetConfig, Snapshot, SetView, GetView, Reset): STATUS_DEVICE_NOT_CONNECTED,
  // logged the first time a title makes it with a camera chosen.
  uint32_t Unsupported(const char* call);
  // Where the camera reports what titles ask of it: each capture mode and its result, each UVC control set, the first
  // frame of each capture (its host format, size, stride and mean luma once converted), the first failure of each
  // read result, and each unsupported call once.
  void SetLog(std::function<void(const std::string&)> log);

  // The value SetConfig last gave (unit, selector), 0 when none.
  uint32_t Config(uint32_t unit, uint32_t selector) const;

  void Frame(const HostFrame& frame) override;
  // Ends the capture and the completion thread (pending reads complete with ERROR_OPERATION_ABORTED first).
  void Reset();
  // Stops the capture and tells the completion thread to end after the routine it runs, without waiting (the title
  // is ending).
  void Shutdown();
  ~UsbCamera() override;

 private:
  struct Completion {
    uint32_t routine, context, result, bytes;
  };
  struct Read {
    uint32_t buffer, routine, context, pitch;
    uint64_t after;  // completes with the first frame past this sequence number
  };
  struct Control {
    uint32_t unit, selector, value;
  };

  bool Valid(uint32_t handle) const { return created_ && handle == kUsbcamHandle; }
  uint32_t ReadFrameNow(Guest g, uint32_t handle, uint32_t buffer, uint32_t pitch, uint32_t completion, uint32_t context);
  uint32_t Finish(uint32_t routine, uint32_t context, uint32_t result, uint32_t bytes);
  void StartWorker(Guest g);
  void StopCapture();
  void Run();

  void Note(const std::string& line) const {
    if (log_) log_(line);
  }

  std::function<void(const std::string&)> log_;
  std::vector<std::string> noted_;  // unsupported calls and read failures already logged
  bool first_frame_ = false;
  uint64_t reads_done_ = 0, reads_failed_ = 0;
  void Completed(uint64_t count);
  CameraDevice* device_ = nullptr;
  bool created_ = false, capturing_ = false;
  PixelFormat format_ = PixelFormat::kNone;
  uint32_t width_ = 0, height_ = 0;
  std::vector<Control> controls_;

  mutable std::mutex mutex_;
  std::condition_variable wake_;
  std::deque<Completion> completions_;
  std::deque<Read> reads_;
  std::vector<uint8_t> frame_;  // the latest host frame, converted to YUY2 at width_ x height_
  uint32_t CopyFrame(Guest g, uint32_t buffer, uint32_t pitch) const;
  uint64_t sequence_ = 0;
  uint32_t dispatching_ = 0;
  bool stop_ = false;
  std::thread worker_;
  GuestContext context_;
};

inline UsbCamera& Usbcam() { return Instance<UsbCamera>::Get(); }

}  // namespace any360::sys
