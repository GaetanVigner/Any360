# Guest DLL modules bind every native (L8, 2026-12-23)

A title whose code is in guest DLLs could bind two natives in them (`D3dGpuWaitStep`, `XAudioXmaSubmit`), by name in a
table the executable exported. A module now binds what an executable can, with the same macros. How to:
docs/NATIVE_FUNCTIONS.md, "In a guest DLL module".

## Design

The handlers are header code: they are compiled into the module's own library. Only what the process has one of stays
in the executable, reached through one exported table.

- **Why not a longer name table.** It would list over 90 handlers and the D3D state kinds by hand, need a form for
  each kind of parameter (`D3dState<...>` is a type, `Clear` has template arguments), and run the executable's copy of
  the handler, which reads the executable's `g_d3d_layout`: the layout of another D3D runtime.
- **The layout is the module's** because `g_d3d_layout`, `d3d_draw::g_runtime` and `d3d_state::g_...` are inline
  variables of each image. Windows never merges them across images. ELF would: the headers' declarations are hidden
  (`image_local.h`).
- **The table** (`ModuleHost`, module_host.h) is made from one list, `module_host.inc`: 47 functions the handlers call
  out of line (the slow path of every mode, counters, settings, graphics, XMA registers, fibers, the self-test). The
  same list makes the executable's table, the module's forwarders and the contract, so the three cannot differ. A
  function missing from it does not link in a module, and `tools_module_host_tests` compares it with the headers.
- **State.** The module keeps a copy of the mode, the guest memory's base and `any360_xdk_unchecked`: taken when it
  loads if the executable resolved them, else at its first native, which has the executable resolve them. They never
  change after that. The native path is then the executable's, instruction for instruction: a test of the image's own
  mode and the inline replacement.
- **ABI.** Version, size, and a hash of the list's signatures, the sizes of the types that cross, the number of
  `Function`s and the C runtime in use (containers cross). A difference stops the title and says which. A field moved
  inside a type of the same size is not seen: both images are built from one Any360 in a title's build.
- **Unknown native**: a compile error that names it.

`ANY360_MODULE_XDK_BIND` stays, as `ANY360_XDK_BIND`: Burnout Paradise's present source compiles and links as it is. Removed:
`any360_module_natives`, `ModuleNative`, `ExecutableNative`.

Two things found on the way: `d3d_draw`'s tile list check kept a pointer to its caller's `Memory` (a module's could be
unloaded; now a copy), and `CallSetup::Host` was defined in the executable only (now inline).

## Generators

`any360_bind_xdk_crt`, `any360_bind_d3d_textures` and `any360_bind_xapi_fibers` take `MODULE`. The lines are an
executable's; `xdk_crt.py --module` leaves the D3D wait step to `any360_bind_d3d_gpu_wait(... MODULE)`, which titles
already call. `tools/xaudio_bindings.py` needs no module form.

The executable's form is unchanged: xdk_crt, d3d_textures, xdk_d3d_wait and xaudio_bindings from 1b3d8374 (exported) and
from this branch, on the 17 generated folders of 14 titles: 118 of 119 files identical. The other, Sonic '06's XAudio
lines (kSplit -> kFused), is its generated code, written again at 09:39 between the two runs: the old tool gives the new
lines on it.

## Tests

Rebased on 275ff23e, lot C: 33 related CPU tests, 32 pass. `tools_xaudio_bindings_tests` fails on Sonic '06 (it finds
kFused where kSplit is expected): the generated code written again at 09:39; 1b3d8374's own tool and test fail the same.

`host_module_natives_*`: a module with a binding of each kind (plain, WITH, `D3dState`, `ANY360_D3D_BIND`, XMA submit,
wait step, XAPI) called in each mode; the same setter on two devices, the executable's layout writing 11572 and the
module's 11852; the table refused for another version, size or contract, or missing; an unknown name not compiling.
XAudio's mix, ramp, I3DL2 reverb and process, a draw, the resolve and the fibers are bound for the link, not called.

Link check: the lines for Burnout Paradise (with and without the unproven six), its present source, and Split/Second's
two modules, each linked into a DLL as a title's module: the only undefined symbols are the module's own recompiled
functions (68, 74, 1, 22, 12).

## Bench

`host_module_natives_tests bench 3000000`, the same source bound in both images, 31 alternating rounds a run, five runs,
Release with debug info, on lot C's cores without a lane lock (other work on the machine):

| Native | Executable, ns a call | Module, ns a call | Median difference of each run, ns |
|---|---:|---:|---|
| CrtMemset, 16 bytes | 1.93 - 2.26 | 2.06 - 2.07 | +0.118 -0.101 -0.203 -0.101 -0.150 |
| D3dState<BlendEnable> | 3.55 - 3.81 | 3.55 - 3.89 | +0.078 +0.006 -0.026 +0.016 -0.012 |

