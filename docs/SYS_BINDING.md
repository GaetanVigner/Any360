# Running a title on any360::sys: the full switch

**What "every system call a title reaches" leaves out** (2026-12-31): the modules not recompiled (Black Ops'
`default_mp.xex`, Far Cry 3's `UplayBrowser.xex`); two Split/Second callers that pass no constant ordinal; and lookups
whose module the code does not give as a constant (Split/Second's ordinals 1 and 5-11, Burnout Paradise's ordinal 1).

The goal (decided 2026-11-02, confirmed 2026-11-05): a recompiled title runs its whole kernel on any360::sys -
threads, objects, memory, files, XAM, audio - with ReXGlue left as the oracle and as the loader. Steps 0 to 10 are done (the
state of each step: [below](#state-of-each-step)); this was the plan to get there, first on Crackdown
(`crackdown-any360-sys`), one subsystem at a time, each tested in game before the next.

## What exists

- **The system calls and variables** (874 native of 2,947 in `db/system_calls.json` on 2026-12-30) in `layer/sys/ppc/exports.cpp` (`kExports`, `kVariables`), every call the
  reference implements, each checked by scenario tests and, where the reference can be compared, by
  `sys_io_tests` / `sys_runtime_tests`.
- **The override mechanism**: the executable defines `__imp__<name>`, which the linker prefers to the runtime
  library's; until Any360 is started it calls the runtime's own export, looked up by name, so one build runs either
  way (`ANY360_REXGLUE_BIND_GRAPHICS`).
- **What ReXGlue still owns when the title starts**: the guest address space and its heaps (the XEX image at
  0x82000000, its system heap, thread stacks), the main thread (its KTHREAD, PCR, TLS), the handles it created while
  loading, the virtual file system (`game:`, the cache partition), the audio system and its XMA decoder.

## The obstacles, and how each is met

1. **Two owners of one handle range.** Both object managers start at 0xF8000000. Any360's will take slots from a
   range of its own (a `SetHandleBase`, for example 0xF8100000 upward) so a handle names its owner; `NtClose`,
   `NtDuplicateObject`, waits and `ObReferenceObjectByHandle` route a handle to whichever manager made it while both
   live. Titles only compare handles with what they were given, so the base needs no other care.
2. **One address space, two allocators.** Any360's `MemoryManager` takes over every allocation call, starting from
   ReXGlue's page map at the switch (the image, the runtime's own blocks, the stacks it made are marked as taken),
   and gives the object manager a kernel heap carved from it. ReXGlue's own later allocations (its internal
   structures) come from its system heap, which Any360 leaves out of its heaps.
3. **The main thread is ReXGlue's.** Its KTHREAD and PCR follow the console's layout, which any360::sys reads through
   r13 already; the scheduler adopts it (a `Scheduler::AdoptCurrentThread`) so suspension, APCs and thread ids work
   for it as for the threads Any360 creates. Guest code runs through a dispatcher the binder provides on top of
   ReXGlue's `FunctionDispatcher` (up to eight arguments, `Dispatcher` in `scheduler.h`).
4. **Files the runtime mounted.** The binder mounts the same host directories on Any360's file system (`game:` on the
   title's files, the cache partition, the content root for saves) before the first file call.
5. **XMA decoding.** any360::sys keeps the XMA contexts; decoding them is an `XmaBackend`'s job, which does not exist
   yet. Until one does, audio stays on ReXGlue (`XAudio*`, `XMA*` keep the runtime's exports) - the one group the
   switch leaves behind on purpose.

## Steps

Each step adds exports to the binder behind a setting of its own (`any360_sys_<group>`, off by default) so a
regression is one switch away from the runtime's behaviour, and ends with an in-game check on Crackdown (title screen,
a save loaded, ten minutes of play) batched into as few launches as possible.

| Step | Groups | What has to be true first |
|---|---|---|
| 0 | the binder: `ANY360_REXGLUE_SYSTEM_EXPORTS(group)` generated from `kExports`, the dispatcher, variable imports through `VariableAddress` | nothing |
| 1 | stateless calls: `Rtl*` strings and time, printf family, crypto, locale, `XGet*` information, `DbgPrint` | step 0 |
| 2 | files: `Nt*File`, `NtQuery*`, the Win32 file calls, symbolic links | the mounts (obstacle 4), the handle routing (obstacle 1) |
| 3 | objects and waits: events, semaphores, mutants, timers, completion ports, `Ob*` | the handle routing |
| 4 | threads: `ExCreateThread`, `Ke*Thread`, TLS, APCs, DPCs, critical sections, spin locks | the adopted main thread and the dispatcher (obstacle 3) |
| 5 | memory: `NtAllocateVirtualMemory`, `Mm*`, pools, encrypted memory, the kernel heap | the page map taken over (obstacle 2) |
| 6 | XAM: users, content (saves), notifications, enumerators, UI, network | steps 2 and 3 |
| 7 | audio: `XAudio*`, `XMA*` | an `XmaBackend` that decodes |

After step 6 every system call but audio is Any360's; after step 7 ReXGlue only loads the image.

## Step 0: done (the binder)

- `layer/host/rexglue/include/any360/host/system.h` and `src/system.cpp`: `SysGroup` (stateless, files, objects,
  threads, memory, xam, input, audio), `EnableSystemGroup`, `CallSystemExport` (Any360's call when the group is on or
  the runtime lacks the export, the runtime's otherwise), `StartSystem` (any360::sys on the runtime's guest memory, a
  kernel heap from its system heap, the dispatcher, the variable imports), `DispatchGuest` (guest code through the
  runtime's function table, up to eight arguments, on a context of its own), `BindVariables` (the executable's
  variable imports rewritten to any360::sys's variables).
- `system_exports.inc`, generated by `tools/gen_host_binding.py` from `exports.cpp` and the database: 508 overrides
  (every call but the video group's and the calls of `unknown_calls.inc` no title imports), each skippable with `ANY360_REXGLUE_SKIP_<name>` where the title hooks the
  call itself.
  `KeTlsGetValue`'s override (`ANY360_REXGLUE_BIND_TLS_GET`) reads the slot itself, with the same body as
  `any360::sys`'s (`any360/sys/threading_inline.h`), while its group is called directly and the scheduler has
  published the TLS bound; a guest DLL module forwards the call to the executable's.
- `display_exports.inc`, generated beside it: the video group's calls the graphics binding
  (`ANY360_REXGLUE_GRAPHICS_EXPORTS`, VdSwap) does not take (the display mode, the EDRAM training, VdPersistDisplay,
  the display hardware), opt-in (a title includes it after `system.h`), each skippable the same way, Any360's only
  while the graphics are bound (`CallDisplayExport`). `StartGraphics` sets the mode they report to the window's
  (`ApplyDisplayMode`). `tools/test_export_bindings.py` checks that every export is bound by one list a title
  includes, or excepted with its reason.
- `host_system_tests` (in `layer/sys/test.ps1`): every override linked into a "title" inside the runtime; groups off
  reach the runtime's exports, on reach any360::sys's (calls whose answers differ on the two sides); the dispatcher
  runs guest code with eight arguments.

## Step 1: done (the stateless calls in Crackdown)

Crackdown's branch `any360-sys-test` (`src/any360_system.cpp`) takes every override, starts the system binding in
`OnPostSetup` and switches the groups the `any360_sys_groups` setting names (`any360_sys_trace` logs the first call
of each call that goes to any360::sys). With `stateless` and Any360's GPU it ran four minutes of play with no crash
(2026-11-05); Crackdown makes 16 stateless calls (`RtlImageXexHeaderField`, `ExGetXConfigSetting`, the printf
family, `XeCryptSha`, `XeKeysConsolePrivateKeySign`, the time and string conversions...).

What the game found that the tests could not:

- The import table is read-only once the image is loaded: `BindVariables` makes the page writable for the store.
- The title's settings (module handle, XEX header, title id, module name) must come from the loaded module:
  `StartSystem` fills them, or `XexExecutableModuleHandle` and `RtlImageXexHeaderField`'s callers read nothing.
- A variable belongs to the group whose calls read it: bound with every variable, the object types no longer matched
  the runtime's `ObReferenceObjectByHandle` and the title read through a null object. `BindVariables` (called after
  `EnableSystemGroup`) now binds only the variables of the groups switched (`VariableGroup`).

## Step 2: done (the files in Crackdown)

The runtime and any360::sys now both hold handles and paths, so the overrides that take one route by owner instead of
by group (`gen_host_binding.py`: `HANDLE_ROUTES`, `PATH_ROUTES`, `BOTH_ROUTES`):

- A handle goes back to the manager that made it: any360::sys's start at `SystemOptions::handle_base` (0xF8100000,
  `ObjectManager::SetHandleBase`, `OwnsHandle`), the runtime's below. `NtClose`, `NtReadFile`, the waits and the other
  56 calls that take a handle follow it whatever the groups say.
- A path goes to any360::sys when its files are on and its file system knows the device (`FileSystem::Knows`,
  `KnowsAttributes`): `StartSystem` mounts `SystemOptions::mounts` as the runtime does (Crackdown: `game:` and `d:` on
  the title's files, `\Device\cache0` on the cache partition). Devices the title or the runtime add on their own
  (Crackdown's button glyphs) stay the runtime's.
- `ObCreateSymbolicLink` and `ObDeleteSymbolicLink` run on both sides, so a link the title makes resolves on either.

With `stateless,files` and Any360's GPU Crackdown reaches play at 240-280 FPS (2026-11-05); its file calls are
`NtCreateFile`, `NtOpenFile`, `NtReadFile`, `NtWriteFile`, `NtQueryInformationFile`, `NtSetInformationFile`,
`NtQueryFullAttributesFile`, `NtQueryDirectoryFile`, `StfsCreateDevice`, `StfsControlDevice`,
`IoDismountVolumeByFileHandle` and the symbolic links.

What the game found that the tests could not:

- A file read's event is the runtime's while the objects are: the read failed with `STATUS_INVALID_HANDLE` and the
  title waited for ever. `ObjectManager::SetForeignHandles` lets `NtSetEvent` (and the files' event checks,
  `EventHandleValid`) reach the other kernel's events for handles outside any360::sys's range.
- On Windows the runtime maps guest addresses from 0xE0000000 up 0x1000 bytes further on the host (64 KB mapping
  granularity, `PhysicalHostOffset`), and the title's code adds the same. `Guest` did not: reads into physical memory
  landed 4 KB off and the title parsed garbage. `Guest::host` now adds `g_physical_host_offset`, which `StartSystem`
  takes from the runtime's 0xE0000000 heap.
- Finding those took a trace of every call: `SystemOptions::trace_every_call` (Crackdown: `any360_sys_trace_all`)
  logs each call that goes to any360::sys with eight arguments, its result and, for a path call, the path.
- Crackdown reads a file one byte at a time before its title screen, 22,300 bytes, and asks for the file's size
  before each (2026-11-10, found with the same trace). The file layer opened the host file for every read and asked
  the host for the file's times and size at every query: 25 seconds of the title's start (32 seconds to its title
  screen, 6 with the runtime's files). A handle now keeps its host file open for its reads
  (`FileSystem::HostFile`, the host's own handle, let go when the file layer itself renames, removes, resizes or
  creates a file) and the host is asked for a file's times and size in one question instead of three: 3 seconds to
  the title screen. The handles together keep 256 host files at most, the one read longest ago giving its own up.
  `any360_sys_keep_files=false` opens the host file at every read, as before.
- That change broke The Simpsons Game for a night (2026-11-10 to 11): a level read without end, or started and
  crashed on a character that was not there. A read through the kept file goes from the host's kernel straight
  into guest memory, and the kernel does not write to pages a renderer has made read-only to see the title write
  them again (the title's own writes go through the renderer's fault handler; the kernel's fail). The title loads a
  level into memory its menus drew from: every read of the level gave 0 bytes and no error. `FileSystem::ReadHost`
  now reads what the kernel would not write into memory of its own and copies it from there
  (`sys_object_tests`: a read across a watched page, with `tests/watched_memory.cpp`). What was tried and was not
  the cause: the host's answers about a file kept for 50 ms (taken out all the same: nothing a handle says of a
  file may differ from what a path says), and the 512 streams the C library lets a process hold (the handles are
  the host's own now; the title holds a few files at once).
- What found it, and stays: `any360_sys_log_files` (every open, close and read that gives fewer bytes than asked,
  by guest path: the reads of 0 bytes were plain in it); the crash report now lists where every other thread is,
  one line a thread (they were all waiting: no race, the data was missing); `tools/crash_names.ps1` (a report's
  addresses by name, from the PDB), `tools/thread_stacks.ps1` (where the threads of a running title are: the
  thread that read without end) and `tools/guest_memory.ps1` (what a guest address holds in the running title:
  the names the crashing function compared were the characters' and their bones'), none needing a debugger.
- The Simpsons Game opens a file on one thread, opens it again on a second and reads it on a third within the same
  millisecond of its start (same trace). The table of open files had no lock: a look-up could walk it while another
  thread inserted. It has one now (`open_mutex_`: look-ups, insertions, removals, walks; never held across a call
  into the object manager). One start of that title in eight stayed black before the lock and none of the 28 after
  it; that the lock is what cured it is likely, not proven.

Still the runtime's while only the files are switched: an I/O APC (queued on any360::sys's scheduler, which runs no
runtime thread) and a completion port the runtime made; Crackdown uses neither.

## Step 3: done (the objects in Crackdown)

With `stateless,files,objects` Crackdown loads and plays (2026-11-05, no hang in four minutes, the same frame rate as
with the files alone);
its object calls are the events (`Nt*Event`, `Ke*Event`), semaphores, mutants, `NtDuplicateObject`, `NtClose`,
`ObDereferenceObject` and the single and multiple waits.

What the game found that the tests could not:

- The dispatcher was not thread-safe: a `ReleaseSemaphore` and a wait taking the count on two threads each read the
  count and wrote it back, so a release could be lost and a loading worker waited for ever (an intermittent hang in
  the loading screen). The handle table had the same flaw (two threads creating events could get one slot, and a
  growing table moved the entries `Find` had handed out). `ObjectManager` now keeps a dispatcher lock, as the kernel
  does, for signal states, timers and the waits' tests, and the handle table (a deque) under `lifetime_mutex_`.
  The waits sleep on a condition the routines signal instead of spinning, and look again now and then for states
  written elsewhere (the title's inline `stw 0,4(r3)` resets, the other kernel). `sys_object_tests` has a
  four-producer, four-consumer test.
- That look was every millisecond: every thread that waited woke a thousand times a second, 7,000 to 10,000
  wake-ups a second in a title's menus (2026-11-11, found with `tools/cpu_profile.ps1`). A wait now sleeps until
  what ends it: a signal through the layer's routines, the earliest timer's due time (it makes the timer fire, for
  its waits and its APC), an APC queued to its thread (`AlertThread`), its time-out; arming a timer wakes the
  waits that already sleep on it. The look stays as a net for a signal state written straight into guest memory,
  16 ms apart by default (`any360_sys_wait_look_ms`, `any360_sys_wait_first_look_ms`; 1 and 1 give the old
  behaviour). The log counts every ten seconds how the waits ended: in the menus of the three titles and in play
  (a level of The Simpsons Game, Crackdown's city, Test Drive Unlimited driving), none ended by looking. Wake-ups
  to look: 7,100 to 9,800 a second before, 1,450 to 1,900 after, which is about the signals themselves. Processors
  used in the menus, old against new: Crackdown 0.37 -> 0.30 (0.39 -> 0.32 in another pair of runs), Test Drive
  Unlimited 1.58 -> 1.35 (not the same screen in both), The Simpsons Game 0.97 -> 0.98 (1.18 -> 1.06 in another
  pair): a real gain in Crackdown, inside what two runs differ by in The Simpsons Game. Frame rates the same.
- Zero delays (Sleep(0), a title's spin loops, millions a second) take no lock and read no clock unless they must:
  the suspension looked up only when the thread's suspend count is set, the APC queue's lock only when an APC is
  queued, the stack monitor at every 64th (214-223 -> 190-198 ns a call against a host yield's 174-198 ns). A frame
  limiter's Sleep(0) loop is paced (`any360/sys/spin_pacer.h`, `--any360_sys_spin_pacing`, on by default): once its
  waits end at a steady cadence it sleeps on a high-resolution timer until a margin before the predicted end, then
  yields; threads without a cadence and alertable zero delays only yield. Each place of the title a thread waits at (the
  call's return address and the two above it on the stack) is paced on its own. Mirror's Edge at its 62 FPS cap, 12
  alternating launches: 1.60 -> 1.525 cores, frame times and lows the same (2026-11-23,
  `docs/perf/archive/2026-11-23-spin-pacing/`). The log names each thread that spends more than a tenth of a second
  in zero delays (start address, calls, longest run): in Mirror's Edge, Unreal Engine 3's render thread polling its
  command queue (74% of a processor). `--any360_sys_idle_backoff` (on by default since a played-route A/B: 1.575 -> 1.37 cores, lows the same) sleeps such waits without cadence
  in 0.5-1 ms slices once they pass 2 ms; a wider prediction of roughly periodic waits was rejected for its 1% low
  (2026-11-24, `docs/perf/archive/2026-11-24-idle-backoff/`).
  `NtYieldExecution` (XAPI `SwitchToThread`, a lock's spin) goes through the same pacer
  (`--any360_sys_yield_pacing`, on by default since 2026-12-22); without it, a host yield. Fable II's Bowerstone walk:
  the dev PC 239% -> 163% of a core with the same frame rate and lows; 2 cores and the Radeon, FPS and lows +5-8% and
  180% -> 136% (`docs/perf/archive/2026-12-22-yield-pacing/`).
  `--any360_sys_hires_sleep` (off by default) sleeps delays and object waits with a time-out on a high-resolution
  waitable timer, one a thread: on Windows a 1 ms sleep ends near 1.5 ms instead of 2, never before its time
  (`docs/perf/archive/2027-01-01-sys-sleep-hires/`). On Linux it changes nothing. How the console rounds a delay is
  unknown.
- Waking every wait on each signal (one condition for all) cost 17-22% of the frame rate: a dozen of the title's
  threads woke and queued on the lock for each event. A wait now sleeps on its thread's own condition, listed under
  the objects it waits on, and a signal wakes only those. Same city route, files only against files and objects:
  262 and 270 FPS (2026-11-05).
- The object type variables (`ExEventObjectType`...) stay the runtime's: a title only hands them back to
  `ObReferenceObjectByHandle` and its kin, which any360::sys ignores and the runtime checks for the handles it keeps.
- A redirection the title sets up on the runtime's VFS (Crackdown's HD button glyphs over `game:\Local\<language>`)
  needs the same mount on any360::sys's file system once the files are switched, and `FileSystem::Canonical` joined
  `game:\Local` into a double separator, which hid a mount over a folder of a device.
- `trace_every_call` reports, besides any360::sys's calls, each runtime call handed one of any360::sys's handles, and
  the start of every wait (a wait that never returns shows).

## Step 4: done (the threads in Crackdown)

With `stateless,files,objects,threads` Crackdown loads and plays (2026-11-05, 270-291 FPS on the city route at
~2,250 draws, as with the objects alone); its 29 thread calls include `ExCreateThread`, the TLS, critical sections,
spin locks and IRQL, `KeDelayExecutionThread`, affinity and priority, `ExTerminateThread`.

What the game found that the tests could not:

- The runtime answers its calls only on its own threads: the first `XMsgInProcessCall` (XAM, still the runtime's)
  from a thread any360::sys made read a null current thread. `Scheduler::SetThreadRunner` lets a binder say how the
  host threads that run guest code run it; the ReXGlue binder runs each of them (the threads, the DPC worker) inside an
  `XHostThread`, so the runtime sees a thread of its own while the guest code keeps any360::sys's KTHREAD and PCR.
  `host_system_tests` checks it. The main thread and the threads made before the switch stay the runtime's; nothing in
  Crackdown needed any360::sys to adopt them.

## Step 5: done (the memory in Crackdown)

With `stateless,files,objects,threads,memory` Crackdown loads and plays (2026-11-05). On the city route at 2,000-2,600
draws, the same route driven twice: 259 FPS with the memory group, the level of steps 3 and 4 (the run without it, 215,
shared the machine with a build): the shared allocator costs nothing measurable. Its memory calls: `NtAllocateVirtualMemory`,
`NtFreeVirtualMemory`, `NtQueryVirtualMemory`, `MmAllocatePhysicalMemoryEx`, `MmFreePhysicalMemory`,
`MmGetPhysicalAddress`, `Mm{Query,Set}AddressProtect`, `MmQueryStatistics`, `XamAlloc`, `XamFree`.

One guest address space, two allocators: the runtime goes on allocating its own structures (its system heap, the
stacks of the `XHostThread`s, XAM's and audio's buffers). `MemoryManager::SetSharedOwner` gives the memory manager the
other allocator: every range it hands out is claimed there first (the ReXGlue binder commits it read-write in the
runtime's heap, which keeps the host pages accessible) and released there with it; a refused claim makes the binder
mark what the runtime holds (`MarkForeign`, from `QueryRegionInfo`) and the search moves on. `StartSystem` imports the
runtime's whole page map first. This also covers any360::sys's own allocations (pools, strings) while the memory
group is still the runtime's. `host_system_tests` checks both directions.

What the game found that the tests could not:

- The memory manager had no lock (as the dispatcher before step 3): it has one now.
- A thread with no handle left frees itself as it ends; since step 4 it runs on an `XHostThread`, not on the
  `std::thread` the scheduler keeps, so `OnFree` took it for another thread and joined the thread waiting for it,
  holding the objects' lock: the loading screen hung. The scheduler records the thread that really runs `Run`.

## Step 6: done (XAM in Crackdown)

With `stateless,files,objects,threads,memory,xam` Crackdown loads the save the runtime wrote, keeps its options and
saves (2026-11-05). Its XAM calls: the messages and notifications, `XamTaskSchedule`, the network startup, the user
(`XamUserGetSigninState`, `GetName`, `GetXUID`, `Read/WriteProfileSettings`, the achievement enumerator), the content
(`XamShowDeviceSelectorUI`, `XamContentCreateEnumerator`, `XamEnumerate`, `XamContentCreateEx`, `XamContentClose`).

Either side reads what the other wrote: `SystemOptions::user_data_root` (the runtime's user data folder) gives
any360::sys's XAM the runtime's signed-in profile (its XUID and name) and its layout: content packages under
`<root>/<XUID>/<title id>/<type>/<name>`, each with its XCONTENT_DATA in `Headers/<type>/<name>.header` (the display name
the title gave), binary profile settings (a title's options) as `<root>/<title id>/profile/<profile>/<setting id>`.
`XamEnumerate` now goes by handle (an enumerator the runtime made stays the runtime's).

What the game found that the tests could not (the save was "corrupt" until the last):

- A profile setting written shorter than its maximum reads back with the length written, not the maximum.
- Through an overlapped structure with no disposition pointer, `XamContentCreateEx`'s disposition is the length.
- A file's allocation size is its size rounded to a 512-byte sector (not 16 KB), and its four times are the host's
  (creation, last access, last write).
- The one that mattered: a file opened without `FILE_SYNCHRONOUS_IO_*` (kernel32's `FILE_FLAG_OVERLAPPED`) answers
  `NtReadFile` / `NtWriteFile` with `STATUS_PENDING`, the transfer done and its I/O status block holding the success, as
  the reference does. Answered `STATUS_SUCCESS`, kernel32's `ReadFile` returns TRUE, and Crackdown's save loader then
  meets an overlapped structure whose length has been cleared: `GetOverlappedResult` reads 0 bytes, the save is
  "corrupt". The completion APC and port packet carry the I/O status block's success.
- Found by bisecting: `SystemOptions::runtime_calls` leaves named calls to the runtime though their group is on (the
  calls sharing their state with them must go along), and `trace_groups` narrows `trace_every_call` to some groups so a
  long run's log keeps the calls looked into.

## Step 7: done (audio in Crackdown)

With every group on any360::sys (`stateless,files,objects,threads,memory,xam,audio`) Crackdown plays with its sound
(2026-11-05): ReXGlue loads the image and answers nothing but the graphics and input the other bindings keep. Its audio
calls: `XAudioRegisterRenderDriverClient`, `XAudioGetVoiceCategoryVolumeChangeMask`, `XAudioSubmitRenderDriverFrame`,
`XMACreateContext`, `XMAReleaseContext`.

- **The decoder is any360::sys's** (`any360_sys_xma`, `xma.h`): an `XmaBackend` running the XMA hardware's context
  machinery (packets, frames spanning packets, loops, the output ring the title reads), ported from Xenia's XmaContext
  (BSD), each frame decoded by FFmpeg's xmaframes decoder - Any360's own build of the ReXGlue SDK's FFmpeg
  (`layer/sys/third_party/ffmpeg`, with its x86 assembly; every title links it, never an SDK's own copy). A separate
  target, so the core needs no FFmpeg.
  `xma_tests` checks the machinery; decoding itself is checked in game (no stream ships with the repository).
- **The XMA registers are any360::sys's**: XAudio2 (linked into the title) drives the hardware directly at 0x7FEA0000,
  not through the `XMA*` calls: the context array's address, the kick, lock and clear registers.
  `AudioKernel::XmaReadRegister` / `XmaWriteRegister` model them; the ReXGlue binder points the runtime's MMIO range
  there (`LookupVirtualMappedRange`). The contexts live in the 64 KB-page view, where a physical address is the virtual
  one's low bits.
- **The output**: `StartAudio` (the binder, `ANY360_REXGLUE_AUDIO`) gives the audio kernel an SDL3 sink (5.1 floats to
  the default device, its queue pacing the clients) and pumps the clients' callbacks on a guest thread.

What the game found that the tests could not:

- A thread gets its hardware thread at creation, as the reference: the processor mask in the creation flags' top byte,
  else the next of the six in turn, in its KTHREAD and PCR. any360::sys left every thread on processor 0: XAudio's two
  mix workers, meeting by processor number, waited for each other for ever and no frame was ever mixed.

## Step 8: done (input in Crackdown)

With all eight groups on any360::sys Crackdown plays on a gamepad (2026-11-06; keyboard and mouse not checked). Its
input calls: `XamInputGetState`, `XamInputGetCapabilities`, `XamInputGetKeystrokeEx`, `XamInputSetState`.

- any360::sys answers as XInput does: a state's packet number moves only when the state changes; keystrokes are made
  from the state's transitions (buttons, triggers, the sticks' eight directions) with the console's repeat, user 0xFF
  taking the first user with one. `sys_object_tests` checks both.
- Every change reaches the title, at any frame rate: an input queue sampled on its own thread (step 10).
- The source is the host's: the ReXGlue binder fills `XamHost` (connected, state, vibration) from the runtime's input
  system, so every driver it has (SDL, XInput, a title's own keyboard and mouse driver) still feeds the title. Any360's
  own platform layer replaces it at step 14.

## Step 9: done (no call reaches the runtime in Crackdown)

With all eight groups on, Crackdown makes no system call the runtime answers (2026-11-06: loading a save, playing,
saving, sound, gamepad and vibration). `trace_calls` now also reports the first time each call goes to the runtime and
why (its group off, a handle the runtime made, a path any360::sys did not answer); the run that started this step
listed ~2,900 such calls, all files:

- **Every path is any360::sys's** once the files group is on: it mounts what the runtime mounts and answers a device
  nobody mounted (Crackdown's Lua probes its search path with relative names; the cache code tries a `cache:` link
  before creating it) as the console would, with NT's statuses. Only a path relative to a directory the runtime
  opened would still be the runtime's; symbolic links are made on any360::sys's side alone.
- **The raw hard drive devices** (`\Device\Harddisk0\Partition0`, `Cache0`, `Cache1`), which titles' cache code
  opens, queries and formats: `FileSystem::MountNull` answers Partition0 as the reference does (opens, reads and
  writes succeed and move nothing). With a user data folder, `Cache0` and `Cache1` are the title's own 2 GB volumes
  (`FileSystem::MountVolume`, `<user data>/<title id>/cache/Cache<n>`): the utility drive's format (a FATX header
  written at offset 0) empties the folder and sets the cluster size `NtQueryVolumeInformationFile` reports, the
  header kept beside the folder; files under the device live in the folder across launches. Before, the size query
  answered 32 sectors a cluster whatever the format, so XMountUtilityDriveEx with 0x2000-byte clusters (Grand Theft
  Auto IV) failed with STATUS_UNRECOGNIZED_VOLUME and `cache:` never existed. The ReXGlue binder mounts them.
- **Profile defaults**: the integer settings a new profile holds (vibration on, voice volume, auto aim, the gamer
  card's) answer the console's default until a title writes them. Without them Crackdown read vibration as off.

What stays the runtime's: the host (it loads the image, runs the threads inside `XHostThread`s, owns the window),
which step 13 replaces; the routing by handle owner stays as the fallback for a title that keeps runtime-made objects.

## Step 10: done (The Simpsons Game on the full binding)

The Simpsons Game runs with all eight groups on any360::sys (2026-11-06): menus at 30 FPS and levels at 60 as the
reference (also upscaled 2x with MSAA 4x on any360::gfx), sound, gamepad, saves, levels played through, no call reaching
the runtime, a clean exit. The second title needed no title-specific code in Any360; what it found was Any360's:

- **The binding is Any360's to set up** (`any360/host/settings.h`): the any360_sys_* settings, the mounts a console
  title expects, the audio hardware, a crash report for titles without their own, the stop at shutdown. A title's
  whole system binding is one file including `system_exports.inc` and one call (`StartSystemFromSettings`), plus
  `StopSystemFromSettings` when it exits through the runtime's shutdown. Crackdown moved onto it.
- **A commit zeroed pages already committed**: `NtAllocateVirtualMemory(MEM_COMMIT)` over a range whose first page was
  new cleared the whole range, wiping a heap's live blocks (the game's allocator then followed a null free-list link).
  Only the pages a commit makes new are zeroed now.
- **XMA decoding is synchronous with the kick**: Simpsons drives the `XMA*` calls and takes `XMAEnableContext`'s
  return as its output being ready; a background decode could write into buffers it had reused. No thread decodes
  behind the title any more.
- **Shutdown**: the audio pump and the decoder stop first, then the title's threads park in their next system call
  or wait (`BeginShutdown`) instead of touching the guest memory the runtime frees. The runtime then waits up to 10 s
  for those threads before exiting (to improve).
- The in-tree SDK's FFmpeg targets (`libavcodec`, `libavutil`) build the XMA decoder when the SDK is built with the title.

Seen above 60 FPS (`frame_rate=0`): short button presses could be missed, as without Any360. A console title polls
its pad at most once per vertical blank; unlocked, it may poll faster than its logic steps (Simpsons steps its physics
at 60 Hz), and a change only one poll saw fell between two steps. Any360 answers it for every title behind the
console's own calls, with nothing for a title to call or hook (`any360/sys/input.h`, `InputQueue`):

- The controllers are sampled on a thread of their own (1 kHz, `any360_input_sample_us`). Every change of a button,
  and of a trigger past its threshold (with hysteresis), is queued. The sticks queue nothing and are always presented
  live: queued as directions they filled the queue while a camera moved, and held buttons and released sticks back
  behind it (seen in Simpsons).
- `XamInputGetState` takes the queue one step at a time, steps at least one console frame apart
  (`any360_input_step_us`, 16683): a step takes the queued changes in order as long as no input changes twice, so
  inputs pressed together arrive together and a double tap arrives as two presses, one console frame each. Every
  change stays visible for at least one console frame, as on the console, whatever the title's frame rate.
- Keystrokes (`XamInputGetKeystroke*`) are made from every sampled change, not from the polls.
- `sys_object_tests` plays a burst of changes in one frame (RB, X, Y, RB released and pressed again, a double tap on
  X) through the steps, and the sticks staying live while buttons wait.

One player (2026-12-25): `--any360_input_one_player=on` gives every controller and the keyboard to the first player, `off`
one controller a player, empty the title's choice (`SetDefaultOnePlayer`): docs/GLYPHS.md, "Several players".

Frame rate limit (2026-12-26): `--any360_frame_rate=<frames a second>`, `0` for no limit, `-1` (default) for the title's
own rate, one setting for every title. Any360 cannot lift a limit a title keeps in its own code: the port does, in its
frame wait.

- Once the title runs at the right speed at any rate, the port calls `SetDefaultFrameRate(<the title's original rate>)`
  before `StartSystemFromSettings`, lets its device present without the vertical blank, and calls `WaitForFrame()` once
  a frame after its present: it keeps to `FrameRate()`, and a late frame or no limit waits for nothing.
- A title that cannot present without waiting for the vertical blank: `SetDefaultFrameRate(<its rate>, <blanks a
  frame>)` before `StartGraphics`, nothing else to wire. It costs frames below the limit, as a frame that misses its
  blank waits for a later one (Fable II, drawing 40 frames a second: 24 with a limit of 60). The player's rate then
  sets the blanks' rate (`0`: 1000 frames a second); `--any360_gpu_vblank_hz` goes over it. Only when neither the
  game's speed nor its videos count the blanks (`SetVblankHz(60)` while a video plays, `SetVblankHz(0)` after).
- A port with an older setting of its own passes that setting's value to `SetDefaultFrameRate`: the old name then still
  works, and `any360_frame_rate` goes over it.
- The log gives the limit in force, or says that the setting changes nothing in a title that declares none.
- The launcher's catalog entry of such a title lists the feature `frameRate`; without it the launcher greys the choice out.
- A shown window with vsync is still held to the display's rate.

Game speed (2026-12-26): a title whose simulation runs in fixed steps keeps to real time at any frame rate. Below its
rate the next frame runs the steps it is behind, with no slow motion and no interpolation.

- The port keeps one `any360::sys::FixedSteps steps(<the title's steps a second>)` for its simulation (59.94: `steps(60000, 1001)`), calls
  `StepsDue(steps)` once a frame and runs the title's step that many times (0 above the rate: the image is drawn again).
- Only a stall over the cap (`FixedSteps`' second argument, 250 ms) drops game time, and the log says how much. Ordinary
  slow frames never do.
- `steps.Restart()` when a load, a pause or a video ends: that time is not the game's.
- A step reads its input and plays its sounds once, as on the console: what the title does once an image stays out of it.
- A step must cost less than its own length: a simulation slower than real time cannot catch up, and drops time at
  every frame. `steps.totals()` counts the steps caught up, the stalls and the steps dropped.
- `WaitForFrame` spaces the images only: it changes nothing in the game's time.

Recorded runs (2026-11-24), for A/B measures on a player's route without the player: `--any360_input_record=<file>`
records the first controller as the title receives it (buttons, triggers, sticks: every change the 1 kHz sampler
sees, the bindings applied) from `--any360_input_record_from` seconds after the start, for
`--any360_input_record_seconds` (0: until the title ends; a neutral state closes a timed one), written every half
second so that a run stopped abruptly keeps it. `--any360_input_replay=<file>` plays it back on the first controller
from the same second on, through the same queue as a player's (keystrokes included), the controller itself left out.
Both count from the input script's clock: the same `--any360_input_script` takes the title to the same point (a menu
into a level), then the route starts. A title is not deterministic to the frame (loading times, physics): a long route
may drift from the recording, so a measure is best taken over its first minute or so.
`--any360_input_frame_cap_ms=<ms>` (2026-12-03; the input script too since 2026-12-22) runs the input script, the
replay and the recording on the title's presented frames
instead of the wall clock (`InputClock`): each frame counts its time up to the cap, and time with no frame counts at
most the cap, so a slow machine, a pipeline warm-up or a stall in the menus delays the presses with the title instead
of sending them before it is ready. Mirror's Edge's route2 on the Radeon with cores 8-13 (menus at ~8-20 FPS): with
the wall clock 1 launch of 6 left the main menu; with a 50 ms cap no launch stayed in the main menu (4 of 6 reached
the level; one hung at the start logos, one crashed after a 28 s stall at the title screen). Checked in Mirror's Edge: a run
recorded from the launch (menus, level selection, the level), played back with no player, reaches the same place 157 s
in, the camera a few degrees apart (`docs/perf/archive/2026-11-24-input-recording/`). The text format and its tests:
`any360/sys/input.h` (`InputRecording`), `sys_object_tests` (a recording's text, a recording made from the host's
controller through the sampling thread and played back through `XamInputGetState`).
`--any360_input_frame_step_ms=<ms>` (2026-12-23) goes further: every presented frame advances that clock by exactly
this much and the time between frames by nothing, so a press falls on the same presented frame at any speed (an
uncapped A/B whose two sides differ in frame time). It holds the menus and scripted waits together; a title that moves
its world by real time still covers a different distance a frame, so its gameplay can drift. A recording must be made
and replayed with the same step.

## Mirror's Edge in the database (2026-11-21)

The sixth title (its own checkout, MirrorsEdgeRewrite; not published yet) boots on the full binding there. Its
imports are now in the database (titles/mirrorsedge/pipeline.json, docs/coverage/mirrorsedge.json and its
inventory, 53,832 functions): 275 calls, every one native; two only it imports (`InterlockedFlushSList`,
`InterlockedPopEntrySList`), native already. The known titles now import 381 distinct calls, and none of the ones
Any360 leaves to the reference (docs/SYS_STUBS.md, which now says so).

## Call of Duty: Black Ops on the full binding (2026-11-11)

The fifth title, the first ported on Any360 from its first day (GaetanVigner/CoDBoRewrite), runs with all eight
groups on any360::sys and its draws on any360::gfx, no call reaching the runtime: its first minute and a half, 1,700
to 1,800 draws a frame at 60 FPS. Nothing in Any360 is written for it; what it needed and found is Any360's:

- **Four calls only it imports** (all stubs in the reference): `XCustomSetAction`, `XCustomGetLastActionPress`,
  `XamShowMarketplaceDownloadItemsUI` (the game waits for its overlapped), `NetDll_XnpLogonGetStatus`.
- **Title threads are of the title process, type 1** (they were 2, the system's): the game asks
  `KeGetCurrentProcessType` which D3D device to use, and the system's was never created.
- **An audio callback gets the address of a word holding its argument**, as the reference passes it; the game's
  callback loads its object from there.
- **XamEnumerate, XamContentCreate and XamUserAreUsersFriends write the extended error as an HRESULT**
  (0x80070012, not 0x12): the game read an empty content enumeration's raw code as content that had changed.
- **A network**: Call of Duty runs a local server over sockets even in solo play, and stopped on "Unable to find an
  XNADDR" with the console offline. `any360::sys` now has the console's sockets on the host's (`Network`, net.h;
  `host_sockets.cpp` holds the platform's API): `loopback` by default, the console alone at 127.0.0.1 (a socket bound
  to any address is bound there, a broadcast comes back to it, nothing leaves the machine and no firewall asks), or
  `off` (`any360_sys_network=off`: no connection, as before). `sys_net_tests` runs UDP, VDP, broadcast, TCP, `select`,
  the options and the Winsock errors over real loopback sockets.

Since 2026-11-12 the full binding is Call of Duty's default: `SetDefaultSystemGroups("all")` (the groups a title
switches when `any360_sys_groups` is left empty; `all` and `none` are values of the setting for every title) and
`any360_gpu` on, `--any360_sys_groups=none --any360_gpu=false` for the runtime. Checked 10 minutes in a level with
no GPU reset once the translator's forward jumps were fixed (docs/GFX.md, "Lost devices").

How the game's own messages were read: the port logs its fatal errors (`src/error_log.cpp` wraps the routine every
fatal error goes through), and each group was tried alone first. Single groups mislead here: a group alone needs the
others' objects (an event the runtime made, an APC on a thread it does not run), so a file read never completes and
a callback waits on the wrong object; the full binding, network on the runtime first, then on Any360, is what found
the problems above.

## Step 12: the reference stubs sorted (started)

The 2,290 functions the reference stubs and Any360 does not answer itself (no known title imports any of them) are
sorted by `tools/sys_stub_sort.py` into [SYS_STUBS.md](SYS_STUBS.md) and `db/sys_stub_sort.json`, with Xenia Canary's
kernel sources as the evidence, read for its export declarations only: 122 to implement (Xenia implements them: titles
it runs call them and they do work), 114 answered as stubs (Xenia stubs them too, or marks them doubtful), 255 debug
only (xbdm, which a retail console does not load) and 1,799 never seen (no title Xenia runs is known to call them; the
first call logs). Nothing changed in behaviour. Each one implemented next gets a stated source for its answer (Xenia's
code, the XDK's documentation, a standard's test vectors) and scenario tests; the in-game check and measure of the
native-function rule wait for a title that calls it. One difference already found: Xenia truncates an HMAC-SHA key
longer than 64 bytes (`XeCryptHmacShaInit`, as the console), where `XeCryptHmacSha` here hashes it first.

First batch, the cryptography Xenia implements (13 calls, `crypt.h`): `XeCryptMd5` and `XeCryptSha256` in one call,
streamed MD5 (`XeCryptMd5Init` / `Update` / `Final` on the 0x54-byte state, the digest left in its words),
`XeCryptHmacMd5`, streamed HMAC-SHA-1 (`XeCryptHmacShaInit` / `Update` / `Final` on the 0xB0-byte state, a key over
64 bytes cut as the console does) and `XeCryptHmacShaVerify`, single DES (`XeCryptDesKey` / `Ecb` / `Cbc`, one third
of the triple-DES state). The states and answers follow Xenia's xboxkrnl_crypt.cc; `sys_object_tests` checks the
results against the standards' test vectors (RFC 1321, FIPS 180-4, RFC 2202, FIPS 81), in one call and streamed in
uneven pieces. Left out until a source confirms its state's size: streamed SHA-512 (Xenia marks its layout
unconfirmed, and a title reserving a smaller state on its stack would be overwritten). HMAC-MD5's cut of a long key is
Xenia's assumption, not checked on a console.

Second batch, xam.xex's Win32 forms (14 calls, `win32.h`): `Sleep`, `SleepEx`, `WaitForSingleObject(Ex)`,
`CreateThread`, `ResumeThread`, `ExitThread`, `GetCurrentThreadId`, `GetLastError`, `GetModuleHandleA`, `GetTickCount`,
`QueryPerformanceFrequency`, `GetSystemTimeAsFileTime`, `lstrlenW`. None recodes what exists: each is a form over a
call any360::sys already answers (`KeDelayExecutionThread` and `NtWaitForSingleObjectEx` with their APC handling,
`ExCreateThread`, the scheduler's resume and terminate, `XexGetModuleHandle`, `KeQueryPerformanceFrequency`,
`KeQuerySystemTime`, `KeTimeStampBundle`'s tick count, `RtlNtStatusToDosError`); only Win32's own part is new: the
last error in the KTHREAD (+0x160, the thread id at +0x14C, as Xenia lays it out), the millisecond timeouts (INFINITE
as Xenia passes it) and WaitForSingleObjectEx's results as Microsoft documents them (Xenia's returns WAIT_FAILED in
every case, a shortcut its source marks). `lstrlenW` counts big-endian UTF-16 characters on the host's own scan of
16-bit units (Windows' `wcslen`, the C++ library's elsewhere: a zero unit is zero in either byte order), after an
inline look at the first eight. `sys_object_tests` checks the Win32 part; the kernel calls under it keep their own
tests.

Third batch, xam.xex's information calls (19, `info.h`, `xam.h`, `win32.h`): the language (`XamGetLanguage`, with
Xenia's region rule) and its locale fallback names and typefaces, the online language, country and country features,
the title-id classes (system, system experience, original Xbox, the dashboard), the cached title name (the host's
`TitleSettings::title_name`), the dashboard's application info, context and backstack, the audio flags, an
XOVERLAPPED's extended error, and the child-account, IPTV and NUI answers. Each reuses what any360::sys already has
(the console's settings, the game region, the last error, the kernel heap); `sys_object_tests` checks every value and
byte against Xenia's answers (docs/perf/archive/2026-11-18-sys-step12-info/).

Fourth batch, kernel and XAM calls (11, `rtl.h`, `scheduler.h`, `variables.h`, `info.h`): `RtlGetLastError`,
`RtlSetLastNTError` and `RtlSleep` (the Win32 forms' last error and delay, as NTSTATUS), `RtlRandom` (NT's generator
and XAM's table), `RtlDowncaseUnicodeChar` (RtlUpcaseUnicodeChar's mapping undone), `RtlGetStackLimits` (the PCR's
stack or alternate stack), `RtlImageDirectoryEntryToData` (over `RtlImageNtHeader`), `KeQueryInterruptTime` (the
interrupt time `KeTimeStampBundle` carries, from the host's performance counter), `KeSetPriorityThread`,
`HalGetCurrentAVPack` (`XGetAVPack`'s VGA) and `XamGetLocaleDateFormat` (XAM's table)
(docs/perf/archive/2026-11-18-sys-step12-kernel/).

Fifth batch, the guide screens and Kinect (16, `xam.h`): no Kinect attached (not ready, the HUD off, no engaged
player, a random session id), `XamSetDashContext` (notified on change), and the profile, gamer-card, name-change,
Gold-upgrade and Kinect-required screens over the guide that opens and closes at once
(docs/perf/archive/2026-11-18-sys-step12-guide-nui/).

Sixth batch, profiles and users (17, `xam.h`): the local profile's account, enumeration, lookup by XUID, legal
locale and opening (its folder mounted as a content device), the user flags (the console's country and language),
subscription, tenure and logon answers for the one signed-in profile, and the dashboard's user preferences with
Xenia's "written" bit rules (docs/perf/archive/2026-11-18-sys-step12-profile/).

Seventh batch, cryptography and keys (11, `crypt.h`): SHA-512 streamed through the kernel's state (BMI2 and SSE on
x86-64, 1.2-1.7x CNG; portable C++ elsewhere), the BnQw helpers (copy, the 2-adic inverse, the kernel's Montgomery
product word for word), the signature-check block and the PKCS #1 v1.5 block, a retail console's type and id and the
key vault's entry sizes (docs/perf/archive/2026-11-19-sys-step12-crypt/).

Eighth batch, the other calls (9): `XTLGetLanguageV2` and `XapipGetLocale` from the console's language and country,
`XamAllocEx` (XamAlloc, or zeroed physical pages with the protection and alignment its flags give), the Xapi forms
`XapiFormatTimeOut` and `XapipCreateThread` (its processor as the kernel's affinity bit), IPTV's provider name (empty:
IPTV is off), and LDI (`ldi.h`): `LDICreateDecompression`, `LDIDecompress`, `LDIDestroyDecompression` with Any360's own
LZX decoder (checked against cabinet.dll's encoder on every window size), the title's allocator and freer called on
the calling thread (docs/perf/archive/2026-11-19-sys-step12-misc/).

Ninth batch, content, network and the rest (10): the content calls' "Internal" forms (`XamContentCreateEnumeratorInternal`,
`XamContentGetMetaDataInternal` with the 0x93D6-byte metadata Xenia lays out for a folder package,
`XamContentSetThumbnailInternal`), the callbacks a title registers (`XamContentRegisterChangeCallback`,
`XamLoaderRegisterLaunchRequestCallback`: kept), `XamReadString` (empty: no SPA string table), `NetDll_WSAStartupEx` and
`NetDll_XNetStartupEx` (the plain forms), `XamNetworkStorageUserHasPrivilege`, `ObLookupAnyThreadByThreadId`
(docs/perf/archive/2026-11-19-sys-step12-content/).

Tenth batch, the last two (2): `ObCreateObject` (an object of a title's own type: the type's allocate procedure called
in guest code on the calling thread, the object header, the pool and title-object flag from the attributes or the
process; named objects with their name info, which Xenia stops on) and `XexLoadImageFromMemory` (a loaded module's
name collides; any other image is new code a statically recompiled title cannot run, so it is not loaded, as Xenia
answers an image that does not load). With it every call Xenia implements and the reference stubs is answered
(docs/perf/archive/2026-11-19-sys-step12-ob/).

The calls Xenia stubs too (114, answered from Xenia's stubs: its return values and completions, with tests and
measures as the others). First, avatars (22, `xam.h`): avatars are not initialized (`XamAvatarInitialize` fails as
Xenia's does), so a title meets these only past that failure; the asynchronous ones succeed and complete their
overlapped, `XamAvatarGetAssets` completes with ERROR_FUNCTION_FAILED / E_FAIL, `XamAvatarEnumAssets` has nothing to
enumerate, and the manifest is the profile's `XPROFILE_GAMERCARD_AVATAR_INFO_1` setting, kept (and written to the
profile folder) by `XamAvatarSetManifest` and read back by `XamAvatarGetManifestLocalUser` and by
`XamUserReadProfileSettings`. `sys_adapter_tests` calls these adapters, and the earlier batches' adapter-only ones, as
a title calls them: arguments in their registers, r3 and the guest bytes checked
(docs/perf/archive/2026-11-19-sys-step12-avatar/).

Media and the dashboard's services (13): no media library (`EnumerateMediaObjects*` E_NOTIMPL), the disc's
verification succeeding (a `XamMediaVerificationVerify` callback queued as a user APC, `FailedBlocks` reporting
nothing failed), no XAuth service; Xenia's answers (docs/perf/archive/2026-11-19-sys-step12-media/).

Profile and user calls (11): `XamProfileClose` unmounts what `XamProfileOpen` mounted, `XamProfileLoadAccountInfo`
gives the local profile's account; no other profile is made (`XamProfileCreate` fails with Xenia's answer when its
profile manager cannot create one, but hands out no creation info; `XamProfileGetCreationStatus` copies an info's XUID
out), the titles-played
enumerator is empty (Xenia lists only titles with achievements, and the profile has none), no guest, unsafe
programming allowed, `XamUserLogonEx` succeeds, and no Kinect user (docs/perf/archive/2026-11-19-sys-step12-user/).

Content calls (10): `XamContentGetAttributesInternal` gives a package folder's times (one question to the host),
`XamContentGetDeviceVolumePath` the drive's "hdd0\", `XamContentGetLocalizedDeviceData` `XamContentGetDeviceData`'s
data named by the device's type, `XamContentGetLocalizedString` a package's display name and description in the
console's language; `XamContentResolveInternal` mounts a package's folder (made when asked) and gives its device path
or a root name linked to it; the profile has no tiles (`XamReadTile*`: ERROR_FILE_NOT_FOUND), and no other image is
launched (`XamContentLaunchImage*Internal*`, as `XamContentLaunchImage`) (docs/perf/archive/2026-11-21-sys-step12-content-stubs/).
A package resolved again (no folder to make, no root name) is answered from the guest bytes and an in-place check of
its mount, with no host path built (docs/perf/archive/2026-11-21-sys-step12-resolve/).

Information calls (10): the console's country read and set for the run (`XamGetCountry`, `XamSetCountry`), no DVR
storage, the font patch Xenia names for a language (laid out once in the kernel heap), no Live hive to read
(`XamGetLiveHiveValueA/W`: not signed in), a retail console (staging mode 0) and no Kinect playback or automation
(docs/perf/archive/2026-11-21-sys-step12-info/).

Kinect calls (10): no Kinect, as Xenia answers without one: no tilt controller (status and angle E_FAIL, flags
E_DEVICE_NOT_CONNECTED, the tilt callback kept), no depth calibration stored, identity calls failing with the HUD
off, the engagement update cleared, no skeleton (docs/perf/archive/2026-11-21-sys-step12-nui/).

Other calls (9): the console settings a title can now set for the run (`ExSetXConfigSetting`,
`ExReadModifyWriteXConfigSettingUlong`, read back by `ExGetXConfigSetting`), an LDI context reset to a stream's start,
no wireless setup or first run, the two localization errors Xenia knows, no common string table, no Live hive
(`XamQueryLiveHiveA`) and no xstudio (docs/perf/archive/2026-11-21-sys-step12-misc/).

Guide screens (8): the sign-in (`XamShowSigninUIEx`) and marketplace (`XamShowMarketplaceUIEx`) screens open and
close the guide at once, as their plain forms; the Gold upgrade is refused; the Kinect forms find no Kinect HUD
(ERROR_ACCESS_DENIED) (docs/perf/archive/2026-11-21-sys-step12-ui/).

Module and loader calls (5): `XexLoadExecutable` answers as `XexLoadImage`, the media info says a game disc with the
title's id, and the system versions are the first retail kernel's (base) and the layer's reported build (current)
(docs/perf/archive/2026-11-21-sys-step12-module/).

Input, network and notification calls (9): no non-controller device plugged in (the raw calls' checks, then
ERROR_DEVICE_NOT_CONNECTED), XHTTP started but no session, network storage on by the user's preference, broadcasts
sent to the listeners, toasts accepted (docs/perf/archive/2026-11-21-sys-step12-input-net-notify/).

The last calls (7): an SMC model behind `HalSendSMCMessage` (temperatures, tray, AV pack, version, IR, tilt; the
tray, fans and LEDs kept; the tray starts closed), the tray opened and closed by `HalOpenCloseODDTray` with its
notification, no microphone (`MicDeviceRequest`, its completion routine called with STATUS_UNSUCCESSFUL), nothing to
cancel (`NtCancelIoFile`), `RtlRip` to the debug sink. With them none of the 114 calls the reference and Xenia both
stub is left (docs/perf/archive/2026-11-21-sys-step12-last/).

Exported variables (8 more, 27 of the 37 now): `XboxKrnlBaseVersion` (2.0.1888.0, the first retail kernel's), the
kernel's three events (`UsbdBootEnumerationDoneEvent` set, `UsbdDriverLoadRequiredEvent` and `StfsDeviceErrorEvent`
not), and the video ones the reference has too (`VdGlobalDevice` pointing at a zeroed block the title fills,
`VdGlobalXamDevice` 0, `VdGpuClockInMHz` 500, `VdHSIOCalibrationLock` an initialized critical section), as Xenia gives
them; checked in `sys_object_tests` (`VariableTests`). The other 10 (`KiBugCheckData`, `Nls844UnicodeCaseTable`,
`HalFsbInterruptCount`, `HalFsbResetCount`, `VdHSIOTrainCount`, `VdHSIOTrainingStatus`, `RgcBindInfo`,
`XboxKrnlVersion4Digit`, `g_XuiAutomation`, `XamSwapDiscPatchAddress`) are in neither the reference nor Xenia and no
known title imports them: with no source for their contents, they are left out rather than guessed.

The rows under 1x (docs/perf/archive/2026-11-19-sys-step12-below-1x/): an object's close holds the object manager's
lock once, and an object only one close hook keeps state for (`AllocatePlainObject`: XAM's enumerators, listeners and
session handles) runs that hook alone and skips the timer and port tables and the free hooks at release. The suite
runs every hook anyway (`ANY360_VERIFY_OBJECT_HINTS`) and stops on one that held state for such an object. An XAM
enumerator's cycle went from 0.6x to 1.0-1.1x the original. Mounts and links copy their names no more than they keep
them (XamProfileOpen + Close: 10 to 6 allocations).

Performance pass on both batches (docs/perf/archive/2026-11-18-sys-step12-opt/): where Any360 was slower than what the
host already offers, it was made faster, and where it could not be, the host's own code runs behind one switch.
SHA-1 and SHA-256 compress on the processor's SHA instructions (x86-64 SHA-NI, the Steam Deck's Zen 2 has them),
chosen once per process (`crypt.h`: `ShaPath`); without them, Windows runs the one-call forms of 64 bytes or more on
CNG (the streamed forms cannot: the host does not resume from a guest state) and the portable C++ does the rest. MD5's
rounds are unrolled with the round function split so its chain is shorter; DES folds the S-boxes and P into tables,
permutes IP and FP with swaps and drops the FP / IP pair between triple DES's stages. `sys_object_tests` runs every
vector on each path the machine has and compares the paths byte for byte, and checks DES against a bitwise model.

## State of each step

Each step ends with an in-game check. `tools/title_progress.py` reads this table for the titles' progress pages.

| Step | What | State |
|---|---|---|
| 0 | the binder: a title's imports overridden by `any360::sys`, group by group, the runtime as fallback | done |
| 1 | stateless calls: strings, time, crypto, console information | done (Crackdown) |
| 2 | files: `Nt*File`, Win32 files, symbolic links, the runtime's mounts | done (Crackdown) |
| 3 | objects and waits: events, semaphores, mutants, timers, completion ports | done (Crackdown) |
| 4 | threads: creation, TLS, APCs, DPCs, critical sections, hardware threads | done (Crackdown) |
| 5 | memory: virtual and physical allocation, one address space shared with the runtime | done (Crackdown) |
| 6 | XAM: profile, saves, notifications, enumerators, the network (loopback sockets) | done (Crackdown; the network for Call of Duty: Black Ops) |
| 7 | audio: XAudio clients, the XMA registers, a native XMA decoder, SDL3 output | done (Crackdown) |
| 8 | input: gamepads through `any360::sys` (packets, keystrokes, vibration), the host's drivers as the source, every change queued for the title at any frame rate | done (Crackdown, gamepad and vibration; keyboard and mouse not checked) |
| 9 | no call reaching the runtime: every path, the raw hard drive devices, the profile defaults on `any360::sys` | done (Crackdown; the host stays ReXGlue's until step 13) |
| 10 | a second title (The Simpsons Game) on the full system binding | done (all groups, levels, saves, sound, gamepad) |
| 11 | third and fourth titles (Test Drive Unlimited, Sonic 06) | partial: Test Drive Unlimited boots to its title screen with all eight groups on `any360::sys` and no call reaching the runtime; gameplay, saves and sound not checked yet; Sonic 06 not started |
| 12 | paths no title took yet: `XMA*` decoding, STFS packages, several users, guide UIs, Live offline, xbdm | partial: 850 of 2,914 exports native with scenario tests; the reference stubs sorted ([docs/SYS_STUBS.md](SYS_STUBS.md)): none left to implement, all 114 Xenia stubs too answered natively (avatars, media, profile and user, content, information, Kinect, settings and others, guide screens, modules, input, network and notifications, the SMC and the last ones) (2 object and module calls, 10 content, network, callback and thread look-up calls, 9 language, memory, Xapi, IPTV and LZX decompression calls, 24 cryptography and key calls, 14 Win32 forms, 19 XAM information calls, 11 kernel calls, 16 guide and Kinect calls and 17 profile calls done), 255 debug only, 1,799 never seen |
| 13 | Any360's own host: XEX loader, address space, threads, guest dispatch, MMIO, devices | not started |
| 14 | the platform layer: window, input, audio, presenter on Windows and Linux (Steam Deck) | partial: SDL3 audio output only |
| 15 | graphics through `any360::gfx` only, no `rexgpu-xenos` | partial: three titles draw through `any360::gfx`, the GPU session's plan in [docs/GFX.md](GFX.md) |
| 16 | porting a new title: a converter served from GitHub (as AnyPS5) and built into the cross-platform launcher, from a XEX to a running build with no title-specific code in Any360 | not started |

## Who does what

- `layer/sys` (the calls, `SetHandleBase`, `AdoptCurrentThread`, the page map import): the sys session.
- `layer/host/rexglue` (the binder, the dispatcher, the mounts): the session that owns the host layer, or the sys
  session with its agreement.
- `crackdown-any360-test` (the settings in the title, the in-game checks): the Crackdown session.

## The system version (`any360_sys_title_version`)

Off (default): `XamGetSystemVersion` answers 0, below every version a title compares it with. On: the minimum the title's
XEX header asks of xam.xex, so the title takes its paths for newer systems; not yet checked in game. The comparisons of
each title: docs/perf/archive/2026-12-31-sys-version/.

## Exports looked up by ordinal

The xbdm calls are exported by name only, with no ordinal support: `tools/cpu_imports.py`, `GetModuleHandle` and the
lookup below know only xboxkrnl and xam.

A title also reaches system exports at run time through `XexGetProcedureAddress`, which its imports do not show:
`db/system_lookups.json` lists them (`looked_up` in `db/system_calls.json`). Static reading, 2026-12-31; the recompiled
modules only (Black Ops' multiplayer module and Far Cry 3's `UplayBrowser.xex` are not covered), and lookups whose
ordinal or module the code does not give as a constant are not listed. The ones not native answer "not found":

| Export | Titles | The caller without it | Reached |
|---|---|---|---|
| xam 442 `XamInputGetUserVibrationLevel(user, u32 *level)` | Burnout Paradise, Forza 2 | as with a level that is not 0 | only with a wheel (capabilities subtype 2); any360::sys reports gamepads only |
| xam 794 `XamVoiceGetDirectionalData(voice, float out[2])` | Black Ops, Far Cry 3 | the title's callback gets no direction. The other caller copies uninitialised floats and gives up, but runs only when `XamVoiceGetMicArrayStatus` returns 1 (its wrapper passes the export's answer on; ours returns 0) | with voice data |
| xam 1164 `XamVoiceSetMicArrayIdleUsers(mask, 1)` | Far Cry 3 | result ignored | statically yes, through a virtual call; not seen in game |
| xboxkrnl 642-649 `XInputdFF*` | Burnout Paradise, Forza 2 | success, nothing written | only with a wheel |
| xam 765 `XamReadTileToTextureEx` | six titles | left absent on purpose | |

xam 520 `XamUserGetDeviceContext`, the gate before the wheel calls, is found by ordinal only with input on any360::sys
(subtype 1, so the gate stays shut); with input left to the reference the lookup fails, as before 2026-12-31.

442 and 642-649 are listed in `unknown_calls.inc`: in `kExports`, bound by no override while no title imports them, so
their lookups still answer "not found". None of these is written: each caller goes on cleanly on what any360::sys answers (no wheel reported, microphone array
status 0).

**A force-feedback wheel (future need).** Were a wheel reported (subtype 2) with 520 found, the titles would send
vibration through 649 and not `XamInputSetState`, so it would be lost; Forza 2 would also read what 642 never wrote.
Before reporting one, write 442 and 642-649. The call order, the effect records
and the overlapped layout: docs/XINPUTD_FF.md.
