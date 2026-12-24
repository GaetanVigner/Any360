// The host capture devices on Linux: V4L2 video capture nodes (/dev/video*), streamed through memory-mapped buffers
// on a thread of their own, in YUYV, UYVY or NV12 (the first of these the device offers).
#ifdef __linux__

#include <fcntl.h>
#include <linux/videodev2.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cerrno>
#include <cstring>
#include <filesystem>

#include "any360/sys/camera.h"

namespace any360::sys {

namespace {

int Ioctl(int fd, unsigned long request, void* arg) {
  int r;
  do r = ioctl(fd, request, arg);
  while (r < 0 && errno == EINTR);
  return r;
}

struct Node {
  std::string path, name;
};

std::vector<Node> Nodes() {
  std::vector<Node> out;
  std::error_code ec;
  for (const auto& entry : std::filesystem::directory_iterator("/dev", ec)) {
    const std::string path = entry.path().string();
    if (entry.path().filename().string().rfind("video", 0) != 0) continue;
    const int fd = open(path.c_str(), O_RDWR | O_NONBLOCK);
    if (fd < 0) continue;
    v4l2_capability cap{};
    if (Ioctl(fd, VIDIOC_QUERYCAP, &cap) == 0) {
      const uint32_t caps = (cap.capabilities & V4L2_CAP_DEVICE_CAPS) ? cap.device_caps : cap.capabilities;
      if ((caps & V4L2_CAP_VIDEO_CAPTURE) && (caps & V4L2_CAP_STREAMING)) {
        out.push_back({path, reinterpret_cast<const char*>(cap.card)});
      }
    }
    close(fd);
  }
  std::sort(out.begin(), out.end(), [](const Node& a, const Node& b) { return a.path < b.path; });
  return out;
}

PixelFormat FormatOf(uint32_t fourcc) {
  switch (fourcc) {
    case V4L2_PIX_FMT_YUYV:
      return PixelFormat::kYuy2;
    case V4L2_PIX_FMT_UYVY:
      return PixelFormat::kUyvy;
    case V4L2_PIX_FMT_NV12:
      return PixelFormat::kNv12;
  }
  return PixelFormat::kNone;
}

class V4l2Camera : public CameraDevice {
 public:
  explicit V4l2Camera(std::string path) : path_(std::move(path)) {}
  ~V4l2Camera() override { Stop(); }

  bool Start(uint32_t width, uint32_t height, uint32_t fps, CameraSink* sink) override {
    Stop();
    fd_ = open(path_.c_str(), O_RDWR | O_NONBLOCK);
    if (fd_ < 0) return false;
    if (!Configure(width, height, fps) || !Map()) {
      Close();
      return false;
    }
    v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    if (Ioctl(fd_, VIDIOC_STREAMON, &type) < 0) {
      Close();
      return false;
    }
    sink_ = sink;
    stop_ = false;
    thread_ = std::thread([this] { Run(); });
    return true;
  }

  void Stop() override {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (fd_ >= 0) {
      v4l2_buf_type type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      Ioctl(fd_, VIDIOC_STREAMOFF, &type);
    }
    Close();
  }

 private:
  bool Configure(uint32_t width, uint32_t height, uint32_t fps) {
    for (const uint32_t fourcc : {V4L2_PIX_FMT_YUYV, V4L2_PIX_FMT_UYVY, V4L2_PIX_FMT_NV12}) {
      v4l2_format f{};
      f.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      f.fmt.pix.width = width;
      f.fmt.pix.height = height;
      f.fmt.pix.pixelformat = fourcc;
      f.fmt.pix.field = V4L2_FIELD_NONE;
      if (Ioctl(fd_, VIDIOC_S_FMT, &f) < 0 || f.fmt.pix.pixelformat != fourcc) continue;
      format_ = FormatOf(fourcc);
      width_ = f.fmt.pix.width;
      height_ = f.fmt.pix.height;
      stride_ = f.fmt.pix.bytesperline ? f.fmt.pix.bytesperline : (format_ == PixelFormat::kNv12 ? width_ : 2 * width_);
      v4l2_streamparm parm{};
      parm.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      parm.parm.capture.timeperframe = {1, fps ? fps : 30};
      Ioctl(fd_, VIDIOC_S_PARM, &parm);
      return width_ && height_;
    }
    return false;
  }

  bool Map() {
    v4l2_requestbuffers req{};
    req.count = 4;
    req.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
    req.memory = V4L2_MEMORY_MMAP;
    if (Ioctl(fd_, VIDIOC_REQBUFS, &req) < 0 || req.count < 2) return false;
    for (uint32_t i = 0; i < req.count; ++i) {
      v4l2_buffer b{};
      b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      b.memory = V4L2_MEMORY_MMAP;
      b.index = i;
      if (Ioctl(fd_, VIDIOC_QUERYBUF, &b) < 0) return false;
      void* p = mmap(nullptr, b.length, PROT_READ | PROT_WRITE, MAP_SHARED, fd_, b.m.offset);
      if (p == MAP_FAILED) return false;
      buffers_.push_back({static_cast<uint8_t*>(p), b.length});
      if (Ioctl(fd_, VIDIOC_QBUF, &b) < 0) return false;
    }
    return true;
  }

  void Run() {
    while (!stop_) {
      pollfd p{fd_, POLLIN, 0};
      if (poll(&p, 1, 100) <= 0) continue;
      v4l2_buffer b{};
      b.type = V4L2_BUF_TYPE_VIDEO_CAPTURE;
      b.memory = V4L2_MEMORY_MMAP;
      if (Ioctl(fd_, VIDIOC_DQBUF, &b) < 0) {
        if (errno == EAGAIN) continue;
        break;
      }
      if (b.index < buffers_.size() && !(b.flags & V4L2_BUF_FLAG_ERROR) &&
          b.bytesused >= size_t(stride_) * height_ * (format_ == PixelFormat::kNv12 ? 3 : 2) / 2) {
        sink_->Frame({format_, width_, height_, int32_t(stride_), buffers_[b.index].data, b.bytesused});
      }
      Ioctl(fd_, VIDIOC_QBUF, &b);
    }
  }

  void Close() {
    for (const auto& b : buffers_) munmap(b.data, b.length);
    buffers_.clear();
    if (fd_ >= 0) close(fd_);
    fd_ = -1;
  }

  struct Mapped {
    uint8_t* data;
    size_t length;
  };
  std::string path_;
  int fd_ = -1;
  PixelFormat format_ = PixelFormat::kNone;
  uint32_t width_ = 0, height_ = 0, stride_ = 0;
  std::vector<Mapped> buffers_;
  CameraSink* sink_ = nullptr;
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

}  // namespace

std::vector<std::string> ListCameraDevices() {
  std::vector<std::string> names;
  for (const Node& n : Nodes()) names.push_back(n.name);
  return names;
}

std::unique_ptr<CameraDevice> OpenCameraDevice(const std::string& name) {
  if (name.empty()) return nullptr;
  for (const Node& n : Nodes()) {
    if (n.name.find(name) != std::string::npos) return std::make_unique<V4l2Camera>(n.path);
  }
  return nullptr;
}

}  // namespace any360::sys

#endif
