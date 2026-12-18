# Limits: the C runtime's first batch

Bench: `xdk_crt_limit_bench` (layer/xdk/tests/xdk_crt_limit_bench.cpp), outputs in `xdk_crt_limit_bench_run1.txt` and
`-run2.txt`; each row's Any360 time is the faster of the two runs and each floor the lower of the two runs' (the
smaller bound). Method and verdicts in NOTES.md. A row is at its limit when Any360 is within 1.5x of its bound;
the rows further off are open (not done), with the bound that holds them.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| _atoi64 | 1 digits, against the recompiled code | 12.77 | 4.67 | work floor 4.67 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.20 ns |
| _atoi64 | 2 digits, against the recompiled code | 14.05 | 5.57 | work floor 5.57 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.81 ns |
| _atoi64 | 4 digits, against the recompiled code | 14.82 | 6.47 | work floor 6.47 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.21 ns |
| _atoi64 | 6 digits, against the recompiled code | 16.35 | 7.81 | work floor 7.81 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.21 ns |
| _atoi64 | 9 digits, against the recompiled code | 18.86 | 9.01 | work floor 9.01 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.20 ns |
| _wcsicmp | 0 elements, against the recompiled code | 4.56 | 3.82 | bandwidth floor 3.82 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.24 ns |
| _wcsicmp | 1 elements, against the recompiled code | 6.97 | 3.51 | bandwidth floor 3.51 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.23 ns |
| _wcsicmp | 1024 elements, against the recompiled code | 54.43 | 30.01 | bandwidth floor 30.01 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.20 ns |
| _wcsicmp | 128 elements, against the recompiled code | 19.45 | 7.95 | bandwidth floor 7.95 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.26 ns |
| _wcsicmp | 15 elements, against the recompiled code | 15.22 | 3.85 | bandwidth floor 3.85 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.19 ns |
| _wcsicmp | 16 elements, against the recompiled code | 15.51 | 4.02 | bandwidth floor 4.02 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.20 ns |
| _wcsicmp | 2048 elements, against the recompiled code | 96.65 | 59.62 | bandwidth floor 59.62 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.69 ns |
| _wcsicmp | 256 elements, against the recompiled code | 23.59 | 8.67 | bandwidth floor 8.67 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.20 ns |
| _wcsicmp | 31 elements, against the recompiled code | 15.82 | 4.34 | bandwidth floor 4.34 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.21 ns |
| _wcsicmp | 33 elements, against the recompiled code | 16.47 | 3.98 | bandwidth floor 3.98 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.37 ns |
| _wcsicmp | 4 elements, against the recompiled code | 6.97 | 4.34 | bandwidth floor 4.34 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.23 ns |
| _wcsicmp | 512 elements, against the recompiled code | 38.20 | 19.03 | bandwidth floor 19.03 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.67 ns |
| _wcsicmp | 64 elements, against the recompiled code | 17.05 | 5.16 | bandwidth floor 5.16 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.44 ns |
| _wcsicmp | 7 elements, against the recompiled code | 6.95 | 3.66 | bandwidth floor 3.66 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.44 ns |
| _wcsicmp | 8 elements, against the recompiled code | 14.01 | 3.71 | bandwidth floor 3.71 ns measured (the bytes the call reads or moves, AVX2 / rep / host C library kernels), call floor 1.23 ns |
| atoi | 1 digits, against the recompiled code | 13.27 | 4.58 | work floor 4.58 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.20 ns |
| atoi | 2 digits, against the recompiled code | 13.79 | 5.33 | work floor 5.33 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.19 ns |
| atoi | 4 digits, against the recompiled code | 14.87 | 6.62 | work floor 6.62 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.21 ns |
| atoi | 6 digits, against the recompiled code | 16.19 | 7.60 | work floor 7.60 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.21 ns |
| atoi | 9 digits, against the recompiled code | 18.34 | 9.02 | work floor 9.02 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.23 ns |
| ceil | a call, against the recompiled code | 1.43 | 1.20 | call floor 1.20 ns measured; work: 1 roundsd, a NaN test and the +0 fix (2 compares, 2 logic ops), no memory |
| floor | a call, against the recompiled code | 1.23 | 1.23 | call floor 1.23 ns measured; work: 1 roundsd and a NaN test, no memory |
| isdigit | a call, against the recompiled code | 1.44 | 1.21 | call floor 1.21 ns measured; work: the table word read (2 loads, 1 and), no store |
| strtol (base 16, end pointer) | 1 digits, against the recompiled code | 15.19 | 5.86 | work floor 5.86 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.20 ns |
| strtol (base 16, end pointer) | 2 digits, against the recompiled code | 15.52 | 6.58 | work floor 6.58 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.30 ns |
| strtol (base 16, end pointer) | 4 digits, against the recompiled code | 17.90 | 7.48 | work floor 7.48 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.27 ns |
| strtol (base 16, end pointer) | 6 digits, against the recompiled code | 19.10 | 8.47 | work floor 8.47 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.20 ns |
| strtol (base 16, end pointer) | 9 digits, against the recompiled code | 21.14 | 10.16 | work floor 10.16 ns measured (the core's frame, 80 bytes stored big-endian; the locale's three words, the digits' bytes and class words read; no check), call floor 1.19 ns |
| strtol (edge strings, bases 0-36) | a call, against the recompiled code | 29.38 | 1.20 | call floor 1.20 ns measured |
| unsigned 64-bit to double | a call, against the recompiled code | 1.70 | 1.20 | call floor 1.20 ns measured; work: count leading zeros, 2 shifts, 1 or and the 8-byte store at r1 - 8 |
