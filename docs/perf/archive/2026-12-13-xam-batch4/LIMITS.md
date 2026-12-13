# Limits: xam calls through the PowerPC ABI, fourth pass

Medians of xam_abi_bench_run1-3.txt (cores 0x0F00, under the machine lock). The ABI floor measured in the same runs is 1.44 ns; every call below does no more than load or store a few guest words past the ABI, so the floor is its bound.

Bound is the least the call must do.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis | Differs |
|---|---|---:|---:|---|---|
| XMsgStartIORequest | through the ABI | 2.44 | 1.44 | ABI floor |  |
| XMsgStartIORequestEx | through the ABI | 2.46 | 1.44 | ABI floor |  |
| XMsgInProcessCall | through the ABI | 1.83 | 1.44 | ABI floor |  |
| XMsgSystemProcessCall | through the ABI | 2.13 | 1.44 | ABI floor |  |
| XamUserGetXUID | through the ABI | 2.65 | 1.44 | ABI floor |  |
| XamUserGetName | through the ABI | 4.63 | 1.44 | ABI floor |  |
| XamUserGetSigninInfo | through the ABI | 4.95 | 1.44 | ABI floor |  |
| NetDll_WSAGetLastError | through the ABI | 2.25 | 1.44 | ABI floor |  |
| NetDll___WSAFDIsSet | through the ABI | 2.47 | 1.44 | ABI floor |  |
| NetDll_XNetGetTitleXnAddr | through the ABI | 3.06 | 1.44 | ABI floor |  |
