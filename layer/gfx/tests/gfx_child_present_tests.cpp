// vk::Presenter on a vk::ChildWindow of a hidden window, in the mode taken with vsync off: frames presented, the
// swapchain made again at the child's new size after the parent's, and nothing presented while the client area is empty.
// Skipped (exit 77) without a device, a surface or a swapchain.
//
//   gfx_child_present_tests [GPU]   (GPU: a substring of the device name)
#include <cstdio>
#include <string>
#include <vector>

#include "any360/gfx/vulkan/child_window.h"
#include "any360/gfx/vulkan/presenter.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <vulkan/vulkan_win32.h>

namespace vk = any360::gfx::vk;

namespace {
int g_failures = 0;
#define CHECK(condition)                                                          \
  do {                                                                            \
    if (!(condition) && ++g_failures <= 20)                                       \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition);                 \
  } while (0)
}  // namespace

int main(int argc, char** argv) {
  const HWND parent = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, L"STATIC", L"", WS_POPUP, -20000, -20000, 320,
                                      180, nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
  vk::ChildWindow child;
  if (!child.Create(parent)) {
    std::printf("gfx_child_present_tests: skipped (%s)\n", child.error().c_str());
    return 77;
  }
  const HWND window = static_cast<HWND>(child.handle());
  vk::DeviceOptions options;
  if (argc > 1) options.prefer = argv[1];
  options.instance_extensions = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
  options.make_surface = [window](VkInstance instance) {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkGetInstanceProcAddr")));
    auto create = get ? reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(get(instance, "vkCreateWin32SurfaceKHR")) : nullptr;
    VkWin32SurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    info.hinstance = GetModuleHandleA(nullptr);
    info.hwnd = window;
    if (!create || create(instance, &info, nullptr, &surface) != VK_SUCCESS) return VkSurfaceKHR(VK_NULL_HANDLE);
    return surface;
  };
  {
    vk::Device device;
    if (!device.Create(options) || !device.surface()) {
      std::printf("gfx_child_present_tests: skipped (%s)\n", device.error().c_str());
      return 77;
    }
    vk::Presenter presenter(device);
    presenter.PreferPresentModes(vk::PresentModeOrder(false, false));
    if (!presenter.Resize(320, 180) || !presenter.has_swapchain()) {
      std::printf("gfx_child_present_tests: skipped (%s)\n", presenter.error().c_str());
      return 77;
    }
    std::printf("gfx_child_present_tests: %s, %s\n", device.properties().deviceName, presenter.Describe().c_str());
    CHECK(presenter.Describe().find("320x180") == 0);
    const std::vector<uint32_t> pixels(64 * 64, 0xFF808080u);
    const auto present = [&](uint32_t frames) {
      for (uint32_t i = 0; i < frames; ++i) {
        if (!presenter.Present(pixels.data(), 64, 64)) {
          std::printf("present: %s\n", presenter.error().c_str());
          ++g_failures;
          return;
        }
      }
    };
    present(30);
    CHECK(presenter.presented() == 30);
    for (const auto [w, h] : {std::pair{640, 360}, {200, 400}}) {
      SetWindowPos(parent, nullptr, 0, 0, w, h, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
      RECT r{};
      GetClientRect(window, &r);
      CHECK(r.right == w && r.bottom == h);
      CHECK(presenter.Resize(uint32_t(r.right), uint32_t(r.bottom)));
      CHECK(presenter.Describe().find(std::to_string(w) + "x" + std::to_string(h)) == 0);
      const uint64_t before = presenter.presented();
      present(30);
      CHECK(presenter.presented() == before + 30);
    }
    SetWindowPos(parent, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);
    present(17);  // the empty area seen within 16 presents
    const uint64_t shown = presenter.presented();
    present(30);
    CHECK(presenter.presented() == shown && !presenter.has_swapchain());
    CHECK(!IsWindowVisible(window) && !IsWindowVisible(parent));
  }
  child.Destroy();
  DestroyWindow(parent);
  std::printf("%s\n", g_failures ? "FAILED" : "all passed");
  return g_failures ? 1 : 0;
}
