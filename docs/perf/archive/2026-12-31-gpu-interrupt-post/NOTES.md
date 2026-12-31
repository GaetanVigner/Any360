# GPU interrupts posted: XDK D3D's fence with its acknowledged interrupt

`host_rexglue_tests` through the binding's ring: the fence as `FenceWords` writes it (scratch value, wait, predicated
INTERRUPT, 0x45E, wait for the callback's acknowledgement at 0), one or two in a row, a callback that acknowledges at
once or after 300 us of work; the time from the write-pointer kick to the MEM_WRITE after the fences. 301 kicks a
case. Draws 50: fifty alpha-blended quads over 320x180 (render scale 2, MSAA 4x) before the fences, their passed
samples read back by an occlusion query (2,867,512 on both cards; one read of one run came before the query landed).
Wait "sleeping": spin off; "spinning": the default without vsync. RTX 5070 Ti and the Radeon iGPU, a machine shared
with other builds and tests, each run under the machine lock.

"before" is main with `rexglue.cpp` and `graphics.h` as they were before 0.1.1575 (the command path waits in
`Raise`); "after" is 0.1.1575. Times in us. Each row: the median of the runs' medians and the range of their 99th
centiles (three runs unless said).

## The binding's default (`writes_after_draws` off)

The interrupt is raised in stream order by the command processor: the draws are not waited for.

| card | wait | draws | fences | work (us) | before median | before 99th | after median | after 99th |
|---|---|---|---|---|---|---|---|---|
| NVIDIA | sleeping | 0 | 1 | 0 | 21 | 45-48 | 19 | 43-46 |
| NVIDIA | sleeping | 0 | 2 | 0 | 35 | 68-110 | 19 | 63-65 |
| NVIDIA | sleeping | 0 | 1 | 300 | 320 | 351-657 | 319 | 341-383 |
| NVIDIA | sleeping | 0 | 2 | 300 | 634 | 2644-2694 | 631 | 955-2814 |
| NVIDIA | sleeping | 50 | 1 | 0 | 28 | 54-76 | 21 | 49-59 |
| NVIDIA | sleeping | 50 | 2 | 0 | 40 | 63-76 | 21 | 50-66 |
| NVIDIA | sleeping | 50 | 1 | 300 | 327 | 408-519 | 325 | 344-451 |
| NVIDIA | sleeping | 50 | 2 | 300 | 640 | 2756-2812 | 634 | 659-2848 |
| NVIDIA | spinning | 0 | 1 | 0 | 20 | 42-55 | 17 | 46-73 |
| NVIDIA | spinning | 0 | 2 | 0 | 32 | 55-72 | 19 | 54-58 |
| NVIDIA | spinning | 0 | 1 | 300 | 318 | 341-519 | 315 | 332-418 |
| NVIDIA | spinning | 0 | 2 | 300 | 631 | 2508-2916 | 616 | 647-1349 |
| NVIDIA | spinning | 50 | 1 | 0 | 26 | 71-95 | 20 | 50-183 |
| NVIDIA | spinning | 50 | 2 | 0 | 39 | 69-108 | 22 | 55-182 |
| NVIDIA | spinning | 50 | 1 | 300 | 327 | 350-621 | 320 | 339-497 |
| NVIDIA | spinning | 50 | 2 | 300 | 639 | 708-2863 | 620 | 702-2836 |
| Radeon | sleeping | 0 | 1 | 0 | 27 | 60-3775 | 24 | 81-288 |
| Radeon | sleeping | 0 | 2 | 0 | 37 | 74-123 | 32 | 67-67 |
| Radeon | sleeping | 0 | 1 | 300 | 333 | 668-2582 | 331 | 597-2698 |
| Radeon | sleeping | 0 | 2 | 300 | 651 | 3186-5232 | 653 | 3082-5245 |
| Radeon | sleeping | 50 | 1 | 0 | 38 | 59-77 | 33 | 66-471 |
| Radeon | sleeping | 50 | 2 | 0 | 52 | 90-1041 | 40 | 77-445 |
| Radeon | sleeping | 50 | 1 | 300 | 340 | 615-2349 | 338 | 547-3028 |
| Radeon | sleeping | 50 | 2 | 300 | 658 | 3264-5459 | 658 | 4103-5153 |
| Radeon | spinning | 0 | 1 | 0 | 27 | 56-154 (5 runs) | 24 | 50-221 (5 runs) |
| Radeon | spinning | 0 | 2 | 0 | 41 | 82-248 (5 runs) | 29 | 71-131 (5 runs) |
| Radeon | spinning | 0 | 1 | 300 | 333 | 515-2550 (5 runs) | 322 | 613-2303 (5 runs) |
| Radeon | spinning | 0 | 2 | 300 | 653 | 3017-5233 (5 runs) | 628 | 3225-5506 (5 runs) |
| Radeon | spinning | 50 | 1 | 0 | 37 | 59-144 (5 runs) | 32 | 52-135 (5 runs) |
| Radeon | spinning | 50 | 2 | 0 | 52 | 96-2516 (5 runs) | 35 | 65-466 (5 runs) |
| Radeon | spinning | 50 | 1 | 300 | 341 | 361-2416 (5 runs) | 332 | 382-754 (5 runs) |
| Radeon | spinning | 50 | 2 | 300 | 659 | 3131-4869 (5 runs) | 636 | 3576-6857 (5 runs) |

