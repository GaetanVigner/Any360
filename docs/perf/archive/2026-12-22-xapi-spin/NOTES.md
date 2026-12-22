# Fable II's 0x82CBD098, "the XAPI spin on NtYieldExecution": XAPI SwitchToThread, not a native (2026-12-22)

A 60 s Bowerstone profile of Fable II (Radeon, Any360 0.1.936) gives 0x82CBD098 8.0% of the process's CPU as its own
time, the second library function after the D3D GPU wait. The same instructions are The Simpsons Game's 0x82B76B98.

## What the function is

```
mflr r12 ; stw r12,-8(r1) ; stwu r1,-96(r1)
bl NtYieldExecution
lis r11,0x4000 ; ori r11,r11,0x24        ; STATUS_NO_YIELD_PERFORMED
subf r11,r3,r11 ; cntlzw r11,r11 ; rlwinm r11,r11,27,31,31 ; xori r3,r11,1
addi r1,r1,96 ; lwz r12,-8(r1) ; mtlr r12 ; blr
```

Win32's `SwitchToThread`: one kernel call, then TRUE unless the kernel answered STATUS_NO_YIELD_PERFORMED. It holds no
loop, no lock and reads no guest word. A second build ends with `addic r10,r11,-1 ; subfe r3,r10,r11` instead of
`cntlzw/rlwinm/xori` (same r3; r10 and XER[CA] left instead of r11's other value), so a mnemonic scan
(`shared_functions.py`, `library_scan.py`, 14 instructions at least) neither pairs the two builds nor sees the function
at all (13-14 instructions).

## Where it is

Found by its instructions with operands in every title's generated code (all modules):

| Title | Address | Build | Call sites |
|---|---|---|---:|
| Fable II | 0x82CBD098 | cntlzw | 11 |
| The Simpsons Game | 0x82B76B98 | cntlzw | 10 |
| Forza Motorsport 2 | 0x8240C618 | cntlzw | 15 |
| Burnout Paradise | 0x827A4310 (update module 0x88873CB8) | cntlzw | 7 (8) |
| Need for Speed: Most Wanted | 0x8284ECC8 | cntlzw | 4 |
| Call of Duty: Black Ops | 0x824CFF58 | addic/subfe | 6 |
| Split/Second | 0x888FD3B0 (modules: 0x92007E50, 0x980D7BD8) | addic/subfe | 1 each |
| Far Cry 3 | 0x8362B820 | addic/subfe | 7 |

Crackdown, Test Drive Unlimited, Mirror's Edge, SvR 2009 and GTA IV do not import NtYieldExecution
(docs/coverage, and no reference in their generated code). 71 call sites in all. In the three instructions after
each call, most overwrite r3 or branch back to a loop head (not followed further); The Simpsons Game's 8232A258 and
82334928 and NFS Most Wanted's 82619D48 pass it on (`li r4,1` then a branch to another function), so the result can
matter there. any360::sys's NtYieldExecution always answers STATUS_SUCCESS, so SwitchToThread always returns TRUE
under Any360, where the console's kernel answers STATUS_NO_YIELD_PERFORMED when no other thread was ready.

## What the 8% is

The profiler (any360/host/profiler.h) counts in a title function's own time the host code it calls. The run's log
(0.1.936) has every system call group on any360::sys, threads included, so the time is
`Scheduler::Yield`: the thread looked up for a pending suspension, then `std::this_thread::yield()` (Windows'
SwitchToThread, which returns at once when no other thread is ready on the core). The function's own work is 14
instructions, the shape measured for SetEvent and ResetEvent in 2026-12-18-xapi-wrappers-bound (5.2 ns of wrapper over
the kernel call): a native SwitchToThread still makes the kernel yield, so it saves the frame and the compare, a few
nanoseconds a call, and leaves the 8% where it is. 100x is out of reach by construction; no native was written.

The spinning is the callers'. Fable II's 11 call sites are outside the XAPI range (0x82CB8000-0x82CC0000): game and
engine code at 0x822x-0x823x, 0x82A1, 0x82A4 and 0x82B69. The ones read:

- 0x82B69098 and 0x82A15538: an owner-thread lock. Under a critical section (RtlEnterCriticalSection 0x832B227C /
  RtlLeaveCriticalSection 0x832B226C), the object's owner word (+392) is compared with -1 and with
  GetCurrentThreadId (0x8221EE38: r13 + 256, then + 332) and a global thread id (0x8336018C); while another thread
  owns it, leave the section, SwitchToThread, retry.
- 0x82A47D48: under the same kind of section, a byte flag at 0x82496CAF; while set, SwitchToThread and retry.
- 0x82B69488: a counter difference (two words of a structure 0x82B89960 fills) above 1, SwitchToThread and refill.

So the waits are on guest words a title stores with ordinary stores, under its own critical sections: nothing an XAPI
native sees. A host wait that wakes on the store would have to be the yield's: `NtYieldExecution` in any360::sys
pacing a thread that yields over and over with nothing else ready (as `ZeroDelay` paces zero-interval
KeDelayExecutionThread), or waking yielders when a critical section they left is released. That is the Functions
handler's (any360::sys), not a library native, and is handed over in this state. opt2-yields-source found the
similar GPU-gate pacing neutral on the bench; Fable II's case differs (critical sections, not the GPU).

What the in-game check needs before any change there: a Fable II profile that attributes the yield time to its
call sites (the profiler's time-with-callees for the 11 callers, or a per-call-site yield count), and the Bowerstone
route A/B (5 v 5, lows, CPU%) of whatever pacing the handler proposes.

`find_switch.py` is the scan (run with `python -I find_switch.py <out.json>`; its title folders are this machine's); its
output quotes the titles' instructions and is not kept here.
