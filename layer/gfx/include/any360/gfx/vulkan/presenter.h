// Presentation: a swapchain on the window surface the platform layer made (Device's surface), each frame of RGBA8
// pixels (a swap's front buffer) uploaded and blitted onto the swapchain image, scaled with its aspect ratio kept
// (black bars), FIFO (vsync) unless asked otherwise. The blit converts to whatever the surface's format is (BGRA on most desktops).
#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "device.h"

namespace any360::gfx::vk {

// The present mode a swapchain is made with: the first of `wanted` the surface has, else FIFO (the one every surface
// has).
inline VkPresentModeKHR ChoosePresentMode(const std::vector<VkPresentModeKHR>& wanted,
                                          const std::vector<VkPresentModeKHR>& available) {
  for (const VkPresentModeKHR w : wanted) {
    for (const VkPresentModeKHR mode : available) {
      if (mode == w) return w;
    }
  }
  return VK_PRESENT_MODE_FIFO_KHR;
}
inline VkPresentModeKHR ChoosePresentMode(VkPresentModeKHR wanted, const std::vector<VkPresentModeKHR>& available) {
  return ChoosePresentMode(std::vector<VkPresentModeKHR>{wanted}, available);
}

// The present modes asked for, in order: FIFO with vsync, or on a window another presenter draws (`shared_window`);
// else IMMEDIATE, else MAILBOX, else FIFO.
inline std::vector<VkPresentModeKHR> PresentModeOrder(bool vsync, bool shared_window) {
  if (vsync || shared_window) return {VK_PRESENT_MODE_FIFO_KHR};
  return {VK_PRESENT_MODE_IMMEDIATE_KHR, VK_PRESENT_MODE_MAILBOX_KHR, VK_PRESENT_MODE_FIFO_KHR};
}

// The mode `asked` names (ANY360_PRESENT_MODE: fifo, mailbox or immediate), if it names one.
inline std::optional<VkPresentModeKHR> NamedPresentMode(std::string_view asked) {
  if (asked == "fifo") return VK_PRESENT_MODE_FIFO_KHR;
  if (asked == "mailbox") return VK_PRESENT_MODE_MAILBOX_KHR;
  if (asked == "immediate") return VK_PRESENT_MODE_IMMEDIATE_KHR;
  return std::nullopt;
}

// Whether vsync off alone presents without waiting for the display on Windows; off: FIFO, unless ANY360_PRESENT_MODE
// names another mode.
inline constexpr bool kWindowsUnsyncedByDefault = false;

// Whether the swapchain goes in a child window of our own (child_window.h): on Windows, when a mode other than FIFO is
// wanted.
inline bool WantsChildWindow(bool vsync, std::string_view asked, bool windows) {
  if (!windows) return false;
  const std::optional<VkPresentModeKHR> named = NamedPresentMode(asked);
  return named ? *named != VK_PRESENT_MODE_FIFO_KHR : kWindowsUnsyncedByDefault && !vsync;
}

// What the presenter is asked for, and the log's line saying it and why. `child_window`: the swapchain is in one;
// `child_error`: why a wanted one was not made.
struct PresentChoice {
  std::vector<VkPresentModeKHR> modes;
  std::string log;
};
inline PresentChoice ChoosePresentOrder(bool vsync, std::string_view asked, bool windows, bool child_window,
                                        const std::string& child_error) {
  const std::optional<VkPresentModeKHR> named = NamedPresentMode(asked);
  const bool shared = windows && !child_window;
  const std::string in_child = child_window ? ", in a child window of our own over the title's" : "";
  if (shared && WantsChildWindow(vsync, asked, windows)) {
    return {{VK_PRESENT_MODE_FIFO_KHR},
            "Any360: present mode fifo in the title's window, no child window made (" + child_error +
                "); mailbox and immediate show nothing on NVIDIA in a window the runtime's presenter drew"};
  }
  if (named) return {{*named}, "Any360: present mode " + std::string(asked) + " asked for by ANY360_PRESENT_MODE" + in_child};
  if (vsync) return {PresentModeOrder(vsync, shared), "Any360: present mode fifo (vsync on)"};
  if (shared) {
    return {PresentModeOrder(vsync, shared),
            "Any360: vsync off: present mode fifo in the title's window (ANY360_PRESENT_MODE=immediate or mailbox presents "
            "without waiting for the display, in a child window)"};
  }
  return {PresentModeOrder(vsync, shared),
          "Any360: vsync off: present mode immediate, else mailbox, else fifo, as the surface offers" + in_child};
}

// The overlay's draw, recorded after the frame's blit: a `width` x `height` band of pixels (rows `width` apart, in the
// target's format) copied from `band` onto the top-left corner of `target`, which is in TRANSFER_DST layout.
void RecordOverlayCopy(const Functions& f, VkCommandBuffer cb, VkBuffer band, VkImage target, uint32_t width,
                       uint32_t height);

class Presenter {
 public:
  explicit Presenter(Device& device) : device_(device) {}
  ~Presenter();

