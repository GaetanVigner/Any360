# Limits: XAPI CreateFiber and ConvertThreadToFiber

Bound = the least any implementation does, measured in the same runs (host_xapi_fiber_create_tests --bench, lane B,
host_xapi_fiber_create_run_laneB_*.txt): the callees through the same function pointers to the same stand-ins
(the allocator, and MmCreateKernelStack for CreateFiber), the loads the function needs and every guest byte it writes
(its frame, the 2640-byte structure's words, CreateFiber's 80 zeroed bytes, the thread's fiber word), with no check
of its inputs. Any360 (ns) = the best native run of the ten (lanes A and B). Against the callees alone
(calls_only_bound/: 6.4 ns ConvertThreadToFiber, 7.7 ns CreateFiber) the natives are 2.2-2.3x, an open row: the
difference is the guest bytes every implementation writes.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| CreateFiber (forza2) | through the ABI | 17.24 | 13.68 | stand-in allocator + kernel stack calls, frame, structure and 80 zeroed bytes; native/bound 1.26-1.33x (callees alone 7.7 ns: 2.3x) |
| CreateFiber (farcry3) | through the ABI | 17.22 | 13.65 | the same; native/bound 1.23-1.28x (callees alone 7.7 ns: 2.3x) |
| ConvertThreadToFiber (forza2) | through the ABI | 13.37 | 10.55 | stand-in allocator call, frame (lr, r30, r31, back chain), 4 structure words, the thread's fiber word; native/bound 1.28-1.34x (callees alone 6.4 ns: 2.2x) |
| ConvertThreadToFiber (farcry3) | through the ABI | 13.48 | 10.55 | the same; native/bound 1.26-1.30x (callees alone 6.4 ns: 2.2x) |
