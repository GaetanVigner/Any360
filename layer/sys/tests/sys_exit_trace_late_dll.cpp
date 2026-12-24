// A DLL that sys_exit_trace_tests loads after InstallExitTrace: it ends the process through its own import table, as a
// driver loaded at device creation (the Vulkan loader, a GPU's ICD) would.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

volatile int g_after = 0;

extern "C" __declspec(dllexport) void LateTerminateProcess(unsigned code) {
  TerminateProcess(GetCurrentProcess(), code);
  g_after = 1;
}
extern "C" __declspec(dllexport) void LateExitProcess(unsigned code) { ExitProcess(code); }
