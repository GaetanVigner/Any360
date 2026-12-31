# The ducker's five getters

`XAudioGetDuckerLevel`, `Threshold`, `AttackTime`, `ReleaseTime`, `HoldTime`: the console's values are unknown (no
header or documentation gives them, the reference's export writes nothing, and no title of the database imports a
setter). They answer 1.0 and stay counted as stubs.

## What the one title reading them does (Far Cry 3, recompiled code, static)

`sub_83C69E50`, its audio processing: the mean square of each of the four lanes of a block is compared with Threshold;
HoldTime x 16125 / block length is the hold in blocks; while active, the gain ramps over AttackTime x 16125 samples to
1 / Level (Level below -48 dB counts as +48 dB), then back to 1 over ReleaseTime x 16125. So: f1, a linear gain, a mean
square, seconds. `sub_83C65650` hands Level on to its caller. That it compensates the console's ducking is an inference.

At 1.0 the target gain is 1: the title's samples are unchanged whatever the threshold and times. Before, f1 kept
whatever it held (the reference's stub).

## Cost

`sys_abi_bench_run1.txt`: 2.3 to 2.5 ns, 0 bytes, 0 allocations; the reference's column is its logging stub, not a speed
comparison.

## Not done: the three stubs of the net, user and crypt groups

`NetDll_XNetSetOpt` (NFS MW, Simpsons, TDU) and `XamUserCreatePlayerEnumerator` (NFS MW) have an unreferenced wrapper
only; `XeKeysQwNeRsaPrvCrypt`'s one caller in NFS MW is reached from no entry, and it needs the console's private key.
No title code shows what they should do: they stay as they were.
