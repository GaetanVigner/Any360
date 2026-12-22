// NoteGpuFailure: the results it notes (errors, not VK_SUCCESS, VK_SUBOPTIMAL_KHR, VK_TIMEOUT or
// VK_ERROR_OUT_OF_DATE_KHR), once per call and result, and the "GPU failure: ..." line the exit trace's log gets.
#include <cstdio>
#include <string>
#include <vector>

#include "any360/gfx/vulkan/device.h"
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
  std::printf("%s\n", g_failures ? "gfx_gpu_failure_tests FAILED" : "gfx_gpu_failure_tests passed");
  return g_failures ? 1 : 0;
}