  // (Re)creates the swapchain for the window's drawable size (call again when it changes).
  bool Resize(uint32_t width, uint32_t height);
  // Shows `rgba` (width x height, R in the low byte). False with error() on failure; a swapchain the window has
  // outgrown is recreated on the next Resize. While the window is minimized (a zero extent) nothing is presented and
  // true is returned; the swapchain is made again at the first present after the window is restored.
  bool Present(const uint32_t* rgba, uint32_t width, uint32_t height);
  // Shows a width x height image already on the GPU: `blit` records its blit onto the swapchain image (in
  // TRANSFER_DST layout) over the rectangle given.
  using BlitFn = std::function<void(VkCommandBuffer, VkImage target, VkOffset3D dst0, VkOffset3D dst1)>;
  bool Present(const BlitFn& blit, uint32_t width, uint32_t height);

  uint64_t presented() const { return presented_; }
  // False while the window is minimized (or none was made yet): its frames are not presented.
  bool has_swapchain() const { return swapchain_ != VK_NULL_HANDLE; }
  // Swapchain recreations (each waits for the device to be idle): the Resize calls and the one made when a
  // minimized window comes back.
  uint64_t recreations() const { return recreations_; }
  // Text drawn over the top-left corner of every frame presented (the frame counter, --any360_fps_overlay), a line
  // per newline, in the small built-in font of gfx/frame_counter.h (characters it lacks are blank). Empty: none, and
  // nothing recorded. Rasterized into a frame slot's own buffer when it changes (no wait on the other frames in
  // flight), copied onto the swapchain image each frame.
  void SetOverlay(const std::string& text);
  // The present mode: FIFO (vertical sync) unless another is asked for and the surface has it. On Windows the others are
  // for a surface on a window no D3D12 swapchain presented to (PresentModeOrder, docs/GFX.md). Takes effect at the next
  // Resize.
  void PreferPresentMode(VkPresentModeKHR mode) { wanted_ = {mode}; }
  // The first of `modes` the surface has (FIFO when none): PresentModeOrder's list.
  void PreferPresentModes(std::vector<VkPresentModeKHR> modes) { wanted_ = std::move(modes); }
  VkFormat format() const { return format_; }
  const std::string& error() const { return error_; }
  // The swapchain as made by the last Resize ("1280x720, format 44, mailbox, 3 images"), or why there is none.
  std::string Describe() const;

 private:
  bool Fail(const std::string& why) {
    error_ = why;
    return false;
  }
  bool Fail(const std::string& why, VkResult result) { return Fail(why + " (VkResult " + std::to_string(int(result)) + ")"); }
  void DestroySwapchain();
  bool Minimized() const;  // the surface's current extent is zero
  bool OutOfDate();        // after VK_ERROR_OUT_OF_DATE_KHR: true (the swapchain let go) when the window is minimized
  bool PresentWith(const uint32_t* rgba, const BlitFn* blit, uint32_t width, uint32_t height);

  Device& device_;
  VkSwapchainKHR swapchain_ = VK_NULL_HANDLE;
  std::vector<VkImage> images_;
  VkFormat format_ = VK_FORMAT_UNDEFINED;
  VkExtent2D extent_{};
  VkExtent2D requested_{};  // the size the last Resize asked for
  uint64_t recreations_ = 0;
  // While a swapchain is up, the surface's extent is read every kExtentCheckEvery presents (a minimized window that
  // still accepts presents); without one, at every present.
  static constexpr uint32_t kExtentCheckEvery = 16;
  uint32_t extent_checks_ = 0;
  VkPresentModeKHR mode_ = VK_PRESENT_MODE_FIFO_KHR;
  std::vector<VkPresentModeKHR> wanted_ = {VK_PRESENT_MODE_FIFO_KHR};
  VkCommandPool pool_ = VK_NULL_HANDLE;
  // Frames in flight: a present waits for the one three frames back, not the last (the renderer's thread otherwise
  // waits for the GPU to finish every frame before it records the next).
  static constexpr uint32_t kFrames = 3;
  VkCommandBuffer cbs_[kFrames] = {};
  VkFence acquired_[kFrames] = {};  // signaled when the acquired image is free; waited on the CPU, never on the queue
  VkFence fences_[kFrames] = {};
  uint32_t slot_ = 0;
  std::vector<VkSemaphore> rendered_;  // one per swapchain image
  Image frame_;
  Buffer staging_;
  std::string overlay_text_;
  uint64_t overlay_version_ = 0;  // bumped by each new text
  // The overlay's pixels for each frame slot, in the swapchain's format, and the text version and size they hold.
  struct OverlaySlot {
    Buffer buffer;
    uint64_t version = ~0ull;
    uint32_t width = 0, height = 0;
  };
  OverlaySlot overlay_[kFrames];
  void DrawOverlay(VkCommandBuffer cb, VkImage target, uint32_t slot);  // slot: the frame being recorded
  uint64_t presented_ = 0;
  std::string error_;
};

}  // namespace any360::gfx::vk
