scene | variant | n | FPS | median ms | 10% low | 1% low | CPU% allowed | GPU% | MB | watched writes/frame | write-back CPU ms | write-back GPU ms
---|---|---|---|---|---|---|---|---|---|---|---|---
gpu | before | 10 | 454.0 | 2.191 | 434.9 | 379.9 | 92 | 21 | 1131 | 1.1 | 0.0741 | 0.0591
gpu | after | 10 | 459.4 | 2.177 | 440.7 | 417.8 | 92 | 21 | 1131 | 1.1 | 0.0729 | 0.0592
gpu | after/before % |  | +1.2% |  | +1.3% | +10.0%

lows more than 2% worse: none

checks gpu: before [(('the',), ())] | after [(('the',), ())]
