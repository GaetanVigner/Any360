# Library functions proven on the titles' own code, without a game (30 December 2026)

Nothing here is bound: no port changes what it runs.

## The functions the shader flush is made of

`host_d3d_flush_shaders_tests` compares a title's whole flush with the native. The eight functions the flush is made of
(shader control, literal constants, patched copies' cache, fetch patch, copy into the command buffer, link, empty exports,
remapped exports) are now separate models, so each compared flush says which of them the title's code called. A row
"its calls in the flushes compared" therefore proves the native inside FlushShaders for the inputs a flush gives, not
for a direct call. Two are also called alone, as a title could bind them or as the self-test calls them:
D3D_LoadShaderLiterals (PM4 and records) and D3D_PatchVertexFetches. One call in eight is a control: another data base, or
the other copy.

The bench now times the title's flush with its functions called directly, not through the test's dispatch: its figures are
not comparable with those archived before this change.

## XAPI's functions over one kernel or xam call

`any360/xdk/xapi_kernel.h`: SetEvent, ResetEvent, PulseEvent, ReleaseSemaphore, ReleaseMutex, CloseHandle,
WaitForSingleObject(Ex), Sleep(Ex), SwitchToThread, GetCurrentThreadId, XGetOverlappedExtendedError, XPhysicalFree,
XCancelOverlapped, the last error from an NTSTATUS, CreateEventA, XUserGetXUID, XUserCheckPrivilege.

- They call the title's own imports, so a handle still goes to the runtime that owns it.
- The waits, the sleeps and CreateEventA lower r1 as the title's code does, because the call reads or writes that frame
  and an APC delivered during a wait runs on the stack below r1.
- Nothing declines: once the kernel call is made the title's code cannot be run instead.
- `tools/xapi_kernel.py` finds them by every instruction, their imports by name and their callees by digest. Four have
  two builds with one result (CreateEventA, Sleep, SleepEx, SwitchToThread).
- Left out: CloseHandle of Black Ops 824CFDE0, Fable II 82CBBF60, Far Cry 3 8362B420, GTA IV 829A1958, Mirror's Edge
  829FA0A8, The Simpsons Game 82432CC8 and SvR 2009 8224B808. They call the second entry of a table a global of the title
  points to; what the table holds in a running title has not been read. MultiByteToWideChar and GetProcessHeap (three titles
  each) are not written.
- Proof: `xdk_xapi_kernel_tests_<title>` runs each address against the title's own function, the kernel scripted. Control: the
  next function's native.
- Result: 0 different in the 14 titles, each control seen.
- 100x is not possible: the kernel call stays. `xdk_xapi_kernel_bench <title>` gives the title's code, the native and an
  empty kernel call, which bounds the gain; the real call costs more.
