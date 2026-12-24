// The title's window when its runtime does not open it with SDL: the window toolkit's own native window, found through
// the libraries the runtime already loaded (GTK 3 on X11), and the choice among a toolkit's windows.
#pragma once

#include <cstddef>
#include <cstdint>
#include <span>
#include <string>

struct VkInstance_T;
struct VkSurfaceKHR_T;

namespace any360::host::rexglue {

struct WindowCandidate {
  bool visible = false;
  uint32_t width = 0, height = 0;
};

constexpr size_t kNoWindow = SIZE_MAX;

// The visible candidate with the largest area (the first of equal ones), kNoWindow when none is visible with an area.
inline size_t LargestVisibleWindow(std::span<const WindowCandidate> candidates) {
  size_t best = kNoWindow;
  uint64_t area = 0;
  for (size_t i = 0; i < candidates.size(); ++i) {
    const uint64_t a = uint64_t(candidates[i].width) * candidates[i].height;
    if (candidates[i].visible && a > area) {
      best = i;
      area = a;
    }
  }
  return best;
}

// An X11 window as XCB sees it: the connection (xcb_connection_t*) and the window's id.
struct X11Window {
  void* connection = nullptr;
  uint32_t window = 0;
  explicit operator bool() const { return connection && window; }
};

// On the runtime's UI thread: in the largest visible GTK toplevel, its largest visible drawing area (where a runtime
// presents; the toplevel itself when it has none), when GTK draws on X11. False with the reason when GTK is not
// loaded, draws on another display system, or shows no window.
bool FindGtkX11Window(X11Window& out, std::string& error);

// The window's size in pixels, from the X server (thread-safe); false when the server no longer has it.
bool X11WindowSize(const X11Window& window, uint32_t& width, uint32_t& height);

// The instance extensions an X11 window's surface needs, and the surface (a VkSurfaceKHR; null when it cannot be made).
std::span<const char* const> X11SurfaceExtensions();
VkSurfaceKHR_T* CreateX11Surface(VkInstance_T* instance, const X11Window& window);

}  // namespace any360::host::rexglue
