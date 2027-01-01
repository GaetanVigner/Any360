# Alertable delays and APC latency, medians of three runs, before (1 ms slices with the option on) and after

## Alertable KeDelayExecutionThread: original / off / on before / on after

| ms | threads | median ms | p99 ms | processor us a delay |
|--:|--:|---|---|---|
| 1 | 1 | 1.509 / 2.000 / 1.514 / 1.509 | 1.938 / 3.900 / 3.538 / 1.802 | 3.4 / 1.7 / 4.2 / 3.8 |
| 1 | 4 | 1.513 / 2.000 / 1.515 / 1.514 | 1.878 / 3.077 / 1.687 / 1.581 | 2.7 / 1.9 / 3.7 / 3.7 |
| 1 | 16 | 1.510 / 2.000 / 1.509 / 1.514 | 2.729 / 3.412 / 1.720 / 4.195 | 2.3 / 2.3 / 2.6 / 4.1 |
| 2 | 1 | 2.501 / 3.992 / 2.023 / 2.505 | 4.408 / 4.508 / 2.593 / 4.595 | 4.2 / 2.9 / 5.9 / 6.7 |
| 2 | 4 | 2.505 / 3.997 / 2.031 / 2.498 | 3.648 / 5.609 / 3.329 / 3.566 | 3.9 / 3.6 / 5.7 / 4.1 |
| 2 | 16 | 2.033 / 3.997 / 2.038 / 2.034 | 4.611 / 5.200 / 2.970 / 3.879 | 2.8 / 2.5 / 4.1 / 3.9 |
| 5 | 1 | 5.457 / 6.000 / 5.046 / 5.463 | 7.729 / 7.787 / 7.359 / 7.197 | 7.3 / 3.9 / 11.9 / 8.5 |
| 5 | 4 | 5.386 / 6.000 / 5.057 / 5.487 | 7.643 / 8.405 / 7.439 / 8.084 | 4.8 / 4.5 / 11.8 / 7.5 |
| 5 | 16 | 5.102 / 6.000 / 5.070 / 5.073 | 7.991 / 8.742 / 8.513 / 7.706 | 3.1 / 3.8 / 8.7 / 4.7 |
| 16 | 1 | 16.256 / 17.037 / 16.129 / 16.273 | 18.382 / 18.354 / 18.297 / 18.764 | 5.8 / 10.6 / 30.8 / 7.6 |
| 16 | 4 | 16.226 / 17.197 / 16.112 / 16.160 | 18.647 / 19.297 / 18.710 / 18.472 | 5.5 / 12.5 / 25.1 / 6.9 |
| 16 | 16 | 16.216 / 17.270 / 16.091 / 16.206 | 19.494 / 19.334 / 19.142 / 18.843 | 4.1 / 9.7 / 20.7 / 6.1 |

Any360 early ends: 0

## An APC queued during an alertable delay: original / off / on before / on after

| delay ms | latency median us | latency p99 us | max us | processor us a delay | delays no APC ended (of 300) |
|--:|---|---|---|---|---|
| 2 | 9.2 / 511.3 / 474.1 / 5.3 | 29.0 / 1421.3 / 1454.7 / 16.5 | 1200 / 3466 / 1559 / 2115 | 4.0 / 2.7 / 4.6 / 3.0 | 2 / 77 / 67 / 2 |
| 5 | 9.3 / 511.6 / 751.2 / 5.1 | 34.6 / 1738.6 / 1763.5 / 32.0 | 3203 / 3127 / 2738 / 694 | 4.8 / 5.4 / 8.6 / 3.5 | 2 / 10 / 14 / 2 |
| 16 | 10.0 / 512.6 / 833.1 / 5.0 | 33.1 / 1957.2 / 2336.6 / 21.9 | 2186 / 3883 / 5621 / 2013 | 4.2 / 12.8 / 24.5 / 2.9 | 0 / 1 / 1 / 0 |

## 1 pair, the option off and on in turn (`pair1`): latency medians us of the 48 turns of each

| row | lowest | median | highest |
|---|--:|--:|--:|
| condition variable alone (48) | 5.2 | 5.5 | 6.8 |
| NtWaitForSingleObjectEx, off (48) | 6.7 | 7.1 | 8.8 |
| event or armed timer alone (48) | 5.3 | 5.4 | 11.8 |
| NtWaitForSingleObjectEx, on (48) | 6.7 | 7.0 | 15.1 |

## The same, from the four `pair1` runs with the event alone

