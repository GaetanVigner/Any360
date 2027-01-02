// NoteGpuFailure: the results it notes (errors, not VK_SUCCESS, VK_SUBOPTIMAL_KHR, VK_TIMEOUT or
// VK_ERROR_OUT_OF_DATE_KHR), once per call and result, and the "GPU failure: ..." line the exit trace's log gets.
#include <cstdio>
#include <string>
#include <vector>

#include "any360/gfx/vulkan/device.h"
#include "any360/gfx/vulkan/renderer.h"
#include "any360/sys/exit_trace.h"

namespace {

int g_failures = 0;
std::vector<std::string> g_lines;

void Check(bool ok, const char* what) {
  if (!ok) {
    ++g_failures;
    std::printf("FAIL: %s\n", what);
  }
}

}  // namespace

int main() {
  using any360::gfx::vk::NoteGpuFailure;
  any360::sys::InstallExitTrace({"", [](const std::string& line) { g_lines.push_back(line); }});
  const std::vector<std::string>& lines = g_lines;

  Check(!NoteGpuFailure("vkQueueSubmit", VK_SUCCESS), "VK_SUCCESS not noted");
  Check(!NoteGpuFailure("vkAcquireNextImageKHR", VK_SUBOPTIMAL_KHR), "VK_SUBOPTIMAL_KHR not noted");
  Check(!NoteGpuFailure("vkWaitForFences", VK_TIMEOUT), "VK_TIMEOUT not noted");
  Check(!NoteGpuFailure("vkQueuePresentKHR", VK_ERROR_OUT_OF_DATE_KHR), "VK_ERROR_OUT_OF_DATE_KHR not noted");
  Check(lines.empty(), "nothing logged for results that are not failures");

  Check(NoteGpuFailure("vkQueueSubmit", VK_ERROR_DEVICE_LOST), "device lost in vkQueueSubmit noted");
  Check(!NoteGpuFailure("vkQueueSubmit", VK_ERROR_DEVICE_LOST), "the same call and result noted once");
  Check(NoteGpuFailure("vkWaitForFences", VK_ERROR_DEVICE_LOST), "the same result from another call noted");
  Check(NoteGpuFailure("vkQueueSubmit", VK_ERROR_OUT_OF_DEVICE_MEMORY), "another result from the same call noted");
  Check(NoteGpuFailure("vkCreateSwapchainKHR", VkResult(-1000999)), "an unnamed error noted");

  const char* expected[] = {
      "GPU failure: vkQueueSubmit returned VK_ERROR_DEVICE_LOST; stack ",
      "GPU failure: vkWaitForFences returned VK_ERROR_DEVICE_LOST; stack ",
      "GPU failure: vkQueueSubmit returned VK_ERROR_OUT_OF_DEVICE_MEMORY; stack ",
      "GPU failure: vkCreateSwapchainKHR returned VkResult -1000999; stack ",
  };
  Check(lines.size() == 4, "four lines logged");
  for (size_t i = 0; i < lines.size() && i < 4; ++i) {
    if (lines[i].rfind(expected[i], 0) != 0) {
      std::printf("line %zu: %s\n", i, lines[i].c_str());
      Check(false, expected[i]);
    }
  }
  // The stall line's words for FinishBatch's step, and the slow destruction's line.
  using any360::gfx::vk::DestroyCall;
  using any360::gfx::vk::FinishStepText;
  using any360::gfx::vk::PackDestroy;
  using any360::gfx::vk::SlowDestroyLine;
  using namespace std::chrono_literals;
  const uint64_t image = PackDestroy(DestroyCall::kImage, 8u << 20), view = PackDestroy(DestroyCall::kView, 0);
  const auto text = [](const std::string& got, const char* want) {
    if (got != want) std::printf("got \"%s\"\n", got.c_str());
    Check(got == want, want);
  };
  text(FinishStepText(0, 0, 0, 0, 0ns), "");
  text(FinishStepText(12, 0, 0, 0, 0ns), "");
  text(FinishStepText(4, 0, 0, 0, 0ns), " (write-backs)");
  text(FinishStepText(7, 0, 0, 0, 0ns), " (fences and interrupts)");
  text(FinishStepText(5, 0, 3, 0, 0ns), " (staging; 3 buffers; no destruction call in progress)");
  text(FinishStepText(5, 0, 1, PackDestroy(DestroyCall::kBuffer, 64u << 20), 7s),
       " (staging; 1 buffers; in vkDestroyBuffer (65536 KB) for 7.0 s)");
  text(FinishStepText(8, 2, 12, image, 5200ms), " (retired images; image 3 of 12; in vkDestroyImage (8192 KB) for 5.2 s)");
  text(FinishStepText(8, 12, 12, 0, 0ns), " (retired images; image 12 of 12; no destruction call in progress)");
  text(FinishStepText(9, 0, 2, view, 100ms), " (retired views; view 1 of 2; in vkDestroyImageView for 0.1 s)");
  text(FinishStepText(10, 0, 0, 0, 0ns), " (sample pool; no destruction call in progress)");
  text(FinishStepText(11, 0, 0, 0, 0ns), " (actions' queue; no destruction call in progress)");
  text(FinishStepText(3, 0, 0, PackDestroy(DestroyCall::kMemory, 4096), 2s),
       " (memexport logs; in vkFreeMemory (4 KB) for 2.0 s)");
  text(SlowDestroyLine(image, 100ms), "");
  text(SlowDestroyLine(image, 5234ms), "Any360: slow destruction: vkDestroyImage (8192 KB) took 5234 ms");
  text(SlowDestroyLine(PackDestroy(DestroyCall::kHeldLock, 0), 101ms),
       "Any360: slow destruction: the allocation table's lock took 101 ms");

  std::printf("%s\n", g_failures ? "gfx_gpu_failure_tests FAILED" : "gfx_gpu_failure_tests passed");
  return g_failures ? 1 : 0;
}
