// A Win32 child window over the whole client area of another window, for a swapchain of our own on a window another
// presenter draws (docs/GFX.md). It is created hidden, follows its parent's client area (empty when the parent's is,
// as when minimized), never takes the focus and lets the mouse through to the parent. It belongs to the parent's thread,
// which pumps both: Create runs on that thread; the other calls run on any thread and never wait for it.
#pragma once

#include <string>

namespace any360::gfx::vk {

class ChildWindow {
 public:
  ChildWindow() = default;
  ChildWindow(const ChildWindow&) = delete;
  ChildWindow& operator=(const ChildWindow&) = delete;
  ~ChildWindow() { Destroy(); }

  // `parent`: an HWND of the calling thread. False with error() when the child cannot be made.
  bool Create(void* parent);
  void* handle() const { return window_; }  // the child's HWND, null when there is none
  const std::string& error() const { return error_; }
  // Shows `window` (a handle() of this class) without activating it and keeps the parent's own painting off it.
  static void Show(void* window);
  void Destroy();

 private:
  void* window_ = nullptr;
  std::string error_;
};

}  // namespace any360::gfx::vk
