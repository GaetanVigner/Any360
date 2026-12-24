// any360::sys::InstallExitTrace: each way a process ends from inside, run in a child process of this test, leaves its
// line (cause, code, a stack with module offsets) and the last line in the trace file, on disk once the child is gone:
// exit, _exit, quick_exit, ExitProcess, TerminateProcess of itself, an uncaught exception (std::terminate), abort, a
// cause noted by the caller (a guest title's end), a GPU failure note, and a return from main (the C runtime's exit, with main's value).
// On Windows also: TerminateProcess and ExitProcess called by a DLL loaded after the trace was installed (as the Vulkan
// loader and a GPU driver are), and an unhandled exception.
// Run: sys_exit_trace_tests
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include "any360/sys/exit_trace.h"

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <sys/wait.h>
#endif

namespace fs = std::filesystem;

namespace {

int Child(const std::string& mode, const std::string& path) {
#if defined(_WIN32)
  SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
  _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif
  any360::sys::InstallExitTrace({path, nullptr});
  if (mode == "exit") std::exit(7);
  if (mode == "_exit") _exit(8);
  if (mode == "quick_exit") std::quick_exit(9);
#if defined(_WIN32)
  if (mode == "ExitProcess") ExitProcess(10);
  if (mode == "TerminateProcess") TerminateProcess(GetCurrentProcess(), 11);
  if (mode == "late_terminate" || mode == "late_exit") {
    char exe[MAX_PATH];
    GetModuleFileNameA(nullptr, exe, MAX_PATH);
    const std::string dll = (fs::path(exe).parent_path() / "sys_exit_trace_late.dll").string();
    HMODULE late = LoadLibraryA(dll.c_str());
    if (!late) return 90;
    using Call = void (*)(unsigned);
    auto call = reinterpret_cast<Call>(reinterpret_cast<void*>(
        GetProcAddress(late, mode == "late_terminate" ? "LateTerminateProcess" : "LateExitProcess")));
    if (!call) return 91;
    call(mode == "late_terminate" ? 12 : 13);
  }
  if (mode == "unhandled") *static_cast<volatile int*>(nullptr) = 1;
#endif
  if (mode == "terminate") throw std::runtime_error("boom");
  if (mode == "abort") std::abort();
  if (mode == "note") {
    any360::sys::NoteExit("guest: title terminated", 0);
    std::quick_exit(0);
  }
  if (mode == "gpu") {
    any360::sys::NoteGpuFailure("VK_ERROR_DEVICE_LOST in vkQueueSubmit");
    return 0;
  }
  return 5;
}

int Run(const std::string& self, const std::string& mode, const std::string& path) {
  const std::string command = "\"" + self + "\" child " + mode + " \"" + path + "\"";
#if defined(_WIN32)
  STARTUPINFOA si{};
  si.cb = sizeof si;
  PROCESS_INFORMATION pi{};
  std::string line = command;
  if (!CreateProcessA(nullptr, line.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) return -1;
  WaitForSingleObject(pi.hProcess, INFINITE);
  DWORD code = 0;
  GetExitCodeProcess(pi.hProcess, &code);
  CloseHandle(pi.hThread);
  CloseHandle(pi.hProcess);
  return int(code);
#else
  const int status = std::system(command.c_str());
  return WIFEXITED(status) ? WEXITSTATUS(status) : 128 + WTERMSIG(status);
#endif
}

std::string Read(const fs::path& p) {
  std::ifstream in(p, std::ios::binary);
  return std::string(std::istreambuf_iterator<char>(in), {});
}

struct Case {
  const char* mode;
  int exit_code;  // -1: not checked
  std::vector<std::string> lines;
  bool stack = true;
};

}  // namespace

int main(int argc, char** argv) {
  if (argc >= 4 && std::strcmp(argv[1], "child") == 0) return Child(argv[2], argv[3]);
  const fs::path dir = fs::temp_directory_path() / "any360_sys_exit_trace_tests";
  std::error_code ec;
  fs::create_directories(dir, ec);
  std::vector<Case> cases = {
      {"exit", 7, {"exit: exit, code 7 (0x7)", "exit: last line, exit, code 7"}},
      {"_exit", 8, {"exit: _exit, code 8 (0x8)", "exit: last line, _exit, code 8"}},
      {"quick_exit", 9, {"exit: quick_exit, code 9 (0x9)", "exit: last line, quick_exit, code 9"}},
      {"terminate", 3, {"exit: std::terminate (uncaught boom), code 3", "exit: abort (SIGABRT)"}},
      {"abort", 3, {"exit: abort (SIGABRT), code 3", "exit: last line, abort (SIGABRT)"}},
      {"note", 0, {"exit: guest: title terminated, code 0 (0x0)", "exit: last line, guest: title terminated, code 0"}},
      {"gpu", 0, {"GPU failure: VK_ERROR_DEVICE_LOST in vkQueueSubmit", "exit: last line, exit, code 0"}},
      {"return", 5, {"exit: exit, code 5 (0x5)", "exit: last line, exit, code 5"}},
  };
#if defined(_WIN32)
  cases.push_back({"ExitProcess", 10, {"exit: ExitProcess, code 10 (0xA)", "exit: last line, ExitProcess, code 10"}});
  cases.push_back({"TerminateProcess", 11,
                   {"exit: TerminateProcess of this process, code 11 (0xB)",
                    "exit: last line, TerminateProcess of this process, code 11"}});
  cases.push_back({"late_terminate", 12,
                   {"exit: TerminateProcess of this process, code 12 (0xC)", "sys_exit_trace_late.dll+0x",
                    "exit: last line, TerminateProcess of this process, code 12"}});
  cases.push_back({"late_exit", 13,
                   {"exit: ExitProcess, code 13 (0xD)", "sys_exit_trace_late.dll+0x", "exit: last line, ExitProcess, code 13"}});
  cases.push_back({"unhandled", int(0xC0000005),
                   {"exit: unhandled exception 0xC0000005 at sys_exit_trace_tests.exe+0x",
                    "exit: last line, unhandled exception 0xC0000005"}});
#endif
  int failures = 0;
  for (const Case& c : cases) {
    const fs::path path = dir / (std::string(c.mode) + ".txt");
    fs::remove(path, ec);
    const int code = Run(argv[0], c.mode, path.string());
    const std::string text = Read(path);
    bool ok = c.exit_code < 0 || code == c.exit_code;
    if (!ok) std::printf("FAILED %s: exit code %d, expected %d\n", c.mode, code, c.exit_code);
    for (const std::string& line : c.lines) {
      if (text.find(line) == std::string::npos) {
        std::printf("FAILED %s: no \"%s\" in:\n%s\n", c.mode, line.c_str(), text.c_str());
        ok = false;
      }
    }
    if (c.stack && text.find("; stack ") == std::string::npos) {
      std::printf("FAILED %s: no stack in:\n%s\n", c.mode, text.c_str());
      ok = false;
    }
#if defined(_WIN32)
    if (c.stack && text.find("+0x") == std::string::npos) {
      std::printf("FAILED %s: the stack has no module offsets:\n%s\n", c.mode, text.c_str());
      ok = false;
    }
#endif
    if (ok) {
      const size_t first = text.find("exit: ") != std::string::npos ? text.find("exit: ") : text.find("GPU failure");
      const size_t end = text.find('\n', first);
      std::printf("sys_exit_trace_tests: %-16s code %3d  %s\n", c.mode, code,
                  text.substr(first, std::min<size_t>(end - first, 110)).c_str());
    } else {
      ++failures;
    }
  }
  fs::remove_all(dir, ec);
  std::printf("sys_exit_trace_tests: %s\n", failures ? "FAILED" : "passed");
  return failures ? 1 : 0;
}
