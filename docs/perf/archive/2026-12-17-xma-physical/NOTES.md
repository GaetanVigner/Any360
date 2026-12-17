# XMA buffers read through the runtime's physical mapping (2026-12-17)

## The bug

any360::sys's XMA decoder turned a context's physical addresses (input buffers, output ring) into host pointers
through the 0xA0000000 view of guest memory. The reference runtime maps the physical views separately and gives a
view's pages access only when they are allocated through that view: Forza Motorsport 2 allocates its XMA buffers in the
0xE0000000 view, and the decoder thread faulted reading guest 0xA867E800 (its buffer at 0xE867E800) as the first race
loaded.

## The fix

`Guest::physical(address)`: the runtime's mapping of physical memory (`Memory::TranslatePhysical(0)`, the one the GPU
already reads) when the host gives it (`SetPhysicalMembase`), the 0xA0000000 view otherwise (a flat test memory). The
XMA decoder reads and writes its buffers through it.

## Test

`xma_tests` (ctest-fix.txt): with a physical mapping given, the address of a physical page through every view is the
mapping's byte, and the decoder consumes an input buffer that exists only there; without one, the 0xA0000000 view. The
old translation fails 4 checks.

No benchmark: the translation is one more load and branch per buffer lookup (a few per decoded packet).
