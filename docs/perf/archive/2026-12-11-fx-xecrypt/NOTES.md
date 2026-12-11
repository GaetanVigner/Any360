# XeCrypt: digests, DES / triple DES, the BnQw helpers and the console keys against the reference, the host library and their bounds

`host_crypt_bench` (new, layer/host/rexglue/tests) times each call at every size the perf index measures, three sides
in one run on one guest thread of the reference runtime (ReXGlue, tool mode), pinned to the lowest CPU of the
process's mask, under the machine lock's lane A (cores 0x0F00, the SMT sibling idle):

- Any360's call (any360::sys, without the ABI);
- ReXGlue's export through the PowerPC ABI where the reference computes the result: XeCryptSha, XeCryptHmacSha, and
  SHA-256 through its Init/Update/Final (its one-call XeCryptSha256 is a stub). Every other export of this batch is a
  `REX_EXPORT_STUB` (MD5, HMAC-MD5, HmacShaVerify, the streamed HMAC-SHA-1, SHA-512, DES, the BnQw helpers, the
  XeKeys calls) or not exported (triple DES): a stub computes nothing, so it is no reference
  (docs/perf/reference_stubs.txt);
- Windows CNG (BCryptHash, BCryptEncrypt / BCryptDecrypt; memmove for XeCryptBnQw_Copy) for the same result.

`host_crypt_bench --check` (ctest `host_crypt_bench_check`, in layer/sys/test.ps1) compares every result byte for byte
with CNG and, where it computes one, ReXGlue's: the digests at 0, 1, 16, 55, 56, 63, 64, 65, 111, 112, 119, 120, 127,
128, 129, 256, 1000, 1024, 4096 and 65536 bytes (padding edges of 64- and 128-byte blocks), MD5 streamed in 64-byte
pieces, HmacShaVerify both ways, DES-CBC and triple-DES-CBC both ways at 8 to 65536 bytes, DES-ECB: all match
(tests.txt). The DES key schedules, BnQwNeModMul (sizes 1 to 70 words against Xenia's model) and BnQwBeSigFormat
(undone with its RC4 key) are checked by sys_object_tests.

Files: host_crypt_bench_run1-3.txt (after, 4.88-4.97 GHz), host_crypt_bench_before_run1-3.txt (the same bench before
the MD5 change, without the DES / BnQw / XeKeys rows), LIMITS.md (tools/crypt_limits.py), des_ab_*.txt (the subkey A/Bs).

## Changes

- MD5's step sums what does not wait on the previous step (`early`) before the round function's part that does; the
  compiler reassociated those adds onto the chain (410 cycles a block). `early` is now held in a register before the
  two meet: 280 cycles, the 288-cycle bound within the calibration's 3%. MD5 and HMAC-MD5 93.3 -> 61.4 us at 64 KB,
  1.45x CNG. The before binary (sha256 17a9481b...) was built in a worktree whose crypt_blocks.cpp has no pin, the after
  one (0ff545d2...) with it.
- Triple-DES-CBC decryption takes two blocks at a time, as DES-CBC's does (the blocks decrypt independently): 1 KB
  31.5 -> 17.6 us (unlocked runs, then on lane A).
- DES- and triple-DES-CBC decryption, two blocks at a time, spread each subkey once a call (as the round takes it)
  instead of in every round: 1 KB 7.06 -> 5.03 us (DES) and 17.7 -> 13.9 us (triple), fastest of four alternating
  rounds on lane A; 8-byte calls and encryption unchanged (they keep the per-round spread). des_ab_decrypt_spread.txt:
  binaries sha256 27F6F20C... (old) and E1F89DEB... (new). Spreading on every call (des_ab_spread_all.txt, binaries
  27F6F20C... and 1F4E73D4..., 2,992,045 bytes apart) also gained 25% on those decrypts but cost 15-28% on 8-byte calls.
  An earlier A/B that showed no difference compared two builds of the same code (the restored source kept an older
  mtime, so ninja reused the object); it is not kept.

Skipping the zero-block call in the hash classes' Update: small sizes unchanged, dropped.

## Results (fastest of 3 runs, ns a call; 0 bytes and 0 allocations a call on every row)

| Call | small | largest | vs ReXGlue | vs CNG | of bound (largest size) |
|---|---:|---:|---|---|---:|
| XeCryptSha | 42.3 (0 B) | 26403 (64 KB) | 5.8-9.8x | 2.7-3.7x | 1.19x |
| XeCryptSha256 | 44.7 | 29004 | 8.4-11.5x (its Init/Update/Final) | 0.99-2.4x | 1.14x |
| HmacSha Init+Update+Final | 96.2 | 27570 | 8.8-9.6x (its one call) | 2.7-4.1x | 1.24x |
| XeCryptHmacSha, new key | 128.7 | 222.4 (256 B) | 7.2-9.2x | 3.0-3.4x | 1.45x |
| XeCryptHmacShaVerify | 85.4 | 26690 | stub | 2.8-4.7x | 1.20x |
| XeCryptMd5 | 73.0 | 61340 | stub | 1.45-2.3x | 1.03x |
| Md5 Init+Update/64+Final (0x54) | 75.2 | 67656 | stub | 1.31-2.2x | 1.12x |
| XeCryptHmacMd5 | 142.7 | 61382 | stub | 1.46-3.1x | 1.03x |
| XeCryptHmacMd5, new key | 261.1 | 498.2 (256 B) | stub | 1.58-1.68x | 1.23x |
| XeCryptSha512 Init+Update+Final | 162.3 | 68865 | stub | 1.23-1.59x | 1.52x |
| XeCryptDesCbc | 68.3 (8 B) | 553310 | stub | 2.65-2.77x | 1.38x |
| XeCryptDesCbc decrypt | 67.3 | 4830 (1 KB) | stub | 2.9-4.5x | 1.68x |
| XeCryptDesEcb | 64.8 | | stub | 2.9x | 1.29x |
| XeCryptDes3Cbc | 180.4 | 1488870 | none | 0.99-1.05x | 1.39x |
| XeCryptDes3Cbc decrypt | 180.5 | 13091 (1 KB) | none | 1.07-1.66x | 1.51x |
| XeCryptDesKey / Des3Key | 45.8 / 133.1 | | stub / none | none | 5.0x / 5.3x |
| XeCryptBnQwNeModMul (16/32/64 words) | 390 / 1402 / 5311 | | stub | none | 3.2-3.8x |
| XeCryptBnQwBeSigFormat | 864 | | stub | none | 6.0x |
| XeCryptBnQwNeModInv | 6.3 | | stub | none | 1.02x (the chain) |
| XeCryptBnQw_Copy (16/64 words) | 3.9 / 5.2 | | stub | memmove 0.90-1.00x | 2.8x / 2.0x |
| XeCryptBnDwLePkcs1Format | 8.4 | | stub | none | 4.7x |
| XeKeysGetConsoleID / ConsoleType / KeyProperties | 2.0 / 2.2 / 2.6 | | stub | none | 2.0x / 2.2x / 1.3x |

SHA-256 meets CNG at 4 KB and up (0.99-1.02x): both run the processor's SHA instructions on the same chain.
Triple-DES encryption is a chain of blocks (CBC) and level with CNG (0.99-1.05x); XeCryptBnQw_Copy is the host's
memmove (0.90x at 128 B, within run-to-run spread): the index labels a row under 1x open.

## Bounds (LIMITS.md)

Bound = calls x an empty call through the same loop + the message's blocks x one block's critical path. Measured on
the pinned core, each latency between two add-chain calibrations (the slower clock taken): sha1rnds4 5.40, sha256rnds2
3.86, an L1 load 4.71 cycles, the least over the runs with any reading more than 10% under the runs' median left out
(run 3 read sha256rnds2 at 3.03 cycles, which its own SHA-256 rows contradict: 29.4 us at 64 KB, 4.4 cycles a round);
the clock 0.201 ns a cycle (the fastest). MD5 288 cycles a block
(5, 4, 4, 5 dependent operations a step by round), SHA-512 440 (22 ALU operations a round on 4 ALUs), DES encryption
41 + 16 x (8 + load), triple DES 41 + 48 x (8 + load), decryption 112 (DES) and 336 (triple) a block on 4 ALUs, a key
schedule 120 table loads at 3 a cycle, ModMul 2 n^2 multiplies, ModInv its loop's 31-cycle chain, BeSigFormat one
SHA-1 block + RC4's stores, the copies and formats their bytes stored at 64 a cycle, the XeKeys calls the empty call.
HMAC keeps its pads for a repeated key; a new key adds the inner pad's block. The calibration holds to about 3% (a
3-cycle imul chain reads 3.05).