| row | other turns, median us | slow turns (on above 9 us), median us |
|---|--:|--:|
| condition variable alone | 5.5 | 6.3 |
| NtWaitForSingleObjectEx, off | 7.0 | 8.0 |
| event or armed timer alone | 5.3 | 11.4 |
| event alone | 5.2 | 10.4 |
| NtWaitForSingleObjectEx, on | 7.0 | 13.8 |

turns: 30 and 2
slow {'cv': 6.8, 'event': 9.6, 'off': 8.6, 'timer': 11.1, 'on': 13.5}
slow {'cv': 5.9, 'event': 11.3, 'off': 7.4, 'timer': 11.8, 'on': 14.0}

## The before/after runs (`sys_wait_bench_before*.txt`, `sys_wait_bench_after*.txt`)

| row | other turns, median us | slow turns (on above 9 us), median us |
|---|--:|--:|
| condition variable alone | 5.5 | 6.3 |
| NtWaitForSingleObjectEx, off | 7.0 | 8.1 |
| event or armed timer alone | 5.4 | 11.4 |
| event alone | - | - |
| NtWaitForSingleObjectEx, on | 7.0 | 13.9 |

turns: 43 and 5
slow {'cv': 5.5, 'off': 7.3, 'timer': 7.7, 'on': 13.0}
slow {'cv': 6.7, 'off': 8.1, 'timer': 11.4, 'on': 13.9}
slow {'cv': 5.7, 'off': 7.6, 'timer': 11.7, 'on': 13.9}
slow {'cv': 6.4, 'off': 8.8, 'timer': 11.8, 'on': 12.1}
slow {'cv': 6.3, 'off': 8.1, 'timer': 11.3, 'on': 15.1}

## `jitter`: delays that start 0 to 1 ms apart, medians of three runs, alertable: original / off / on before / on after

| ms | threads | median ms: original / off / on before / on after | p99 ms | processor us a delay |
|--:|--:|---|---|---|
| 1 | 1 | 1.175 / 1.513 / 1.172 / 1.244 | 1.792 / 3.229 / 3.294 / 1.865 | 4.3 / 3.1 / 6.6 / 6.6 |
| 1 | 4 | 1.282 / 1.524 / 1.280 / 1.277 | 4.275 / 3.350 / 1.958 / 2.051 | 2.4 / 2.2 / 2.6 / 3.1 |
| 1 | 16 | 1.605 / 1.832 / 1.598 / 1.610 | 3.904 / 4.079 / 3.363 / 2.810 | 1.8 / 1.5 / 1.9 / 2.4 |
| 2 | 1 | 2.249 / 3.485 / 2.069 / 2.256 | 3.990 / 6.487 / 3.845 / 4.096 | 6.0 / 5.7 / 7.7 / 6.7 |
| 2 | 4 | 2.274 / 3.495 / 2.279 / 2.272 | 3.222 / 5.707 / 3.901 / 3.987 | 2.7 / 3.8 / 4.8 / 3.4 |
| 2 | 16 | 2.360 / 3.580 / 2.344 / 2.351 | 4.990 / 6.556 / 3.753 / 3.861 | 2.1 / 2.7 / 3.4 / 2.8 |
| 5 | 1 | 5.247 / 5.558 / 5.139 / 5.242 | 7.675 / 7.054 / 7.749 / 7.446 | 7.0 / 8.7 / 18.3 / 8.4 |
| 5 | 4 | 5.275 / 5.548 / 5.284 / 5.268 | 8.232 / 7.518 / 8.052 / 7.930 | 4.1 / 5.7 / 9.6 / 5.2 |
| 5 | 16 | 5.287 / 5.579 / 5.307 / 5.295 | 8.241 / 8.539 / 9.111 / 10.033 | 2.4 / 4.1 / 8.3 / 3.2 |
| 16 | 1 | 16.273 / 17.301 / 16.245 / 16.275 | 19.646 / 19.014 / 19.868 / 19.868 | 6.0 / 24.2 / 51.6 / 7.4 |
| 16 | 4 | 16.275 / 17.346 / 16.307 / 16.276 | 19.405 / 20.335 / 19.477 / 19.115 | 5.1 / 16.3 / 28.4 / 6.6 |
| 16 | 16 | 16.294 / 17.319 / 16.316 / 16.295 | 20.867 / 21.840 / 20.456 / 20.978 | 3.6 / 12.1 / 23.1 / 4.5 |

Any360 early ends: 0
