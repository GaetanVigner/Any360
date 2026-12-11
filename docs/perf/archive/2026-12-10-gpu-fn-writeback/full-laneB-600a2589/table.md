scene | variant | n | FPS | median ms | 10% low | 1% low | CPU% allowed | GPU% | MB | watched writes/frame | write-back CPU ms | write-back GPU ms
---|---|---|---|---|---|---|---|---|---|---|---|---
city | before | 5 | 169.3 | 5.956 | 151.9 | 134.5 | 64 | 100 | 1005 | 63.9 | 0.0464 | 0.0378
city | after | 5 | 169.2 | 5.966 | 151.9 | 134.1 | 64 | 100 | 1006 | 1.0 | 0.0312 | 0.0376
city | after/before % (means) |  | -0.0% |  | -0.0% | -0.3%
city | after/before % (medians of runs) |  | +0.1% |  | +0.1% | +0.1%
exports | before | 5 | 90.6 | 10.976 | 82.1 | 75.9 | 64 | 77 | 1214 | 64.0 | 0.0452 | 0.0770
exports | after | 5 | 93.4 | 10.686 | 86.6 | 79.6 | 64 | 77 | 1198 | 1.0 | 0.0382 | 0.0808
exports | after/before % (means) |  | +3.1% |  | +5.4% | +4.9%
exports | after/before % (medians of runs) |  | +3.3% |  | +3.5% | +5.2%
exports-stream | before | 5 | 110.9 | 9.006 | 109.6 | 104.8 | 64 | 78 | 1036 | 65.2 | 0.0466 | 0.0836
exports-stream | after | 5 | 112.6 | 8.964 | 108.9 | 105.0 | 63 | 80 | 1039 | 2.9 | 0.0510 | 0.0626
exports-stream | after/before % (means) |  | +1.5% |  | -0.6% | +0.2%
exports-stream | after/before % (medians of runs) |  | +2.3% |  | +0.7% | +4.8%
gpu | before | 5 | 181.5 | 5.428 | 167.6 | 150.3 | 97 | 100 | 1094 | 64.8 | 0.1020 | 0.1212
gpu | after | 5 | 181.1 | 5.432 | 167.7 | 150.7 | 96 | 100 | 1095 | 1.1 | 0.0742 | 0.1202
gpu | after/before % (means) |  | -0.2% |  | +0.1% | +0.3%
gpu | after/before % (medians of runs) |  | -0.1% |  | +0.8% | +0.3%
hdr | before | 5 | 58.3 | 17.198 | 56.1 | 53.2 | 55 | 100 | 1320 | 63.9 | 0.0748 | 0.0606
hdr | after | 5 | 58.3 | 17.200 | 56.1 | 53.3 | 55 | 100 | 1320 | 1.0 | 0.0618 | 0.0608
hdr | after/before % (means) |  | +0.0% |  | -0.1% | +0.2%
hdr | after/before % (medians of runs) |  | +0.0% |  | +0.0% | -0.2%
jobs | before | 5 | 169.8 | 5.948 | 152.6 | 135.2 | 65 | 96 | 1007 | 63.9 | 0.0444 | 0.0370
jobs | after | 5 | 169.7 | 5.950 | 152.5 | 134.6 | 63 | 96 | 1008 | 1.0 | 0.0286 | 0.0370
jobs | after/before % (means) |  | -0.0% |  | -0.1% | -0.4%
jobs | after/before % (medians of runs) |  | -0.1% |  | +0.1% | -0.3%
kernel | before | 5 | 169.3 | 5.954 | 152.1 | 134.8 | 65 | 100 | 1005 | 63.9 | 0.0448 | 0.0374
kernel | after | 5 | 169.4 | 5.956 | 151.8 | 134.4 | 63 | 100 | 1004 | 1.0 | 0.0298 | 0.0374
kernel | after/before % (means) |  | +0.1% |  | -0.2% | -0.3%
kernel | after/before % (medians of runs) |  | +0.1% |  | +0.0% | +0.1%
load | before | 5 | 169.8 | 5.948 | 152.8 | 135.2 | 65 | 100 | 1004 | 63.9 | 0.0436 | 0.0370
load | after | 5 | 169.9 | 5.948 | 152.7 | 135.2 | 63 | 100 | 1006 | 1.0 | 0.0284 | 0.0370
load | after/before % (means) |  | +0.0% |  | -0.0% | -0.0%
load | after/before % (medians of runs) |  | +0.0% |  | -0.1% | +0.0%
msaa | before | 5 | 33.8 | 29.440 | 30.9 | 27.7 | 56 | 95 | 1023 | 63.9 | 0.0434 | 0.0416
msaa | after | 5 | 34.1 | 29.274 | 31.3 | 28.3 | 56 | 95 | 1019 | 1.0 | 0.0224 | 0.0408
msaa | after/before % (means) |  | +1.1% |  | +1.4% | +1.9%
msaa | after/before % (medians of runs) |  | +1.2% |  | +1.0% | +0.7%
records | before | 5 | 169.8 | 5.948 | 152.5 | 135.1 | 65 | 100 | 1004 | 63.9 | 0.0446 | 0.0370
records | after | 5 | 169.5 | 5.956 | 152.3 | 134.2 | 64 | 100 | 1005 | 1.0 | 0.0298 | 0.0374
records | after/before % (means) |  | -0.1% |  | -0.1% | -0.6%
records | after/before % (medians of runs) |  | -0.1% |  | +0.0% | -0.6%
stream | before | 5 | 169.6 | 5.946 | 151.4 | 133.3 | 66 | 100 | 1011 | 79.6 | 0.0440 | 0.0370
stream | after | 5 | 169.5 | 5.962 | 151.9 | 134.2 | 64 | 100 | 1011 | 2.0 | 0.0288 | 0.0370
stream | after/before % (means) |  | -0.0% |  | +0.3% | +0.7%
stream | after/before % (medians of runs) |  | -0.1% |  | +0.0% | +1.5%
xdk | before | 5 | 169.9 | 5.950 | 152.7 | 135.3 | 65 | 100 | 1005 | 63.9 | 0.0434 | 0.0370
xdk | after | 5 | 169.8 | 5.952 | 152.3 | 134.7 | 63 | 100 | 1006 | 1.0 | 0.0286 | 0.0370
xdk | after/before % (means) |  | -0.1% |  | -0.3% | -0.4%
xdk | after/before % (medians of runs) |  | +0.0% |  | -0.1% | -0.2%
xma | before | 5 | 169.8 | 5.930 | 151.9 | 134.5 | 65 | 100 | 1011 | 63.9 | 0.0436 | 0.0370
xma | after | 5 | 169.7 | 5.952 | 152.2 | 134.5 | 65 | 100 | 1011 | 1.0 | 0.0288 | 0.0370
xma | after/before % (means) |  | -0.1% |  | +0.2% | -0.0%
xma | after/before % (medians of runs) |  | +0.0% |  | +0.2% | -0.3%

lows more than 2% worse: none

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