No call can reach 100x its reference: the largest ceiling is ReXGlue's one-call HMAC-SHA-1 against the three-call form
at 16 bytes, 21.2x (ReXGlue's SHA-256 at 64 KB: 15.1x).
Rows above 1.15x their bound carry the reason in LIMITS.md's Basis:

- small messages (0-64 B) of the SHA forms: about 20 ns a call beyond the chain (the final block assembled, the digest
  stored);
- SHA-512: ALU ports (22 operations a round compiled, the rounds alone 552 cycles a block, 80% of 4 ALUs; the SSE
  schedule two words a step, which AVX2 cannot widen as sigma1 needs w[i-2]);
- XeCryptBnQw_Copy: the host's memmove, timed alone at the same speed;
- DES and triple DES, the key schedules, ModMul, BeSigFormat, Pkcs1Format: open (not traced yet), the index labels
  them open.

## Elsewhere in this change

- tools/abi_limits.py bounds `KeDelayExecutionThread (0)` (and alertable) by one ABI call + the host thread's yield
  (std::this_thread::yield alone, 180.4 ns in the same runs): 190.2 and 187.7 ns against 181.8, 1.03-1.05x. The two
  rows are appended to 2026-12-10-fx-abi-glue/LIMITS.md (the rest of that file as archived).
- tools/perf_index.py: a row with a bound and nothing to compare with is `limit, no reference` within the limit factor
  of its bound, `open` beyond it (tools/test_perf_index.py covers both).
