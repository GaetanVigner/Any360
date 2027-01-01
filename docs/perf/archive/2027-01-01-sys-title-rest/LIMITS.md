# Limit proof

Each of these calls writes at most one register after testing one flag (its log line is already written). The bound is
the empty function called through the same loop in the same runs (`sys_abi_bench`'s floor, 1.40 ns fastest): the call
through the title's binding alone. 100x against the reference runtime's stub (66 to 73 ns) would need 0.66 to 0.73 ns,
half that floor.

| Function | Measure | Any360 (ns) | Bound (ns) | Basis |
|---|---|---|---|---|
| XAudioGetDuckerAttackTime | through the ABI | 1.7 | 1.40 | the empty call |
| XAudioGetDuckerHoldTime | through the ABI | 1.6 | 1.40 | the empty call |
| XAudioGetDuckerLevel | through the ABI | 1.7 | 1.40 | the empty call |
| XAudioGetDuckerReleaseTime | through the ABI | 1.6 | 1.40 | the empty call |
| XAudioGetDuckerThreshold | through the ABI | 1.6 | 1.40 | the empty call |
| XAudioSetSpeakerConfig | through the ABI | 1.6 | 1.40 | the empty call |
| XeKeysAesCbc (key 0x17, 480 B) | through the ABI | 1.6 | 1.40 | the empty call |
| XeKeysQwNeRsaPrvCrypt (key 0x35) | through the ABI | 1.7 | 1.40 | the empty call |
| XamUserCreatePlayerEnumerator | through the ABI | 1.6 | 1.40 | the empty call |

Any360's column is the fastest of the three runs. 0 bytes and 0 allocations a call.
