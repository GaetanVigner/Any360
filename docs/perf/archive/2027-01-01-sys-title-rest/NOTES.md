# The imported calls of no known console contract

Nine calls the known titles import, outside the network and the system messages. `XeKeysAesCbc` (Black Ops'
multiplayer module) and `XAudioSetSpeakerConfig` (the Uplay browser of Far Cry 3) come from modules the database does
not list. None has a source for all of its
inputs, outputs and statuses, so each is recorded as `uncertain` in `db/system_call_proofs`. Sources looked at: the
repository's headers and archives, the local Xenia Canary checkout (ordinals and names only), the callers in the
titles' modules (earlier static studies, NFS MW's one caller of the RSA call, and the two call sites of each of the
last two calls, read in the decompressed images of the two modules). No title was launched.

## The calls

| Call | Title | What is known | What is not | Answer |
|---|---|---|---|---|
| `XAudioGetDuckerLevel` | Far Cry 3 | no argument, a float in f1; used as a linear gain, floored at -48 dB | the console's value | 1.0 |
| `XAudioGetDuckerThreshold` | Far Cry 3 | a float in f1, compared with a block's mean square | the console's value | 1.0 |
| `XAudioGetDuckerAttackTime`, `ReleaseTime`, `HoldTime` | Far Cry 3 | a float in f1, used as seconds | the console's values | 1.0 |
| `XeKeysQwNeRsaPrvCrypt` | NFS MW | (key number, in, out), 128 bytes for key 0x35; an NTSTATUS whose error severity the caller tests | the console's private keys, its failure status | 0xC0000001, nothing written |
| `XamUserCreatePlayerEnumerator` | NFS MW | a linked thunk that no code calls | arguments, outputs, statuses | 1627 (ERROR_FUNCTION_FAILED), nothing written |
| `XeKeysAesCbc` | Black Ops, `default_mp.xex` | (key number 0x17, in, size 480, out in place, 16-byte vector, encrypt 1 or 0); the decrypting caller reads no status | the console's key, the status | nothing done, r3 as it was |
| `XAudioSetSpeakerConfig` | Far Cry 3, `UplayBrowser.xex` | one word of audio flags: 0x80000000 (a low-latency flag in Xenia Canary's list) when voice chat starts, XGetAudioFlags' value when it ends; no result read | what changes, what it returns | nothing done, r3 as it was |

At 1.0 the ducker's target gain is 1: Far Cry 3's samples are unchanged. That choice is the earlier one; this step adds
one log line for the five getters.

## What changed

- The log line of the RSA and enumerator calls took a mutex and searched the lines already written on every call. A
  flag now lets the first call through; the others return at once.
- `XeKeysAesCbc` and `XAudioSetSpeakerConfig` were left to the reference runtime; `any360::sys` now has them, doing
  what the runtime's stub did (no register or guest byte changed) plus one log line, and `system_exports.inc` is
  regenerated for their two bindings.
- The five other calls answer as before this step.
- `XeKeysQwNeRsaPrvCrypt`'s function is inline in `crypt.h`: it returns a constant, and the call to another unit cost
  about 0.6 ns.
- The nine calls are in `notes` of `layer/sys/native.json` (seven leave `stub`), so that `build_db` reads their
  proof rows and counts them as `uncertain`, not as native.

## Tests

`sys_title_rest_tests` calls each export through `any360::sys::kExports`: f1's bits, r3, the registers left alone,
guest memory, null and extreme arguments, one log line, no host allocation after the first call. The bench checks r3
only; f1 is the test's.

## Speed

ns a call through the PowerPC ABI, fastest of three runs; 0 bytes and 0 allocations a call. The host does none of this
work.

| Call | reference runtime (stub) | Any360 before | Any360 | speed against the stub |
|---|---|---|---|---|
| `XAudioGetDuckerAttackTime` | 66.7 | 2.1 | 1.7 | 39x |
| `XAudioGetDuckerHoldTime` | 67.9 | 2.9 | 1.6 | 42x |
| `XAudioGetDuckerLevel` | 68.9 | 2.4 | 1.7 | 41x |
| `XAudioGetDuckerReleaseTime` | 68.0 | 2.5 | 1.6 | 43x |
| `XAudioGetDuckerThreshold` | 67.8 | 2.3 | 1.6 | 42x |
| `XeKeysQwNeRsaPrvCrypt` | 67.2 | 12.6 | 1.7 | 40x |
| `XamUserCreatePlayerEnumerator` | 69.1 | 12.1 | 1.6 | 43x |
| `XeKeysAesCbc` | 66.0 | none | 1.6 | 41x |
| `XAudioSetSpeakerConfig` | 68.3 | none | 1.6 | 43x |

The ducker "before" column comes from the 2026-12-31-sys-ducker archive, another binary: no gain is claimed for the
ducker getters. The before and after runs were timed in separate machine-lock windows (empty call 1.44 to 1.45 ns
before, 1.40 to 1.44 ns after).

No launch, no title proof.

## Files

- `sys_abi_bench_before_run*.txt`: the calls before this step (the ducker getters' earlier times are in
  `../2026-12-31-sys-ducker`).
- `sys_abi_bench_run*.txt`: after.
- `LIMITS.md`: the bound.

The original's column is the reference runtime's stub, which logs and returns: the calls it stubs do nothing there, so
its time is not that of the same work.
