# Limits: guest fibers

Bound = the least any implementation does on this host, measured in the same run (host_guest_fibers_tests): a bare
Windows fiber switch, plus the copy out and in of the guest register file a switch keeps (2688 B; the ABI's
non-volatile set, 1616 B, costs the same). The title's own SwitchToFiber has no time: recompiled, it does not switch.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---:|---:|---|
| XapiSwitchToFiber | a switch, stack pointer call stubbed | 73.3 | 56.6 | bare host fiber switch 23.1 + the register file copied out and in; 1.30x |
