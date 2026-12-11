scene | variant | n | FPS | median ms | 10% low | 1% low | CPU% allowed | GPU% | MB | watched writes/frame | write-back CPU ms | write-back GPU ms
---|---|---|---|---|---|---|---|---|---|---|---|---
city | before | 5 | 552.5 | 1.796 | 518.2 | 458.8 | 79 | 13 | 1068 | 64.0 | 0.0530 | 0.0124
city | after | 5 | 573.1 | 1.730 | 529.5 | 480.6 | 75 | 14 | 1069 | 1.0 | 0.0266 | 0.0122
city | after/before % (means) |  | +3.7% |  | +2.2% | +4.7%
city | after/before % (medians of runs) |  | +3.6% |  | +2.2% | +2.3%
exports | before | 5 | 140.9 | 6.978 | 130.9 | 107.5 | 50 | 35 | 1136 | 67.5 | 0.0454 | 0.0128
exports | after | 5 | 144.4 | 6.800 | 134.0 | 108.4 | 50 | 35 | 1138 | 1.2 | 0.0304 | 0.0124
exports | after/before % (means) |  | +2.5% |  | +2.3% | +0.9%
exports | after/before % (medians of runs) |  | +4.5% |  | +6.8% | +12.3%
exports-stream | before | 5 | 217.9 | 4.574 | 207.4 | 192.9 | 54 | 34 | 1086 | 70.8 | 0.0370 | 0.0130
exports-stream | after | 5 | 222.1 | 4.462 | 207.7 | 184.0 | 51 | 34 | 1087 | 3.0 | 0.0256 | 0.0130
exports-stream | after/before % (means) |  | +2.0% |  | +0.1% | -4.6%
exports-stream | after/before % (medians of runs) |  | +1.2% |  | -0.7% | -2.8%
gpu | before | 5 | 400.4 | 2.496 | 385.2 | 371.0 | 93 | 18 | 1146 | 64.8 | 0.1498 | 0.0630
gpu | after | 5 | 404.3 | 2.470 | 387.1 | 368.3 | 92 | 18 | 1147 | 1.1 | 0.0726 | 0.0630
gpu | after/before % (means) |  | +1.0% |  | +0.5% | -0.7%
gpu | after/before % (medians of runs) |  | +1.1% |  | +0.7% | +0.0%
hdr | before | 5 | 547.3 | 1.810 | 512.9 | 483.9 | 77 | 31 | 1368 | 63.9 | 0.0884 | 0.0260
hdr | after | 5 | 557.2 | 1.766 | 517.8 | 494.7 | 77 | 32 | 1368 | 1.0 | 0.0440 | 0.0260
hdr | after/before % (means) |  | +1.8% |  | +1.0% | +2.2%
hdr | after/before % (medians of runs) |  | +2.2% |  | +1.4% | +1.4%
jobs | before | 5 | 570.0 | 1.734 | 535.4 | 513.1 | 74 | 11 | 1069 | 63.9 | 0.0524 | 0.0130
jobs | after | 5 | 583.9 | 1.700 | 547.8 | 521.6 | 72 | 12 | 1070 | 1.0 | 0.0248 | 0.0130
jobs | after/before % (means) |  | +2.4% |  | +2.3% | +1.7%
jobs | after/before % (medians of runs) |  | +3.0% |  | +2.5% | +1.0%
kernel | before | 5 | 560.6 | 1.780 | 531.1 | 463.1 | 78 | 13 | 1068 | 63.9 | 0.0528 | 0.0120
kernel | after | 5 | 584.9 | 1.692 | 544.6 | 515.1 | 77 | 13 | 1067 | 1.0 | 0.0264 | 0.0120
kernel | after/before % (means) |  | +4.3% |  | +2.5% | +11.2%
kernel | after/before % (medians of runs) |  | +5.0% |  | +3.0% | +3.4%
load | before | 5 | 568.0 | 1.746 | 531.0 | 505.3 | 78 | 16 | 1067 | 63.9 | 0.0530 | 0.0130
load | after | 5 | 587.3 | 1.684 | 546.4 | 529.0 | 76 | 16 | 1066 | 1.0 | 0.0252 | 0.0130
load | after/before % (means) |  | +3.4% |  | +2.9% | +4.7%
load | after/before % (medians of runs) |  | +2.3% |  | +1.9% | +1.8%
msaa | before | 5 | 364.7 | 2.714 | 341.3 | 302.7 | 70 | 38 | 1104 | 63.9 | 0.0452 | 0.0140
msaa | after | 5 | 367.7 | 2.678 | 338.4 | 301.4 | 68 | 38 | 1102 | 1.0 | 0.0254 | 0.0138
msaa | after/before % (means) |  | +0.8% |  | -0.9% | -0.4%
msaa | after/before % (medians of runs) |  | +1.5% |  | -0.2% | -2.1%
records | before | 5 | 563.3 | 1.774 | 531.3 | 506.6 | 77 | 13 | 1067 | 63.9 | 0.0464 | 0.0120
records | after | 5 | 599.9 | 1.642 | 558.7 | 535.5 | 75 | 14 | 1068 | 1.0 | 0.0240 | 0.0120
records | after/before % (means) |  | +6.5% |  | +5.2% | +5.7%
records | after/before % (medians of runs) |  | +6.6% |  | +4.6% | +6.2%
stream | before | 5 | 555.8 | 1.784 | 521.4 | 501.7 | 76 | 13 | 1067 | 79.7 | 0.0510 | 0.0120
stream | after | 5 | 581.9 | 1.688 | 536.2 | 501.2 | 76 | 14 | 1069 | 2.0 | 0.0270 | 0.0120
stream | after/before % (means) |  | +4.7% |  | +2.9% | -0.1%
stream | after/before % (medians of runs) |  | +3.6% |  | +2.1% | -1.7%
xdk | before | 5 | 560.6 | 1.786 | 529.3 | 508.9 | 80 | 13 | 1067 | 63.9 | 0.0520 | 0.0120
xdk | after | 5 | 587.4 | 1.678 | 548.9 | 524.5 | 79 | 13 | 1068 | 1.0 | 0.0252 | 0.0120
xdk | after/before % (means) |  | +4.8% |  | +3.7% | +3.1%
xdk | after/before % (medians of runs) |  | +4.7% |  | +3.4% | +5.6%
xma | before | 5 | 565.2 | 1.760 | 531.4 | 496.3 | 80 | 13 | 1073 | 63.9 | 0.0518 | 0.0122
xma | after | 5 | 591.0 | 1.670 | 549.1 | 523.0 | 77 | 13 | 1072 | 1.0 | 0.0252 | 0.0120
xma | after/before % (means) |  | +4.6% |  | +3.3% | +5.4%
xma | after/before % (medians of runs) |  | +5.1% |  | +3.2% | +7.2%

lows more than 2% worse: ['exports-stream p1 -4.6%']

checks city: before [((), ())] | after [((), ())]
checks exports: before [(('the',), ('0/0/0/0',))] | after [(('the',), ('0/0/0/0',))]
checks exports-stream: before [(('the',), ('0/0/0',))] | after [(('the',), ('0/0/0',))]
checks gpu: before [(('the',), ())] | after [(('the',), ())]
checks hdr: before [((), ())] | after [((), ())]
checks jobs: before [((), ())] | after [((), ())]
checks kernel: before [((), ())] | after [((), ())]
checks load: before [((), ())] | after [((), ())]
checks msaa: before [((), ())] | after [((), ())]
checks records: before [((), ())] | after [((), ())]
checks stream: before [((), ())] | after [((), ())]
checks xdk: before [((), ())] | after [((), ())]
checks xma: before [((), ())] | after [((), ())]
