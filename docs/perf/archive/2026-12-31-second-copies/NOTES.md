# Second copies on their titles' own code (2026-12-31)

The second copies of functions that already have a native, each compared on its own address. No new native code and no
timing.

- `d3d_tdu_check.txt`: `host_d3d_limit_bench_tdu <image> check`; rows 82686808 to 826869D8, the eight sampler setters.
  AddressU / V / W have the same instructions as the first copies. MipFilter, TrilinearThreshold, HGradientExpAdjust,
  VGradientExpAdjust and SetSamplerForceBorderWToMax fold the 1024 of the fetch constants into the load and store offset.
- `own_tdu.txt`: `xdk_own_code_tests_tdu`; 8265D0C0 (mbtowc), the same instructions as 8265D078.
- `qsort_splitsecond.txt`, `qsort_burnoutparadise.txt`: `xdk_crt_qsort_tests <title>`; 980C6E60 and 8885CFB8. They
  differ from their module's first copy in their call targets.

The build was 0.1.1576 (e673d0982) with changes not yet on main; none touches the sources of these natives, so the proofs
give 0.1.1576.
