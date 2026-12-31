// The AES schedule layout and the Parve algorithm follow ExCrypt (https://github.com/emoose/ExCrypt, BSD 3-Clause,
// copyright (c) 2020 emoose; NOTICE.md).
// More of xboxkrnl.exe's XeCrypt calls: the AES key schedule calls (128, 192 and 256 bits), the Parve block cipher and
// its CBC-MAC.
#pragma once

#include <cstdint>

#include "guest.h"

namespace any360::sys {

// An XECRYPT_AES_SCHEDULE is 0x1D4 bytes: 29 round keys of 16 bytes, then at 0x1D0 the number of rounds minus one.
// The encryption keys sit from key 0, the decryption keys (the equivalent inverse cipher's) from key Nr, which both
// share. A key size other than 16, 24 or 32 writes nothing.
void XeCryptAesCreateKeySchedule(Guest g, uint32_t key, uint32_t key_size, uint32_t state);
// The four calls below write nothing when the state's round count is not 9, 11 or 13.
void XeCryptAesEncryptOne(Guest g, uint32_t state, uint32_t input, uint32_t out);
void XeCryptAesDecryptOne(Guest g, uint32_t state, uint32_t input, uint32_t out);
// `size` bytes rounded up to whole 16-byte blocks; `feed` is the chaining block, read and rewritten.
void XeCryptAesCbcEncrypt(Guest g, uint32_t state, uint32_t input, uint32_t size, uint32_t out, uint32_t feed);
void XeCryptAesCbcDecrypt(Guest g, uint32_t state, uint32_t input, uint32_t size, uint32_t out, uint32_t feed);

// Parve: an 8-byte block under an 8-byte key and a 256-byte substitution box.
void XeCryptParveEcb(Guest g, uint32_t key, uint32_t sbox, uint32_t input, uint32_t out);
// The last cipher block of `input`'s whole 8-byte blocks chained from `iv`; a shorter tail is not read.
void XeCryptParveCbcMac(Guest g, uint32_t key, uint32_t sbox, uint32_t iv, uint32_t input, uint32_t size, uint32_t out);

// Whether the AES calls use the processor's AES instructions. SetAesAccelerated(false) selects the portable code;
// true takes effect only where the processor has them. For tests and benchmarks.
bool AesAccelerated();
void SetAesAccelerated(bool on);

}  // namespace any360::sys
