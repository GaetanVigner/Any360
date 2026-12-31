# XAPI over one kernel call: the natives lower r1 like the titles' code

The natives of `any360/xdk/xapi_kernel.h` now lower r1 by the frame the title's function takes, and
`xdk_xapi_kernel_tests` compares r1 and the back chain at each import.

- `results.txt`: every title's own function against the native, 6,000 inputs each, 284 functions, 0 different
  (7,934,835 checks, 0 failing). These rows replace the proofs made before the frames.
- For GetCurrentThreadId, XPhysicalFree and XGetOverlappedExtendedError (not to be bound, slower than the titles'
  code) the test compares the registers and memory the function leaves; they call no import that would see a frame.
- `times/xapi-*.txt`: `xdk_xapi_kernel_bench`, the title's function against the native called directly, best of 25,
  two rounds, 0 B a call.
- `times/binding-*.txt`: `host_xdk_xapi_tests --bench`, the bound handler against the native called directly, over
  imports that do nothing: within 0.35 ns. A bound call is the direct time and that: the 16 handlers stay above 1x.