Not measurably slower: the quartiles hold zero in every run, and the two compiled bindings are the same instructions.
A first form of the bench showed the module 0.2 ns slower on BlendEnable: the executable's stand-in for the function's
own code was empty and in the same file, so the compiler had dropped the test of the native's result there.

## Split/Second

Its port calls `any360_bind_module_targets` and binds no library function, in the executable or in its modules, the
wait step included. With `MODULE` the tools find, and `host_module_bindings_splitsecond_*` compiles (linked too, below): SPLITSECOND1.DLL 17
C runtime functions, CreateTexture, the wait step; SKIPPER.DLL 7, CreateTexture, the wait step. No D3D layout exists for
it (titles/splitsecond/d3d_layout.json), so none of its D3D state natives can be bound yet.

## Burnout Paradise: the 80 natives of BURNOUTUPDATE.XEX that were blocked

The list: 56 D3D, 20 CRT, 2 XAPI, 2 XAudio. "Same code": `tools/native_recognise.py` finds the function's instructions
the same as in a title the native was checked on, but for addresses and moved device fields.

| | Count | Which |
|---|---:|---|
| Bind now | 46 | 20 CRT (9 found by `any360_bind_xdk_crt`), 2 XAPI, 24 D3D |
| Compile, not proven on this build | 6 | SetDepthStencilSurface, DepthBias, TextureLevelBytes, LockCpu, VertexBuffer_Lock, LoadShaderLiterals: the code has another shape than the one the native was checked on; check with `any360_xdk_verify` or a model first |
| Read a field its layout does not know | 16 | BeginVertices (begin_end, begin_counts, bool and float constants), DrawIndexedVertices and DrawVertices (bool and float constants), EndTiling (11 fields), GetSamplerState_BorderColor and FlushFetchConstants (fetch_constants), SetStreamSource (vertex_fetch_last, release_cursor), SetVertexDeclaration (release_cursor), AddCallsToPrimaryBuffer (ring_write, ring_callback, direct_scratch_mask, segment_tag_mask), BlockUntilIdle (pending_segments), FlushWaitGroup (clip_planes), KickOff (pending_segments, segment_tag_mask), RingMakeSpace (segment_chain, direct_scratch_mask), SegmentClose (and no_segment_mask, top_round_mask), SurfaceViewport (surface_scissor), SwapPacket (mark_*) |
| Need work on the native or its addresses | 2 | SetPredication (this build has no test of the pending queries: another function), Clear (`clear_target`, its shaders and its color packer not found in the module) |
| No handler to bind, in an executable either | 8 | ClearDraw, ClearRects, EmptyShaderExports, RemapShaderExports, PatchVertexFetches, PatchedShaderCache, UpdateShaderControl, GpuTimestamp: parts of other natives |
| Build not proven | 2 | XAudio's I3DL2 reverb (`xaudio_bindings.py` does not know the build) and process (it runs the reverb) |

The 24 D3D: dirty words, CreateTexture, Get and SetRenderState_BlendFactor, SetIndices, AlphaBlendEnable,
SeparateAlphaBlendEnable, PrimitiveResetIndex, ViewportEnable, SetViewport, SetViewportFloats, ApplyScissor,
AddRef, Release, GetType, VertexBuffer_Unlock, BlockOnFence, FlushStateGroup, GpuFormatBlock, LinkShaders, RingAlloc,
SetHiZControlByte1, TextureDimensions, WindowScissorPackets. Of the CRT, floor, ceil, mbtowc, memcpy_s, memmove_s
and _strtoi64 run as host routines only with `--any360_xdk_unchecked=true`, CreateTexture too.

`burnoutupdate_xdk_natives.cpp` here is the module's source with these lines, compiled and linked as in the
module (also with the six unproven ones). The runtime's functions it names were read in the module's code:
Release calls 8868DE48; BlockOnFence calls 88690360, 88690510, 88690390 and 8868FBC8.

## XAudio's verify and modules

A verified I3DL2 process (fn-xaudio-verify-2) sees what it hands to the reverb through a `thread_local` of the
executable, read by the reverb's binding. A module's two bindings both make their calls through the table
(`RunI3dl2ProcessSlow`, `XAudioI3dl2Reverb`, `XAudioReverb`), so both run in the executable, on its `thread_local`.
No test calls the pair from a module: that verify is not on main yet, so `host_module_natives_tests` binds both for the
link only.

## Not checked

- `host_rexglue_tests` (edited, built), the GPU tests and the full suite were not run.
- No game was run, and nothing was linked into Burnout's or Split/Second's own build.
- Linux: `image_local.h`'s visibility and the `dlsym` path were not built.
- The D3D self-test with cases from an executable and a module together (one list, one device).
- A module unloaded after it registered self-test cases (the list keeps pointers into it).
