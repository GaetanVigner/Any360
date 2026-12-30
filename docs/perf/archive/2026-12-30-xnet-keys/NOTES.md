# XNet keys and connection status kept

`NetDll_XNetRegisterKey`, `NetDll_XNetUnregisterKey` and `NetDll_XNetGetConnectStatus` answered success and "connected"
with nothing behind them; `NetDll_XNetConnect` ignored its address.

## What the titles' code shows

- The XAPI wrappers are tail calls with the caller type in r3: the real arguments start at r4.
- Register and unregister are tested as 0 for success (The Simpsons Game 822D0208, Crackdown 82462130, TDU 826A1E68
  and 826A1F30). Forza 2 (826DC990) answers 10055 itself when its own table of keys is full.
- The status: 2 connected and 3 lost (NFS Most Wanted 82819520, The Simpsons Game 824209C0), 1 pending (TDU 826A3988,
  30 s timeout). TDU 826A35B0 connects again only on 3.
- The order: register, XnAddr to IN_ADDR, connect, then the status polled (TDU 826A3988).

## Inferred, in no source here

0 as the idle status (the name `XNET_CONNECT_STATUS_IDLE`, and Crackdown's table of four cases); `WSAEINVAL` for an id
that is not registered; a repeated id taking the new key; 64 keys and `WSAENOBUFS` after them (the console's limit
comes from the title's startup parameters, whose layout is not confirmed here).

## Not done

`NetDll_XNetSetOpt` stays a stub: no title calls it directly, and which options it keeps is unknown. A connect to
another console answers lost: there is none until Any360 has its own network server.

## Measured, 2026-12-30 (lane A, cores 8 to 11)

`xam_abi_bench 9 NetDll_XNet` (xam_abi_bench_run1.txt): connect 10.2 ns, status 10.2 ns, register and unregister
19.6 ns, 0 bytes and 0 allocations; the reference stubs them at 68 to 140 ns, so 6.7x to 7.2x. An uncontended lock and
unlock is 6.95 ns of it. Open: no limit proof, the lock has not been shown to be unavoidable.

## Connections released, and a thread found by its KTHREAD

`NetDll_XNetUnregisterInAddr` answered WSAEINVAL and the 64 places of the connection table filled for good: it now
frees the address's place. A status asked for an address never connected to logs one line (phase 2 watches for it).

`sys_abi_bench 9 BasePriority` (lane G), the thread lookup by walking the list (find_before.txt) and by KTHREAD
(sys_abi_bench_run1.txt):

| call | walk (ns) | by KTHREAD (ns) |
|---|---:|---:|
| KeQueryBasePriorityThread, its thread first in the list | 14.9 | 19.1 |
| KeSetBasePriorityThread, the same | 17.5 | 22.0 |
| KeQueryBasePriorityThread, the last of 66 threads | 40.1 | 11.2 |

0 bytes, 0 allocations. One run a side; the floor was 2.2 and 2.0 ns. The hash costs about 4.5 ns where the walk ended
at once, and saves 29 ns at the end of a list of 66.
