# Wheel force feedback: xboxkrnl 642-649 (XInputdFF*)

Not written: nothing reports a wheel (docs/SYS_BINDING.md, "Exports looked up by ordinal"). The eight are listed in
`unknown_calls.inc`, unbound: the lookup answers "not found". This is what Forza 2's and
Burnout Paradise's callers show, read statically (2026-12-31), for the day a force-feedback wheel is supported; the
export names per ordinal are in db/system_calls.json.

### Contracts as the callers show them (r3 = handle from 520 everywhere; status in r3, see section 1)
| ord | arguments | structures / values | forza2 wrapper (global) | burnout default | burnout update |
|---|---|---|---|---|---|
| 642 | (h, out*) | out <= 16 bytes; u32 at **+4** read, tested `>= 5` | `82453400` (829F1574) | resolved, never called (82C34714) | resolved, never called (88C3571C) |
| 643 | (h, effects*, count, ov*) | array of 116-byte records; return 1460 makes Burnout retry | `82453460` (829F1568) | `827635A8` (82C3470C) | `88831700` (88C35714) |
| 644 | (h, effect*, flags, ov*) | one record; flags 0x400, 0x100 (forza), 0x704 (burnout) | `824534C0` (829F157C) | `82763608` (82C3471C) | `88831760` (88C35724) |
| 645 | (h, pairs*, count, 1, ov*) | 8-byte {u32 index, u32 op}; op 2 (forza), 3 (burnout) | `82453520` (829F156C) | `82763668` (82C34704) | `888317C0` (88C3570C) |
| 646 | (h, code, ov*) | code 3 (forza); 1 or 2 (`x==0 ? 2 : 1`) and 4 (burnout) | `82453588` (829F1560) | `827636D0`, `82763748` (82C34700) | `88831828`, `888318A0` (88C35708) |
| 647 | (h, u32 value, ov*) | value = float*constant | resolved, never called (829F155C) | `827637B0` (82C346FC) | `88831908` (88C35704) |
| 648 | (h, 0, 0) | meaning of the two zeros unknown | `824535F0` (829F1564) | resolved, never called (82C34708) | resolved, never called (88C35710) |
| 649 | (h, {u16,u16}*, ov*) | the motor pair | `82453660` (829F1558) | `82763820` (82C346F8) | `88831978` (88C35700) |

Overlapped: `+0` status compared with 997 (pending) and then with 0; `+12` event cleared with NtClearEvent
(`8240D918`); forza2 pool of 8 x 36 bytes at dev+676, `+32` = in use (`82360240`). ov = 0 means synchronous.

### 116-byte effect record (u32 unless noted)
* forza2 `8235FC10(dev, rec, i)`: memset 116; +0 = i+1 (1..5); +4 = 10, 11, 9, 8, 1 for i = 0..4; +8 = 4; +16 = 4080;
  +20, +24, +36, +40, +44 = 0; +28, +32 = 255. i = 4: +12 = int(gain * const). i < 4: +12 = 255, +48..+64 = ints
  computed from float settings (dev+8..+52) times dev+1340.
  Per frame (`82360910`): +44 = computed signed force, sent with flags 0x400; +12 sent with flags 0x100.
* burnout `8856A760` / `824A68D0` (record at dev+332): +0 = 1, +4 = 8, +8 = 4, +12 = 255, +16..+24 = 0,
  +28, +32 = 255, +36..+44 = 0, +48 = 30, +52 = 30, +56, +60 = 255, +64 = 0. Per frame: +44 computed (or 20),
  +48 = +52 computed, flags 0x704.

### Sequences
forza2 (state machine `823605D0`, state at dev+1360, per user):
1. `8235A6B8 -> 8235FB58` on device change: caps (SubType 2, flags bit 0) -> **642**; if out[+4] >= 5, FF flag = 1.
2. state 1: caps again -> **642** (same test); pass -> state 2, else restart.
3. state 2: `823602E0` -> **648**(h,0,0), clear the 8 overlapped slots; then **646**(h,3,ov).
4. state 3: wait ov; build 5 records (`8235FC10`), remaining = 5.
5. state 4: **643**(h, &rec[done], min(remaining,5), ov).
6. state 5: wait ov; build {index, 2} pairs; **645**(h, pairs, n, 1, ov); remaining -= n.
7. state 6: wait ov; remaining == 0 -> ready (dev+1372 = 1) else state 4.
8. ready (`82360910`): **644**(h, rec, 0x400, ov) each frame; **644**(h, rec, 0x100, ov) when the gain changes;
   vibration goes through **442** then **649**.
Failed overlapped status at any wait -> state 0 and retry flag (`823608D8`).
Path up: `823605D0` <- `82360910` <- `8235A4B0` <- `8235BC80` <- ... <- thread `82266490` <- `822665A0` <- `xstart`.
`8235FB58` also <- `8235A728` <- `8235B9F0` (@8235BA3C) <- `82270E90` (no direct caller; address in data word `8200DC5C`).

burnout (update `8856B0D0`, default `824A7240`), once when a wheel connects (type == 2):
1. **646**(h,4,0), repeated while non-zero, at most 2000 ticks (of a kernel tick count; unit unknown).
2. **647**(h, value, 0).
3. **646**(h,1,0).
4. **643**(h, rec, 1, 0), repeated while 1460, at most 2000 ticks.
5. **645**(h, {1,3}, 1, 1, 0).
Per frame (`8856AA68` / `824A6BD8`, if ov at dev+304 != 997): **644**(h, rec, 0x704, ov).
Vibration (`8856A948` / `824A6AB8`, if ov at dev+248 != 997): **442** then **649**(h, pair, ov).
Path up: `8856B0D0` <- `88569730` <- `88568F08` <- virtual `88113B44`; default `824A7240` <- `824A57E0` <- `824A5080`
<- virtual `820F4C8C`.

