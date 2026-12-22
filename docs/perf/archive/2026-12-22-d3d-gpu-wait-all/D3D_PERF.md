# D3D GPU wait: processor a wait, spinning (the title) against the native (sleeping), lane A

From xdk_d3d_wait_forms_tests --bench (bench/), medians over the runs. ns of the waiting thread's processor time a wait.

| Case | Title (ns) | Any360 (ns) | Any360 allocated | Speed |
|---|---:|---:|---|---:|
| D3dGpuWaitStep processor a wait, stop form, GPU 100 us | 100515 | 4080 |  | 25x |
| D3dGpuWaitStep processor a wait, stop form, GPU 1000 us | 1001900 | 4560 |  | 220x |
| D3dGpuWaitStep processor a wait, stop form, GPU 5000 us | 4993135 | 6725 |  | 742x |
| D3dGpuWaitStep processor a wait, retry form, GPU 100 us | 100625 | 4040 |  | 25x |
| D3dGpuWaitStep processor a wait, retry form, GPU 1000 us | 1000820 | 4530 |  | 221x |
| D3dGpuWaitStep processor a wait, retry form, GPU 5000 us | 4998440 | 6640 |  | 753x |
| D3dGpuWaitStep processor a wait, word form, GPU 100 us | 100600 | 4055 |  | 25x |
| D3dGpuWaitStep processor a wait, word form, GPU 1000 us | 1001065 | 4665 |  | 215x |
| D3dGpuWaitStep processor a wait, word form, GPU 5000 us | 4995145 | 6795 |  | 735x |
| D3dGpuWaitStep processor a wait, caller form (2005), GPU 100 us | 100615 | 3955 |  | 25x |
| D3dGpuWaitStep processor a wait, caller form (2005), GPU 1000 us | 1000810 | 4545 |  | 220x |
| D3dGpuWaitStep processor a wait, caller form (2005), GPU 5000 us | 4995305 | 6635 |  | 753x |
