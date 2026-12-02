// vk::Presenter and the queue it shares with the renderer's batches: after each present (FIFO, the default mode), an
// empty batch is submitted on the same queue and the time from its submission to its fence is measured, against the
// same batch submitted just before the present (the control: what the machine's load alone costs). The present must
// leave nothing on the queue that waits for the display, so the batch after it completes in about the control's time.
// The window is created hidden; a test that gets no surface or no swapchain is skipped (exit 77).
//
//   gfx_present_queue_tests [GPU] [--frames N]   (GPU: a substring of the device name)
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#include "any360/gfx/vulkan/presenter.h"

#define SDL_MAIN_HANDLED
#include <SDL3/SDL.h>
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <vulkan/vulkan_win32.h>

namespace vk = any360::gfx::vk;
using Clock = std::chrono::steady_clock;

int main(int argc, char** argv) {
  vk::DeviceOptions options;
  uint32_t frames = 30;
  for (int i = 1; i < argc; ++i) {
    if (!std::strcmp(argv[i], "--frames") && i + 1 < argc) frames = uint32_t(std::strtoul(argv[++i], nullptr, 10));
    else options.prefer = argv[i];
  }
  if (!SDL_Init(SDL_INIT_VIDEO)) {
    std::printf("SKIP: SDL_Init: %s\n", SDL_GetError());
    return 77;
  }
  SDL_Window* window = SDL_CreateWindow("Any360 present queue test", 320, 180, SDL_WINDOW_HIDDEN);
  if (!window) {
    std::printf("SKIP: no window: %s\n", SDL_GetError());
    return 77;
  }
  options.instance_extensions = {VK_KHR_SURFACE_EXTENSION_NAME, VK_KHR_WIN32_SURFACE_EXTENSION_NAME};
  options.make_surface = [window](VkInstance instance) {
    VkSurfaceKHR surface = VK_NULL_HANDLE;
    auto get = reinterpret_cast<PFN_vkGetInstanceProcAddr>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleA("vulkan-1.dll"), "vkGetInstanceProcAddr")));
    auto create = get ? reinterpret_cast<PFN_vkCreateWin32SurfaceKHR>(get(instance, "vkCreateWin32SurfaceKHR")) : nullptr;
    VkWin32SurfaceCreateInfoKHR info{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    info.hinstance = GetModuleHandleA(nullptr);
    info.hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (!create || !info.hwnd || create(instance, &info, nullptr, &surface) != VK_SUCCESS) return VkSurfaceKHR(VK_NULL_HANDLE);
    return surface;
  };
  int failures = 0;
  {
    vk::Device device;
    if (!device.Create(options) || !device.surface()) {
      std::printf("SKIP: no device with a surface: %s\n", device.error().c_str());
      return 77;
    }
    std::printf("gfx_present_queue_tests: %s\n", device.properties().deviceName);
    vk::Presenter presenter(device);
    if (!presenter.Resize(320, 180)) {
      std::printf("SKIP: swapchain: %s\n", presenter.error().c_str());
      return 77;
    }
    const vk::Functions& f = device.fn();
    VkDevice d = device.device();
    VkCommandPoolCreateInfo pool_info{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
    pool_info.queueFamilyIndex = device.queue_family();
    VkCommandPool pool = VK_NULL_HANDLE;
    f.vkCreateCommandPool(d, &pool_info, nullptr, &pool);
    VkCommandBufferAllocateInfo alloc{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
    alloc.commandPool = pool;
    alloc.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
    alloc.commandBufferCount = 1;
    VkCommandBuffer cb = VK_NULL_HANDLE;
    f.vkAllocateCommandBuffers(d, &alloc, &cb);
    VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    f.vkBeginCommandBuffer(cb, &begin);
    f.vkEndCommandBuffer(cb);
    VkFenceCreateInfo fence_info{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
    VkFence fence = VK_NULL_HANDLE;
    f.vkCreateFence(d, &fence_info, nullptr, &fence);

    std::vector<uint32_t> pixels(64 * 64, 0xFF808080u);
    std::vector<double> ms, control;
    VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    submit.commandBufferCount = 1;
    submit.pCommandBuffers = &cb;
    auto timed_batch = [&] {
      const Clock::time_point t0 = Clock::now();
      {
        std::lock_guard lock(device.queue_mutex());
        f.vkQueueSubmit(device.queue(), 1, &submit, fence);
      }
      f.vkWaitForFences(d, 1, &fence, VK_TRUE, UINT64_MAX);
      f.vkResetFences(d, 1, &fence);
      return std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    };
    uint32_t presented = 0;
    for (uint32_t i = 0; i < frames; ++i) {
      SDL_PumpEvents();
      const double before = timed_batch();
      if (!presenter.Present(pixels.data(), 64, 64)) {
        std::printf("present %u: %s\n", i, presenter.error().c_str());
        continue;
      }
      ++presented;
      control.push_back(before);
      ms.push_back(timed_batch());
    }
    {
      std::lock_guard lock(device.queue_mutex());
      f.vkDeviceWaitIdle(d);
    }
    f.vkDestroyFence(d, fence, nullptr);
    f.vkDestroyCommandPool(d, pool, nullptr);
    if (presented < frames / 2) {
      std::printf("SKIP: %u of %u frames presented\n", presented, frames);
      return 77;
    }
    std::sort(ms.begin(), ms.end());
    std::sort(control.begin(), control.end());
    const double median = ms[ms.size() / 2], worst = ms.back(), control_median = control[control.size() / 2];
    const double bound = 4 * control_median + 4.0;
    std::printf("batch after a present: %zu batches, submit to completion median %.3f ms, worst %.3f ms; the same batch "
                "before the present: median %.3f ms; bound %.3f ms\n", ms.size(), median, worst, control_median, bound);
    if (median > bound) {
      std::printf("FAIL: a batch submitted after a present waited %.3f ms (median) for the display\n", median);
      ++failures;
    }

    // Minimized: one recreation once the change is seen, then presents that do nothing and recreate nothing; restored (off
    // the screen): one recreation at the first present, then frames presented again with no more.
    {
      VkSurfaceCapabilitiesKHR probe;
      const Clock::time_point t0 = Clock::now();
      for (int i = 0; i < 1000; ++i) f.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device.physical(), device.surface(), &probe);
      std::printf("surface extent query (each present): %.0f ns a call\n",
                  std::chrono::duration<double, std::nano>(Clock::now() - t0).count() / 1000);
    }
    const HWND hwnd =
        static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    SetWindowPos(hwnd, nullptr, -20000, -20000, 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
    ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
    if (!IsIconic(hwnd)) ShowWindow(hwnd, SW_SHOWMINNOACTIVE);
    VkSurfaceCapabilitiesKHR caps;
    for (int wait = 0; wait < 100; ++wait) {
      SDL_PumpEvents();
      f.vkGetPhysicalDeviceSurfaceCapabilitiesKHR(device.physical(), device.surface(), &caps);
      if (!caps.currentExtent.width || !caps.currentExtent.height) break;
      SDL_Delay(10);
    }
    if (caps.currentExtent.width && caps.currentExtent.height) {
      std::printf("minimized: skipped (iconic %d; the surface keeps a %ux%u extent)\n", int(IsIconic(hwnd)),
                  caps.currentExtent.width, caps.currentExtent.height);
    } else {
      for (int i = 0; i < 17; ++i) presenter.Present(pixels.data(), 64, 64);  // the minimize seen within 16 presents
      const uint64_t made = presenter.recreations(), shown = presenter.presented();
      uint32_t ok = 0;
      for (uint32_t i = 0; i < frames; ++i) ok += presenter.Present(pixels.data(), 64, 64) ? 1 : 0;
      const uint64_t made_minimized = presenter.recreations() - made, shown_minimized = presenter.presented() - shown;
      ShowWindow(hwnd, SW_SHOWNOACTIVATE);
      SDL_PumpEvents();
      uint32_t restored_ok = 0;
      for (uint32_t i = 0; i < 10; ++i) restored_ok += presenter.Present(pixels.data(), 64, 64) ? 1 : 0;
      const uint64_t made_restored = presenter.recreations() - made - made_minimized;
      const uint64_t shown_restored = presenter.presented() - shown - shown_minimized;
      std::printf("minimized: %u of %u presents returned true, %llu presented, %llu recreations; restored: %u of 10 true, "
                  "%llu presented, %llu recreations\n", ok, frames, (unsigned long long)shown_minimized,
                  (unsigned long long)made_minimized, restored_ok, (unsigned long long)shown_restored,
                  (unsigned long long)made_restored);
      if (ok != frames || shown_minimized || made_minimized) {
        std::printf("FAIL: a minimized window's presents must return true, present nothing and recreate nothing\n");
        ++failures;
      }
      if (restored_ok != 10 || shown_restored != 10 || made_restored != 1) {
        std::printf("FAIL: a restored window gets one recreation and every frame presented\n");
        ++failures;
      }
      ShowWindow(hwnd, SW_HIDE);
    }
  }
  SDL_DestroyWindow(window);
  SDL_Quit();
  std::printf("%s\n", failures ? "FAILED" : "all passed");
  return failures ? 1 : 0;
}
