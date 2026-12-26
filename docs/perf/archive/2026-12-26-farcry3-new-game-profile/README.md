# Far Cry 3: boot, New Game and the first scene, profiled (2026-12-26, 01:25)

Any360 0.1.1450, FarCry3Rewrite a9b60b5 with its work-branch binds. One launch of 200 s, minimized, RTX (lane G), no build
running, `--vsync=false --any360_gpu_vblank_hz=1000`, scale 1, sampled for 170 s from boot (`profile.txt`, every 2 ms).
The profiler, the file log and a trace of every NtReadFile were on: these say where the time goes, not how fast the
title runs. PC freezes present. `frames.txt` has the frame reports.

| Part | Time | Frame rate | What it does |
|---|---|---|---|
| Menus | 01:25:42 to 01:26:07 | 82 to 98 | the renderer's thread: resolves 8 to 10 ms a frame, 7 to 8 of them one resolve on the CPU |
| World load | 01:26:07 to 01:26:24 | 10 to 46 | 7,650 reads, 238 MB, in 10 s; 1.1 s inside the reads |
| Video before the first scene | 01:26:24 to 01:27:29 | 50 to 56 | one file of `fc3_main.dat` read at a steady 1.25 MB/s, 1280x720 and 640x360 8-bit planes uploaded 30 times a second |
| First scene | 01:27:32 to the end | 6 to 8 | the renderer's thread: draws 102 to 121 ms a frame, 96 to 118 of them on textures; resolves 19 to 22 ms; GPU 24 to 27 ms |

- **No frame of about 60 s at New Game.** The longest frame of the run is 420 ms, in the world load. The minute before the
  first scene is a video at its own pace (read from the steady reads and the planes; no picture was taken). A faster
  loader would not shorten it.
- **No limiter of the title's own in the menus:** the 30 FPS of the other runs came from vsync.
- **World load:** 82417CD0, probably the archives' LZMA decoder, has 15.2 s of processor time in the run, the most of any title function.
- **One resolve on the CPU:** colour format 3 to 26, 640x352, exponent bias, samples averaged: 8 ms a frame in menus and
  video, 12 to 14 in the scene. `CpuResolveToGuest` has 47.9 s in the run, 14 % of all processor time.
- **Textures in the scene:** hashing 3.5 to 4.9 ms and loading 0.5 to 1.0 ms explain about 5 of the 96 to 118 ms. The rest is not
  explained by this profile: it does not count waits, nor split host functions by thread.
- **ReXGlue's memory watch:** `PhysicalHeap::EnableAccessCallbacks` has 22.5 s, 6.6 % of all processor time.
- **Critical sections:** enter 2.4 s and leave 2.2 s, mostly under 836BB808 (audio).
