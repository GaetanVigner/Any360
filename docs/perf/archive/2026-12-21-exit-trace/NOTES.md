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

## Addition (2026-12-22): DLLs loaded later, and unhandled exceptions

Mirror's Edge on a Radeon (0.1.983) hit a GPU hang, then a TDR (Windows Application log: LiveKernelEvent 141,
VIDEO_ENGINE_TIMEOUT_DETECTED). The process was then gone with no any360_exit.txt, no last line and no Application
Error. The install patched only the modules loaded at that moment. vulkan-1.dll and the GPU's ICD (amdvlk64,
nvoglv64) load later, at device creation, so an ExitProcess or TerminateProcess they called was never seen.

- `LdrRegisterDllNotification` (ntdll): every DLL loaded after the install gets its import table patched as it loads.
- A last-chance unhandled-exception filter, chained to the one it replaces, writes
  "unhandled exception 0x<code> at <module>+0x<offset>" and the last line. C++ exceptions (0xE06D7363) are left to
  the std::terminate handler, which names the exception.

Still invisible from inside the process: a caller of NtTerminateProcess straight from ntdll, __fastfail
(RaiseFailFastException), and a termination from the kernel (the graphics kernel ending a process after repeated
TDRs). In every other case the line's stack names the module that ended the process.

Tests (`sys_exit_trace_tests`, 13 cases): `sys_exit_trace_late.dll`, loaded after the install, calls TerminateProcess(self, 12) and
ExitProcess(13) through its own import table; both lines are written, with the DLL in the stack. A null write gives
"unhandled exception 0xC0000005 at sys_exit_trace_tests.exe+0x...". An uncaught C++ exception still reads
"std::terminate (uncaught boom)".
