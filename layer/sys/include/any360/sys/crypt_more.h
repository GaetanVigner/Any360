// More of xboxkrnl.exe's XeCrypt calls: SHA-224's start, SHA-384, SHA-512 in one call, streamed HMAC-MD5 and the
// big-number array helpers.
#pragma once

#include <cstdint>

#include "guest.h"

namespace any360::sys {

// SHA-224 (FIPS 180-4) starts an XECRYPT_SHA256_STATE; XeCryptSha256Update and XeCryptSha256Final run it, the caller
// asking Final for 28 bytes.
void XeCryptSha224Init(Guest g, uint32_t state);
// SHA-384 on an XECRYPT_SHA512_STATE with its own initial words. Final writes the first `out_size` bytes of the eight
// state words (at most 64; a SHA-384 digest is the first 48).
void XeCryptSha384Init(Guest g, uint32_t state);
void XeCryptSha384Update(Guest g, uint32_t state, uint32_t input, uint32_t size);
void XeCryptSha384Final(Guest g, uint32_t state, uint32_t out, uint32_t out_size);
// The digest of up to three buffers (null or empty ones skipped), its first `out_size` bytes (at most 64) written.
void XeCryptSha384(Guest g, uint32_t in1, uint32_t size1, uint32_t in2, uint32_t size2, uint32_t in3, uint32_t size3,
                   uint32_t out, uint32_t out_size);
void XeCryptSha512(Guest g, uint32_t in1, uint32_t size1, uint32_t in2, uint32_t size2, uint32_t in3, uint32_t size3,
                   uint32_t out, uint32_t out_size);
// Streamed HMAC-MD5 on an XECRYPT_HMACMD5_STATE (0xA8 bytes: the inner then the outer XECRYPT_MD5_STATE). A key over
// 64 bytes is cut to its first 64. Final writes the first `out_size` (at most 16) bytes of the result.
void XeCryptHmacMd5Init(Guest g, uint32_t state, uint32_t key, uint32_t key_size);
void XeCryptHmacMd5Update(Guest g, uint32_t state, uint32_t input, uint32_t size);
void XeCryptHmacMd5Final(Guest g, uint32_t state, uint32_t out, uint32_t out_size);
// Arrays of `count` 32-bit (BnDw) or 64-bit (BnQw) words. SwapLeBe reverses the bytes of each 32-bit word (both
// halves of a 64-bit word stay in place); SwapDwQw exchanges the halves of each 64-bit word. Source and destination
// may be the same array.
void XeCryptBnDw_Zero(Guest g, uint32_t data, uint32_t count);
void XeCryptBnDw_Copy(Guest g, uint32_t source, uint32_t dest, uint32_t count);
void XeCryptBnDw_SwapLeBe(Guest g, uint32_t source, uint32_t dest, uint32_t count);
void XeCryptBnQw_Zero(Guest g, uint32_t data, uint32_t count);
void XeCryptBnQw_SwapLeBe(Guest g, uint32_t source, uint32_t dest, uint32_t count);
void XeCryptBnQw_SwapDwQw(Guest g, uint32_t source, uint32_t dest, uint32_t count);

}  // namespace any360::sys
