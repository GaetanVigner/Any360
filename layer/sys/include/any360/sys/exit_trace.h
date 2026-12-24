#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace any360::sys {

// Every way the process ends from inside leaves a line: the cause, the exit code and a short stack of the thread that
// ended it, appended to `path` and flushed to disk before the process goes on ending, and sent to `log` (the title's
// log, which flushes itself). What it covers once installed:
// - exit, _exit, _Exit, quick_exit and ExitProcess, and TerminateProcess of this process (on Windows, through the
//   import tables of the modules loaded at that moment);
// - std::terminate, and abort (SIGABRT);
// - NoteExit: a cause the caller knows (a guest title's own end: Xam::Stop);
// - the last line, at exit (atexit and at_quick_exit, registered first so they run last, and before ExitProcess,
//   _exit and TerminateProcess): the cause and code recorded before it, or "returned from main or exit not seen" when
//   none was. A return from main is the C runtime's exit with main's value.
// A process killed from outside (another process's TerminateProcess, a driver) leaves no line; its log then ends
// without the last line, which says so.
struct ExitTraceOptions {
  std::string path;                               // empty: no file, only `log`
  std::function<void(const std::string&)> log;    // may be empty
};
void InstallExitTrace(ExitTraceOptions options);

// Writes "exit: <cause>, code <code>" with the caller's stack (the process is about to end).
void NoteExit(const std::string& cause, int64_t code);

// Writes "GPU failure: <what>" with the caller's stack: a lost device or a swapchain the renderer cannot go on with,
// often the last thing before a driver ends the process. The process does not end here.
void NoteGpuFailure(const std::string& what);

// The stack of the calling thread as "module+0xoffset" frames, from its caller, at most `frames`.
std::string ShortStack(int skip, int frames);

}  // namespace any360::sys