- Times (`times/xapi-*.txt`: Crackdown, Forza 2, Fable II, Black Ops, two rounds, no stop of the machine seen by freeze.exe).
  Smallest and largest of the eight figures, ns a call; "at most": the title's time over the empty call's.

  | function | title | native | gain | at most |
  |---|---|---|---|---|
  | CloseHandle | 7.3-7.9 | 3.0-3.9 | 2.03-2.45x | 3.9-4.7x |
  | CreateEventA | 9.2-10.3 | 4.7-6.6 | 1.57-1.98x | 5.2-8.4x |
  | PulseEvent (Black Ops) | 7.3-7.5 | 3.1-3.8 | 1.93-2.40x | 4.0-4.9x |
  | ReleaseMutex | 7.2-8.3 | 3.1-4.1 | 1.98-2.37x | 4.0-6.0x |
  | ReleaseSemaphore | 7.3-8.7 | 2.8-3.8 | 2.10-2.68x | 4.0-6.2x |
  | ResetEvent | 7.3-7.5 | 3.0-3.8 | 1.96-2.44x | 3.7-6.1x |
  | SetEvent | 7.2-7.6 | 3.1-3.9 | 1.90-2.34x | 3.8-6.2x |
  | the last error from an NTSTATUS | 7.2-8.3 | 3.2-4.5 | 1.79-2.44x | 4.0-6.0x |
  | Sleep | 8.1-8.2 | 3.5-4.2 | 1.93-2.32x | 4.5-6.7x |
  | SleepEx | 8.0-8.4 | 3.7-4.2 | 1.96-2.20x | 4.4-6.8x |
  | SwitchToThread | 7.0-7.3 | 3.1-3.8 | 1.85-2.39x | 3.8-5.9x |
  | WaitForSingleObject | 11.5-14.3 | 3.5-5.1 | 2.79-3.36x | 6.4-9.6x |
  | WaitForSingleObjectEx | 11.1-11.6 | 3.6-4.1 | 2.84-3.11x | 6.1-9.2x |
  | XCancelOverlapped | 7.0-7.8 | 3.2-3.9 | 1.82-2.19x | 3.8-5.9x |
  | XUserCheckPrivilege | 9.7-9.9 | 4.9-5.0 | 1.95-2.00x | 5.3-8.0x |
  | XUserGetXUID | 7.0-7.4 | 3.0-3.3 | 2.11-2.40x | 3.9-6.0x |
  | GetCurrentThreadId | 1.3-2.9 | 2.2-3.7 | 0.59-0.93x | 0.8-1.7x |
  | XGetOverlappedExtendedError | 2.3-4.5 | 2.4-4.0 | 0.81-1.16x | 1.6-2.8x |
  | XPhysicalFree | 1.3-2.2 | 2.1-3.5 | 0.46-0.91x | 0.7-1.7x |

- The last three are slower than the title's code, which is one to a few instructions: they are not to be bound. The
  others save 4 to 8 ns a call, against a kernel call that costs more than that; a binding is worth it only where a
  title makes such calls by the hundred thousand a second, which no profile here shows.
