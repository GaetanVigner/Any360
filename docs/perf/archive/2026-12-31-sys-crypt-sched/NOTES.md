# 7 system calls: AES key schedule calls and Parve

None is imported by a known title; `XeCryptAes*` are neighbours of `XeCryptAesKey`/`XeCryptAesEcb` (imported by
NFS Most Wanted). Nothing was checked on a console.

## Sources read, per call

ExCrypt = https://github.com/emoose/ExCrypt at `088094585aee1694cdeef9a9330d29d14aef9203` (read, not copied).
No independent second source was found (libxsm3's `excrypt_parve.c` is ExCrypt's file, one lineage): `xboxkrnl_crypt.cc` of xenia-canary (`22f90086`) names none of these calls.

| Calls | Source and section |
|---|---|
| `XeCryptAesCreateKeySchedule` | `src/excrypt_aes.h` `EXCRYPT_AES_SCHEDULE` (0x1D4 bytes), `src/excrypt_aes.c` `ExCryptAesCreateKeySchedule`; `src/rijndael.c` `rijndaelSetupEncrypt`/`Decrypt` (FIPS order of the key bytes, equivalent inverse cipher) |
| `XeCryptAesCbcEncrypt`, `XeCryptAesCbcDecrypt` | `src/excrypt_aes.c` `ExCryptAesCbcEncrypt`/`Decrypt` (argument order, feed, partial block as a whole one) |
| `XeCryptAesEncryptOne`, `XeCryptAesDecryptOne` | `src/excrypt_aes.c` `ExCryptAesEncryptOne`/`DecryptOne` |
| `XeCryptParveEcb`, `XeCryptParveCbcMac` | `src/excrypt_parve.c`; the same code in https://github.com/InvoxiPlayGames/libxsm3 (`a085709c`) `excrypt_parve.c` |

AES test vectors: FIPS 197 and SP 800-38A F.2 as reproduced in
https://github.com/openssl/openssl (`94d676fa`) `test/recipes/30-test_evp_data/evpciph_aes_common.txt`, sections
"AES (from FIPS-197 test vectors)" and "CBC-AES*.Encrypt". The FIPS documents themselves were not opened.
Parve has no published vectors: its expected values come from a Python transcription of the same ExCrypt algorithm.

## Choices

A key size other than 16, 24 or 32 and a state whose round count is not 9, 11 or 13 write nothing (the first is
ExCrypt's; the second keeps reads inside the 0x1D4-byte state). The console's behaviour there is unknown, and no log
line is written.

## Left unknown

| Calls | Reason |
|---|---|
| `XeCryptChainAndSumMac` | ExCrypt reads the guest words in host order, libxsm3 swaps them: the sources disagree. libxsm3's README says it authenticates with retail consoles, which favours big-endian words; not accepted as settling it here |
| `XeCryptBnQwNeCompare` | ExCrypt's `src/excrypt_bn.c` compares only one 32-bit half of each word; no second source |
| `XeCryptAesCtr`, `AesCbcMac`, `AesDmMac` | ExCrypt has commented-out prototypes only |
| `XeCryptAesGcm*` (3), `XeCryptBnDwLeDh*` (3), `XeCryptBnQwBeSigCreate`, `XeCryptBnQwNeModExp`, `ModExpRoot` | no implementation or layout in ExCrypt |
| `XeCryptEcc*` (5) | only `ExCryptEccGetCurveParameters`, which returns a pointer to a host table |
| `XeKeys*` crypt calls | console keys: ExCrypt's `exkeys.cpp` takes them from a key vault (`ExKeysObfuscate`: the console or roamable obfuscation key; `ExKeysQwNeRsaPrvCrypt`, the only one a title imports: the console private key) |

## Measured, 2026-12-31 (lot G slot, one run, `sys_crypt_sched_bench 9`)

The reference stubs all 7 calls (it returns at once), so its times are no work, not the same work. No allocation.
Open: no 100x and no limit proof. `XeCryptParveCbcMac` is 32 Parve blocks chained at 256 bytes.
`XeCryptAesCreateKeySchedule` runs portable code. The unit tests cover both AES paths; the bench times the
processor-instruction one only.
