# FSR 1 on the N100 (Intel ADL-N, 24 EU, Mesa ANV), 2026-12-12

Branch fsr-n100 = fsr1-study rebased on origin/main (Any360 0.1.727). GPU tests built in WSL Ubuntu 20.04
(clang-20, `scripts/build.sh <snapshot> gfx`) and run on the owner's NAS in a throwaway any360-stream container
(`scripts/run-n100.sh gfx`, 600 s / 300 s caps). No game launch (owner: build and bench only). No host reboot
(uptime 3 days 9:47 before, 9:48 after); host at 88 C before the run. Raw output: runs/gfx/n100-gfx.txt.

## gfx_render_tests (FSR lines)

| Case | Inside the quadrants wrong | Edge distance FSR 1 | Edge distance linear blit |
|---|---|---|---|
| 64x64 -> 128x128 | 0 of 13456 | 46085 | 65408 |
| 64x64 -> 96x96 | 0 of 7569 | 17251 | 32964 |

Same as NVIDIA and Radeon (46086 / 17251; linear 65408 / 32968). The program then died with SIGFPE (exit 136,
"dumped core") right after the capture-replay test, in the ALU opcode section that follows it: not an FSR test
(those passed earlier), not investigated here.

## gfx_fsr_bench, 1280x720 input, 300 frames a case

| Output | Linear blit ms | FSR 1 ms | Extra ms | FSR images MB |
|---|---|---|---|---|
| 1280x800 | 0.353 | 7.812 | +7.459 | 7.8 |
| 1920x1080 | 0.786 | 16.299 | +15.514 | 15.8 |
| 2560x1440 | 1.226 | 25.149 | +23.923 | 28.1 |
| 3840x2160 | 2.591 | 57.724 | +55.133 | 63.3 |

No hang (it hung on the Windows Radeon). FSR at 1080p is 21x the blit and about 200x the RTX 5070 Ti's 0.082 ms.
