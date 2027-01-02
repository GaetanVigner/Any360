# KeTlsGetValue: the override reads the slot itself

A pilot: `ANY360_REXGLUE_BIND_TLS_GET` does the export's work inside the title's override (`ReadTlsSlot`,
`any360/sys/threading_inline.h`), against a bound the scheduler publishes. Group off, bound not published, or a
module: the export's path, as before. See docs/SYS_BINDING.md.

## Measured

`host_abi_bench`, 5 runs of one build (9f04518f9, RelWithDebInfo, machine lock lane A, cores 0x0F00), each the
fastest of 15 runs of 1,000,000 calls. Median of the 5, ns a call (range); no row allocates (0 bytes, 0 allocations).

| row | ns | over the empty call |
|---|---|---|
| empty call through the ABI (floor) | 1.41 (1.40-1.52) | |
| ReXGlue `__imp__KeTlsGetValue` | 6.14 (6.10-6.27) | 4.72 |
| Any360 before: `DirectCall`, then `any360_KeTlsGetValue` | 3.70 (3.55-3.85) | 2.18 |
| Any360 after: override, inline read | 2.94 (2.91-2.96) | 1.53 |

The override is faster than the export path in all 5 runs (1.21x to 1.30x in the same run). Against ReXGlue it is
2.1x (3x over the empty call). No limit is claimed.

Inlined: yes. `override.asm` is `__imp__KeTlsGetValue` from `host_abi_bench.cpp.obj`: the group test, the bound
test and three guest loads, no call on the taken path.

## Tests

`sys_object_tests`, `host_direct_calls_tests` (both modes), `host_module_imports_tests`,
`host_abi_bench --check-pin`, `tools/test_export_bindings.py`. No full suite, no title run.

## The bound

Kept as before: a slot is refused when `slot * 4 > tls_bytes`, so slot `tls_bytes / 4` reads one word past the
block, while `KeTlsSetValue` refuses it (`>=`). `scheduler.h` says the bound is the console's kernel's; no source
for that is recorded: unconfirmed.
