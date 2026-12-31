# Leaf functions of Need for Speed: Most Wanted and Forza Motorsport 2

Ten functions: the C runtime's array constructor and destructor iterators, XAudio's fills of 128 and 16384 floats
(`xdk::XAudioFill`, already native, two more counts), XAPI's GetProcessHeap and Lua 5.1.1's index2adr, luaH_getstr,
luaT_gettm, luaC_barrierf and luaC_linkupval.

- Source followed: each title's own recompiled function. The tests (`xdk_crt_vector_iterator_tests`,
  `xdk_xaudio_fill_counts_tests`, `xdk_xapi_heap_tests`, `xdk_lua_leaf_tests`) compare the native with that code
  through `tools/ppc_model.py`; `host_xdk_leaf_tests` compares the registers the handlers pass.
- The handlers have no verify and no measure mode; they count their calls. The iterators and GetProcessHeap run
  the native under every mode but the original's; the five Lua ones also need any360_xdk_unchecked, off by default.
- Calls made back into the title (the iterators' function, reallymarkobject) go through the runtime's lookup, once a
  call for the iterators while their function stays the same.
- The Lua natives hold for a double `lua_Number` only (TValue 16 bytes).
- `xdk_leaf_bench.txt`: the title's function and the native called with the same registers, the functions they call
  empty on both sides. The handler's mode test, its call count and the lookup are not in the figures. The title's side is
  `tools/ppc_model.py`'s translation of the recompiled function, not the port's object.
- Proof in game: not run.
- Speed bar: no function here is at 100x and none has a limit proof: they stay open.

## Figures (two rounds, ns a call; 0 bytes and 0 allocations on every row)

| Function | Title's code | Any360 | Speed |
|---|---|---|---|
| vector constructor iterator, 16 elements | 39.1 / 40.0 | 31.7 / 33.8 | 1.2x |
| vector destructor iterator, 16 elements | 37.8 / 39.5 | 32.0 / 32.7 | 1.2x |
| XAudio fill 128 | 110 / 111 | 9.19 / 8.98 | 12x |
| XAudio fill 16384 | 14066 / 14293 | 527 / 532 | 27x |
| GetProcessHeap | 1.22 / 1.24 | 1.82 / 1.24 | 0.67x, 1.0x: not settled |
| index2adr, positive index | 3.40 / 3.33 | 3.61 / 3.62 | 0.93x |
| luaH_getstr, first node | 4.38 / 4.40 | 6.38 / 6.44 | 0.68x |
| luaT_gettm, first node | 9.96 / 9.90 | 10.90 / 10.94 | 0.91x |
| luaC_barrierf, whitened | 3.29 / 3.31 | 3.09 / 3.10 | 1.07x |
| luaC_linkupval, whitened | 5.76 / 5.73 | 5.67 / 5.77 | 1.0x |

index2adr, luaH_getstr and luaT_gettm are slower than the title's code: not to be bound until faster
(docs/NATIVES_TRACKING.md). No change to them was tried.

## Compared calls in db/native_proofs.json

- iterators, 258 each: six element sizes times (counts 0 to 40, -1 and -256) = 6 x 43 calls of the helper (the
  4920 in table.txt are the calls made back to the stand-in).
- GetProcessHeap, 1000: the loop of `xdk_xapi_heap_tests` (4003 is its checks).
- Lua: the calls table.txt prints. XAudio fills, 1500: the `xdk_own_code_tests_nfsmw` rows.

## Bind list

To bind in the ports: the two vector iterators, the two XAudio fills and `luaC_barrierf` (under
`any360_xdk_unchecked`). Not bound: `luaH_getstr`, `luaT_gettm` and `index2adr` (slower than the title's code),
`luaC_linkupval` (1.0x) and `GetProcessHeap` (0.67x then 1.0x). Their code and tests stay.
