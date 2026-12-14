scene | variant | n | FPS | median ms | 10% low | 1% low | CPU% allowed | GPU% | MB | watched writes/frame | write-back CPU ms | write-back GPU ms
---|---|---|---|---|---|---|---|---|---|---|---|---
gpu | before | 10 | 178.8 | 5.493 | 159.1 | 138.1 | 96 | 99 | 1081 | 1.1 | 0.0802 | 0.1115
gpu | after | 10 | 179.2 | 5.485 | 160.6 | 140.8 | 96 | 99 | 1080 | 1.1 | 0.0765 | 0.1104
gpu | after/before % |  | +0.3% |  | +0.9% | +1.9%

lows more than 2% worse: none

checks gpu: before [(('the',), ())] | after [(('the',), ())]