## `writes_after_draws` on: the interrupt raised once the batch has run

The interrupt and the write after the fences wait for the GPU's batch, so both come from the completion side.

| card | wait | draws | fences | work (us) | before median | before 99th | after median | after 99th |
|---|---|---|---|---|---|---|---|---|
| NVIDIA | sleeping | 0 | 1 | 0 | 43 | 85-159 | 37 | 68-608 |
| NVIDIA | sleeping | 0 | 2 | 0 | 65 | 322-434 | 54 | 94-133 |
| NVIDIA | sleeping | 0 | 1 | 300 | 343 | 528-700 | 336 | 379-580 |
| NVIDIA | sleeping | 0 | 2 | 300 | 668 | 2783-3232 | 654 | 781-2903 |
| NVIDIA | sleeping | 50 | 1 | 0 | 113 | 515-1057 | 98 | 508-924 |
| NVIDIA | sleeping | 50 | 2 | 0 | 141 | 382-3148 | 120 | 400-2543 |
| NVIDIA | sleeping | 50 | 1 | 300 | 414 | 536-2088 | 406 | 557-680 |
| NVIDIA | sleeping | 50 | 2 | 300 | 732 | 2279-3043 | 721 | 2767-3032 |
| NVIDIA | spinning | 0 | 1 | 0 | 31 | 296-1386 | 27 | 90-353 |
| NVIDIA | spinning | 0 | 2 | 0 | 43 | 255-459 | 34 | 244-1968 |
| NVIDIA | spinning | 0 | 1 | 300 | 329 | 1078-1241 | 324 | 392-1222 |
| NVIDIA | spinning | 0 | 2 | 300 | 642 | 2818-3002 | 623 | 688-2919 |
| NVIDIA | spinning | 50 | 1 | 0 | 89 | 1071-1820 | 82 | 686-1240 |
| NVIDIA | spinning | 50 | 2 | 0 | 103 | 267-3069 | 83 | 241-2899 |
| NVIDIA | spinning | 50 | 1 | 300 | 386 | 547-2638 | 383 | 510-618 |
| NVIDIA | spinning | 50 | 2 | 300 | 702 | 2643-3000 | 683 | 2192-2816 |
| Radeon | sleeping | 0 | 1 | 0 | 52 | 222-5522 | 48 | 96-111 |
| Radeon | sleeping | 0 | 2 | 0 | 83 | 212-449 | 70 | 154-498 |
| Radeon | sleeping | 0 | 1 | 300 | 362 | 2953-3516 | 351 | 2541-5009 |
| Radeon | sleeping | 0 | 2 | 300 | 694 | 5775-5933 | 683 | 3230-5503 |
| Radeon | sleeping | 50 | 1 | 0 | 165 | 3207-5680 | 142 | 1692-5250 |
| Radeon | sleeping | 50 | 2 | 0 | 192 | 498-5149 | 164 | 385-5123 |
| Radeon | sleeping | 50 | 1 | 300 | 468 | 4056-5686 | 443 | 840-4958 |
| Radeon | sleeping | 50 | 2 | 300 | 797 | 5540-9108 | 781 | 3345-6564 |
| Radeon | spinning | 0 | 1 | 0 | 40 | 112-298 | 36 | 118-179 |
| Radeon | spinning | 0 | 2 | 0 | 57 | 104-511 | 37 | 121-234 |
| Radeon | spinning | 0 | 1 | 300 | 343 | 739-3114 | 334 | 569-765 |
| Radeon | spinning | 0 | 2 | 300 | 665 | 3288-5428 | 641 | 3295-5807 |
| Radeon | spinning | 50 | 1 | 0 | 141 | 1637-3456 | 130 | 1652-5733 |
| Radeon | spinning | 50 | 2 | 0 | 161 | 415-571 | 133 | 543-3216 |
| Radeon | spinning | 50 | 1 | 300 | 445 | 825-3968 | 430 | 817-3385 |
| Radeon | spinning | 50 | 2 | 300 | 758 | 6328-7326 | 740 | 5892-6744 |

