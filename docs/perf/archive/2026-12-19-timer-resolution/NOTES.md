# The 1 ms timer resolution while a title's window is minimized

Item from the ReXGlue v0.8 runtime the Simpsons port carried (Windows high-resolution timer and power-throttling
opt-out), checked against Any360 on 2026-12-19.

## What was there

- The runtime raises the timer period to 1 ms through SDL3: `SDL_InitSubSystem` (audio, events, gamepad, video) calls
  `SDL_InitTicks`, whose `SDL_HINT_TIMER_RESOLUTION` callback calls `timeBeginPeriod(1)` by default
  (`thirdparty/sdl3/src/timer/SDL_timer.c`). Any360 itself called it only in the profiler and the hitch tracer.
- Windows 11 drops a process's requested resolution while its windows are minimized, occluded or otherwise
  invisible, unless the process opts out (`PROCESS_POWER_THROTTLING_IGNORE_TIMER_RESOLUTION`). Neither the runtime
  nor Any360 did. A guest `Sleep(1)` / `KeDelayExecutionThread` (any360::sys scheduler: `std::this_thread::sleep_for`)
  and every timed wait on a condition variable then take the default 15.6 ms period.

## Measured (this machine, Windows 11 26300, clang 19 -O2; `probe.cpp`, `probe2.cpp`)

| Case | `sleep_for(1 ms)` | condition variable `wait_for(1 ms)` |
|---|---|---|
| no window, default period | 15.71 ms | 15.58 ms |
| no window, `timeBeginPeriod(1)` | 2.06 ms | 1.73 ms |
| minimized window, `timeBeginPeriod(1)` | 15.56 ms | |
| minimized window, `timeBeginPeriod(1)` + opt-out | 2.02 ms | |

Minimized launches are how measuring runs are made, and a player who minimizes a title keeps its audio running: both
had every 1 ms guest delay stretched to 15.6 ms.

## Change

`any360::sys::KeepTimerResolution()` (`layer/sys/src/timer_resolution.cpp`) opts out and requests 1 ms for the
process's life; `StartSystemFromSettings` calls it and logs what it did. `sys_timer_resolution_tests` minimizes its
only window and checks a 1 ms sleep stays under 6 ms. Costs: no call per frame; the 1 ms period is what SDL already
requested for a visible window.
