# gpu-fn-packets follow-up, dropped (2026-12-14 freeze)

Not started: the user froze new work before this follow-up began. Kept here so it can be picked up later.

- `im-load-immediate-content-key.patch`: IM_LOAD_IMMEDIATE shaders keyed by content (no rebuild when the same microcode is loaded again). Measured only on the packet captures in gfx_cp_packet_tests' profile: 2.4-3.9x on immediate loads. Never built against this main, no suite, no lows A/B, no in-game check.
- `im-load-immediate-test.cpp.txt`: the draft ctest `ImmediateLoads()`; it needs a public `shader_load_misses()` counter on the command processor.
- Also queued and not started: the removable costs of rows 7 (SET_CONSTANT: flat dispatch ~1-1.4 ns, WriteConstantWords inlined ~1 ns, counter under diagnostics ~0.5 ns, bank check ~0.4 ns) and 4 (DRAW_INDX: one Reserve/Publish per draw ~3 ns, Stable() skipped for unchanged shaders ~2 ns, DrawCall index span ~2-3 ns, flat dispatch ~1 ns), itemised in [2026-12-10-gpu-fn-packets](../2026-12-10-gpu-fn-packets/NOTES.md).

What landed is 0.1.724 (gpu-fn-packets + full-queue wait fix).