## Posted without the wake-up (sleeping wait, default binding)

The tree with the interrupt posted and no `GuestProgress` after its callback:

| card | wait | draws | fences | work (us) | nowake median | nowake 99th |
|---|---|---|---|---|---|---|
| NVIDIA | sleeping | 0 | 1 | 0 | 21 | 3011-3017 |
| NVIDIA | sleeping | 0 | 2 | 0 | 16 | 4018-4029 |
| NVIDIA | sleeping | 0 | 1 | 300 | 2002 | 3362-4169 |
| NVIDIA | sleeping | 0 | 2 | 300 | 3096 | 6026-6506 |
| NVIDIA | sleeping | 50 | 1 | 0 | 364 | 1429-2990 |
| NVIDIA | sleeping | 50 | 2 | 0 | 38 | 2993-3003 |
| NVIDIA | sleeping | 50 | 1 | 300 | 521 | 2936-3332 |
| NVIDIA | sleeping | 50 | 2 | 300 | 2007 | 3879-5906 |
| Radeon | sleeping | 0 | 1 | 0 | 26 | 15977-16015 |
| Radeon | sleeping | 0 | 2 | 0 | 34 | 16021-16028 |
| Radeon | sleeping | 0 | 1 | 300 | 350 | 16026-16070 |
| Radeon | sleeping | 0 | 2 | 300 | 15814 | 30988-31489 |
| Radeon | sleeping | 50 | 1 | 0 | 40 | 7697-7747 |
| Radeon | sleeping | 50 | 2 | 0 | 44 | 7770-16000 |
| Radeon | sleeping | 50 | 1 | 300 | 362 | 7752-7901 |
| Radeon | sleeping | 50 | 2 | 300 | 7626 | 16028-17697 |

## Reading

- Medians: after is at or below before in every row of both settings but one (default, Radeon, sleeping, no draws,
  2 fences, 300 us: 651 and 653 us).
- 99th centiles (the third worst of 301) swing between runs by several ms on both sides; no difference between
  before and after stands out from that.
- Every interrupt acknowledged once, none found wrong.
- Without the wake-up a sleeping wait slept on: 99th centiles of 3-6 ms on NVIDIA and 8-31 ms on the Radeon.
- What wakes the second wait when the interrupt is raised behind the batch (read in the code): `AfterDraws` calls
  `NotifyProgress` after its action, and the action was the callback itself, waited for. Posted, that notification
  fires before the callback; the `GuestProgress` after the callback's return takes its place.
