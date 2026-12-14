scene | variant | n | FPS | median ms | 10% low | 1% low | CPU% allowed | GPU% | MB | watched writes/frame | write-back CPU ms | write-back GPU ms
---|---|---|---|---|---|---|---|---|---|---|---|---
city | before | 5 | 668.9 | 1.450 | 596.0 | 537.3 | 75 | 15 | 1054 | 1.0 | 0.0254 | 0.0120
city | after | 5 | 719.6 | 1.366 | 661.8 | 576.1 | 77 | 16 | 1053 | 1.0 | 0.0278 | 0.0120
city | after/before % |  | +7.6% |  | +11.0% | +7.2%
exports | before | 5 | 173.6 | 5.736 | 165.4 | 154.7 | 50 | 42 | 1121 | 1.7 | 0.0230 | 0.0120
exports | after | 5 | 173.0 | 5.756 | 164.8 | 154.9 | 50 | 41 | 1120 | 1.7 | 0.0240 | 0.0120
exports | after/before % |  | -0.3% |  | -0.4% | +0.1%
exports-stream | before | 5 | 256.3 | 3.862 | 241.3 | 224.6 | 54 | 39 | 1075 | 3.4 | 0.0210 | 0.0130
exports-stream | after | 5 | 251.0 | 3.954 | 235.1 | 219.0 | 52 | 38 | 1075 | 3.4 | 0.0242 | 0.0130
exports-stream | after/before % |  | -2.1% |  | -2.6% | -2.5%
gpu | before | 5 | 452.1 | 2.206 | 435.7 | 395.4 | 91 | 21 | 1131 | 1.1 | 0.0680 | 0.0590
gpu | after | 5 | 464.6 | 2.146 | 447.0 | 417.2 | 92 | 21 | 1131 | 1.1 | 0.0704 | 0.0590
gpu | after/before % |  | +2.8% |  | +2.6% | +5.5%
hdr | before | 5 | 645.9 | 1.518 | 592.9 | 522.7 | 76 | 37 | 1351 | 1.0 | 0.0452 | 0.0260
hdr | after | 5 | 641.6 | 1.534 | 588.8 | 521.7 | 75 | 37 | 1351 | 1.0 | 0.0476 | 0.0260
hdr | after/before % |  | -0.7% |  | -0.7% | -0.2%
jobs | before | 5 | 659.3 | 1.492 | 604.0 | 537.1 | 71 | 13 | 1056 | 1.0 | 0.0248 | 0.0120
jobs | after | 5 | 636.1 | 1.540 | 577.5 | 515.8 | 70 | 12 | 1056 | 1.0 | 0.0270 | 0.0120
jobs | after/before % |  | -3.5% |  | -4.4% | -4.0%
kernel | before | 5 | 667.8 | 1.462 | 604.8 | 550.2 | 75 | 15 | 1054 | 1.0 | 0.0254 | 0.0120
kernel | after | 5 | 694.5 | 1.418 | 638.2 | 578.0 | 76 | 16 | 1054 | 1.0 | 0.0272 | 0.0120
kernel | after/before % |  | +4.0% |  | +5.5% | +5.0%
load | before | 5 | 725.6 | 1.348 | 658.9 | 608.3 | 76 | 17 | 1053 | 1.0 | 0.0250 | 0.0120
load | after | 5 | 694.3 | 1.410 | 629.6 | 557.7 | 76 | 15 | 1053 | 1.0 | 0.0270 | 0.0120
load | after/before % |  | -4.3% |  | -4.4% | -8.3%
msaa | before | 5 | 552.6 | 1.808 | 485.2 | 435.9 | 79 | 45 | 1108 | 1.0 | 0.0274 | 0.0130
msaa | after | 5 | 536.8 | 1.864 | 472.1 | 424.0 | 78 | 44 | 1110 | 1.0 | 0.0296 | 0.0130
msaa | after/before % |  | -2.9% |  | -2.7% | -2.7%
records | before | 5 | 720.2 | 1.380 | 656.0 | 593.0 | 79 | 16 | 1055 | 1.0 | 0.0242 | 0.0120
records | after | 5 | 723.1 | 1.374 | 663.4 | 622.2 | 78 | 16 | 1054 | 1.0 | 0.0254 | 0.0122
records | after/before % |  | +0.4% |  | +1.1% | +4.9%
stream | before | 5 | 717.5 | 1.370 | 653.8 | 587.5 | 77 | 17 | 1054 | 2.0 | 0.0294 | 0.0120
stream | after | 5 | 700.0 | 1.398 | 637.5 | 536.6 | 76 | 17 | 1055 | 2.0 | 0.0320 | 0.0120
stream | after/before % |  | -2.4% |  | -2.5% | -8.7%
xdk | before | 5 | 707.4 | 1.390 | 653.8 | 582.1 | 79 | 16 | 1053 | 1.0 | 0.0252 | 0.0120
xdk | after | 5 | 709.3 | 1.394 | 658.6 | 621.8 | 77 | 16 | 1054 | 1.0 | 0.0270 | 0.0120
xdk | after/before % |  | +0.3% |  | +0.7% | +6.8%
xma | before | 5 | 682.7 | 1.436 | 623.6 | 534.6 | 77 | 15 | 1060 | 1.0 | 0.0258 | 0.0120
xma | after | 5 | 702.0 | 1.392 | 639.3 | 570.0 | 77 | 16 | 1060 | 1.0 | 0.0278 | 0.0120
xma | after/before % |  | +2.8% |  | +2.5% | +6.6%

lows more than 2% worse: ['exports-stream p10 -2.6%', 'exports-stream p1 -2.5%', 'jobs p10 -4.4%', 'jobs p1 -4.0%', 'load p10 -4.4%', 'load p1 -8.3%', 'msaa p10 -2.7%', 'msaa p1 -2.7%', 'stream p10 -2.5%', 'stream p1 -8.7%']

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
