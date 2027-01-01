# Wake of a blocked wait with a 100 ms time-out, medians of three runs: original / off / on

| wait | signal | pairs | latency median us | p99 us | waiter processor us a wait | signal call us |
|---|---|--:|--:|--:|--:|--:|
| NtWaitForSingle | NtSetEvent | 1 | 10.9 / 7.4 / 11.0 | 22.0 / 26.7 / 25.8 | 2.8 / 5.7 / 4.8 | 15.9 / 8.1 / 6.4 |
| KeWaitForMultiple(4) | NtSetEvent | 1 | 13.4 / 7.5 / 10.3 | 20.4 / 29.1 / 27.8 | 5.7 / 5.4 / 4.5 | 9.1 / 11.0 / 13.7 |
| NtWaitForSingle | NtPulseEvent | 1 | 10.3 / 7.5 / 12.2 | 20.6 / 22.1 / 28.1 | 2.7 / 5.5 / 5.0 | 9.2 / 10.2 / 9.9 |
| NtWaitForSingle | NtSetEvent | 2 | 5.9 / 6.2 / 6.0 | 15.9 / 23.2 / 26.1 | 1.7 / 5.2 / 3.2 | 6.1 / 7.1 / 9.2 |
| KeWaitForMultiple(4) | NtSetEvent | 2 | 6.1 / 6.2 / 6.1 | 16.8 / 22.9 / 21.7 | 3.3 / 5.0 / 3.3 | 9.2 / 7.9 / 4.5 |
| NtWaitForSingle | NtPulseEvent | 2 | 5.7 / 5.9 / 6.1 | 16.6 / 21.0 / 22.2 | 1.8 / 5.0 / 3.2 | 9.6 / 6.1 / 8.0 |
| NtWaitForSingle | NtSetEvent | 4 | 5.4 / 6.2 / 6.1 | 11.9 / 23.5 / 24.2 | 1.7 / 5.6 / 3.4 | 4.8 / 5.4 / 5.2 |
| KeWaitForMultiple(4) | NtSetEvent | 4 | 5.8 / 6.0 / 6.0 | 13.6 / 24.5 / 24.3 | 3.2 / 6.1 / 3.2 | 6.0 / 6.3 / 6.8 |
| NtWaitForSingle | NtPulseEvent | 4 | 5.4 / 6.0 / 5.9 | 12.1 / 24.6 / 25.0 | 1.7 / 5.3 / 3.3 | 5.5 / 5.8 / 7.6 |
| NtWaitForSingle | NtSetEvent | 8 | 4.8 / 6.6 / 6.1 | 10.0 / 25.5 / 22.2 | 1.7 / 5.3 / 4.6 | 3.5 / 4.6 / 4.3 |
| KeWaitForMultiple(4) | NtSetEvent | 8 | 5.3 / 6.2 / 6.8 | 10.6 / 25.7 / 25.6 | 3.1 / 5.3 / 4.0 | 3.5 / 5.3 / 4.7 |
| NtWaitForSingle | NtPulseEvent | 8 | 4.8 / 6.3 / 6.1 | 10.3 / 24.4 / 23.0 | 1.8 / 5.3 / 3.8 | 2.7 / 4.1 / 5.5 |

expired waits: 0
