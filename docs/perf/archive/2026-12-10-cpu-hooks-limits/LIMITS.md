# Limits: runtime hooks

Bound = the least any implementation does on this host, measured in the same run: for a reservation section one plain
load and one locked compare and swap on the guest word (`cpu_reservation_bench`, BoundAdd / BoundCas); for a thread
moving between processors on a host with fewer than 6, the system's hint alone. Ceiling = original / bound.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| Reservation section, atomic add (lwarx / addi / stwcx.) | 1 thread(s), without the global lock | 2.9 | 2.3 | one load + one locked cmpxchg; ceiling 7.9x |
| Reservation section, atomic add (lwarx / addi / stwcx.) | 2 thread(s), without the global lock | 25.5 | 21.0 | the cache line's transfer between cores; ceiling 2.2x |
| Reservation section, atomic add (lwarx / addi / stwcx.) | 4 thread(s), without the global lock | 69.5 | 50.7 | the cache line's transfer between cores; ceiling 3.3x |
| Reservation section, compare and swap (ld, ldarx / cmpd / stdcx.) | 1 thread(s), without the global lock | 4.1 | 1.9 | one load + one locked cmpxchg; ceiling 11.2x |
| Reservation section, compare and swap (ld, ldarx / cmpd / stdcx.) | 2 thread(s), without the global lock | 19.7 | 15.0 | the cache line's transfer between cores; ceiling 3.3x |
| Reservation section, compare and swap (ld, ldarx / cmpd / stdcx.) | 4 thread(s), without the global lock | 40.2 | 35.3 | the cache line's transfer between cores; ceiling 5.1x |
| KeSetAffinityThread | on itself, fewer than 6 processors, moving (the system's hint) | 388.3 | 377.8 | one SetThreadIdealProcessor; the console runtime logs a warning instead |
| mftb (time base) | one read, the host's clock under both | 16.65 | 7.09 | the time stamp counter read alone (rdtsc); ceiling 2.35x |
