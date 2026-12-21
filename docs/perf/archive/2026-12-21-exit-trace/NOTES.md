# No exit without a trace

Why: two titles ended silently, with no error line, no stderr, no WER event and no dump. Burnout Paradise (0.1.948)
ended after 38 s. GTA IV (0.1.961) ended twice, about 1 s after creating its swapchain, right after another title's
run on the same GPU.

## Change

`any360::sys::InstallExitTrace` (`layer/sys/src/exit_trace.cpp`). `StartSystemFromSettings` calls it for every title.
Each line goes to the title's log (flushed with every spdlog logger) and to `<any360_hitch_trace_folder>/any360_exit.txt`,
by default `logs/any360_exit.txt`. That file is opened, appended, `FlushFileBuffers` and closed for every line, so the
line is on disk before the process goes on ending.

| Path | How it is seen | Line |
|---|---|---|
| `exit`, `_exit`, `_Exit`, `quick_exit` (ucrtbase) | import-table hooks in every module loaded at install | cause, code, stack |
| `ExitProcess` (kernel32) | same | cause, code, stack (one line only after an `exit` with that code) |
| `TerminateProcess` of this process (kernel32, kernelbase) | same | cause, code, stack, then the last line |
| uncaught exception | `std::set_terminate` | `std::terminate (uncaught <what>)` |
| `abort` | `SIGABRT` handler | `abort (SIGABRT)` |
| a guest title's end (`HalReturnToFirmware`, `XamLoaderTerminateTitle`, an unhandled guest exception) | `Xam::Stop` calls `NoteExit` | `guest: <reason>` and the guest code |
| lost device, swapchain failure | the renderer calls `NoteGpuFailure(what)` | `GPU failure: <what>`, stack; no exit |
| return from main | the C runtime's `exit`, with main's value | `exit, code <value>` |
| last line | `atexit` / `at_quick_exit`, registered first so they run last; also written before `ExitProcess`, `_exit` and `TerminateProcess` | `last line, <first cause>, code <code>` |

Stacks are up to 12 frames as `module+0xoffset`, the form `tools/crash_names.ps1` names.

What stays without a line: a kill from outside the process (another process's `TerminateProcess`, a driver or Windows
ending it), and an exit from a module loaded after the install. A log that ends without "exit: last line" is therefore
a kill from outside.

## Test

`sys_exit_trace_tests` runs each path in a child process of itself. It checks the child's exit code and, in the file
once the child is gone, the cause line with its code, a stack with module offsets, and the last line. Ten paths:
exit 7, _exit 8, quick_exit 9, ExitProcess 10, TerminateProcess 11, uncaught exception 3, abort 3, guest stop 0,
GPU failure then exit 0, return 5 from main.

## Cost

Nothing per frame. The install walks the import tables once (every loaded module), and each line opens the file once.