- `any360_WaitForSingleObjectEx` (layer/sys, xam's own export) is another function and is not changed. It differs from
  the titles' code: it does not wait again when an alertable wait returns 257.

## The LZMA decoder's loop (Far Cry 3 82417CD0)

`any360/xdk/lzma.h`: LzmaDec_DecodeReal of the public LZMA SDK, with the end of the input Far Cry 3's build added at +76.
Written from the format and the title's code. The profile of 26 December gives it 15.2 s of processor time, mostly in the
world load.

- What the title's code leaves is kept in its three exits: everything at the limit or at the end marker, only the two
  positions when the input ends inside a symbol, nothing for bad data. The end marker takes no last normalisation.
- The dictionary's bytes past the position reached are left as they were, so no copy writes ahead.
- The input is not tested at each bit while 48 bytes are left: 48 is the number of bits of the longest symbol, and a bit
  reads one byte at most whatever the probabilities hold (the SDK's 20 assumes valid ones).
- From 56,536 bytes to decode the probabilities are worked on in the host's byte order, on the stack.
- The table of the literals' next states is read from the title's image by its code; the bytes at 83E1BB4C are the SDK's.
- Proof: `xdk_lzma_decode_tests_farcry3`, streams made symbol by symbol by an encoder in the test, and random states.
- 100x is not possible: the range of a bit depends on the one before. `xdk_lzma_decode_bench` times that chain alone (a
  shift, a multiply, a select a bit) as the bound of any decoder of the format on one thread.
- Result: 0 different. Times on parts of Far Cry 3's own image packed by the test's encoder, two rounds
  (`times/lzma-*.txt`), ns a byte decoded:

  | bytes | title | native | gain | the chain alone | at most |
  |---|---|---|---|---|---|
  | 4,096 | 14.9-15.2 | 9.9-10.1 | 1.51x | 3.6 | 4.2x |
  | 65,536 | 21.0-21.3 | 10.0-10.1 | 2.10-2.11x | 3.4 | 6.3x |
  | 1,048,576 | 22.8-23.1 | 9.0-9.4 | 2.46-2.52x | 3.4 | 6.8x |
  | 4,194,304 | 25.4-26.3 | 9.3-9.4 | 2.69-2.84x | 3.6 | 7.3x |

  The native is 2.6 to 2.8 times the chain: what is left is the reading of the probabilities and the branches on the bits.

## zlib 1.2.3's inflate_fast

The work of 23 December (`archive/2026-12-23-zlib-inflate-123-f22/`, branch zlib-inflate-123-f22 at 994f8d30) is taken in
with its tests and its binding; no port has a line for it. Its proof and its times are that archive's, on 0.1.1161, until the
tests have run here. Open there: a call that meets the end of its block at once, 34 -> 37 ns (0.92x), not seen in the
2,512 calls sampled; that sample's counter had not been checked.

## FlushShaders, the draws and SetPredication against the least work (30 December, `times/`)

`d3d_least_work.h` finds with the title's own code the words a call must read and store, and times that many loads and
stores as machine code. It leaves out the code's decisions: it is a bound, not a target. Built from 288351b7, two rounds,
freeze.exe (6 s before and after each) saw no stop. Ranges over every title and round.

| Function | at most (title / least) | native / least | title / native |
|---|---:|---:|---:|
| DrawVertices | 16.5 to 37.8x | 7.5 to 22.3x | 1.02 to 2.91x |
| DrawIndexedVertices | 17.7 to 40.6x | 9.0 to 24.2x | 0.89 to 3.62x |
| SetPredication | 3.2 to 15.2x | 2.4 to 11.8x | 0.66 to 2.49x |
| FlushShaders, no dirty bit | 33.6 to 83.9x | 27.9 to 68.3x | 1.15 to 1.35x |
| FlushShaders, shader control | 14.0 to 93.1x | 10.6 to 70.5x | 1.21 to 1.39x |
| FlushShaders, both shaders | 21.6 to 56.6x | 20.1 to 46.8x | 1.05 to 1.26x |
| FlushShaders, both shaders, linked | 66.6 to 423.3x | 33.9 to 276.5x | 1.47 to 1.96x |

- DrawVertices, DrawIndexedVertices and SetPredication: the bound leaves less than 100x in every title (3x to 41x), so 100x
  is out of reach. The native is 2x to 24x the least: what is left is its decisions.
- FlushShaders: **no limit proof**. With nothing, the control or both shaders dirty the bound leaves under 100x, but the
  linked rows leave up to 423x: the function is open.
- Rows under 1x (medians) move from run to run: in four more rounds (`times/draws-rerun-*.txt`) the three of the first two
  rounds (DrawIndexedVertices dirty in Forza 2 and Crackdown, SetPredication clean in GTA IV) are 1.29x to 1.90x in all
  four, and five other rows are under 1x in one round of four each (0.62x to 0.98x). No row is under 1x twice. These rows
  time one side after the other.
- SetPredication's 1% low (it read 0.69x in Far Cry 3 and 0.90x in Forza Motorsport 2 when one side was timed after the
  other): with title, native and title timed in turn over 20,000 batches, the native's 1% low is the better one in both
  rounds (Far Cry 3 17.19 -> 12.50 and 25.00 -> 20.31 ns, Forza 2 21.88 -> 17.19 and 26.56 -> 20.31). The likely
  explanation of the old figure is a slow period falling on one side only; the cause of the slow periods is not known.

## Lua's collector step (Forza 2 824BB158)

`times/lua-*.txt`, whole collections, ns an object, two rounds. The title over the native: 1.77x to 3.62x. The bound leaves
27x (100,000 objects) to 105x (1,000 objects): no 100x, and no limit proof. 456 B a collection in these files was the bench's own vector of times, counted with the call; the native allocates
0 B (tests/xdk_lua_gc_bench.cpp fixed).
