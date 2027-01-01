// xboxkrnl.exe cryptography a title calls directly: SHA-1 and SHA-256 (one call or streamed through a guest state),
// HMAC-SHA-1, RC4, AES-128 and triple DES (ECB and CBC), byte-for-byte as the reference lays its states out. The
// console-key operations answer as a machine without its keys: signatures are accepted, keys are not handed out, the
// key-obfuscation key is the reference's (zero).
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include "guest.h"

namespace any360::sys {

// Where SHA-1 and SHA-256 run, chosen once per process: kProcessor, the processor's SHA instructions (x86-64 SHA-NI:
// faster than the host's own library at every size); kHost, Windows' CNG for the one-call forms of 64 bytes or more
// (XeCryptSha, XeCryptSha256, the HMAC-SHA-1 calls), the portable code for the shorter ones and the streamed forms (the
// host cannot resume from a guest state); kPortable, the portable C++ everywhere. The default is kProcessor when the
// processor has SHA-NI, else kHost on Windows, else kPortable. SetShaPath forces one (the tests run every vector on
// each, the benches time each); a path the machine lacks falls back to the default.
enum class ShaPath { kProcessor, kHost, kPortable };
bool ShaPathAvailable(ShaPath path);
ShaPath DefaultShaPath();
ShaPath CurrentShaPath();
void SetShaPath(ShaPath path);

class Sha1 {
 public:
  Sha1();
  // Resumed from a guest XECRYPT_SHA_STATE's digest, buffered bytes and byte count.
  Sha1(const uint32_t h[5], const uint8_t* buffer, uint32_t count);
  const uint32_t* digest() const { return h_; }
  const uint8_t* buffer() const { return buffer_; }
  uint64_t total() const { return total_; }
  void Update(const uint8_t* data, size_t size);
  std::array<uint8_t, 20> Final();

 private:
  void Block(const uint8_t* block);
  uint32_t h_[5];
  uint8_t buffer_[64];
  size_t buffered_ = 0;
  uint64_t total_ = 0;
};

// XeCryptSha: the digest of the three buffers (null or empty ones skipped), its first `output_size` bytes written.
void XeCryptSha(Guest g, uint32_t in1, uint32_t size1, uint32_t in2, uint32_t size2, uint32_t in3, uint32_t size3, uint32_t output,
                uint32_t output_size);
// Streamed SHA-1 on an XECRYPT_SHA_STATE (0x58 bytes: count, five digest words, 64 buffered bytes). Final writes the
// first `out_size` digest bytes and leaves the state's digest words as the padded blocks left them.
void XeCryptShaInit(Guest g, uint32_t state);
void XeCryptShaUpdate(Guest g, uint32_t state, uint32_t input, uint32_t size);
void XeCryptShaFinal(Guest g, uint32_t state, uint32_t out, uint32_t out_size);
// Streamed SHA-256 on an XECRYPT_SHA256_STATE (count, eight hash words, 64 buffered bytes). Final writes the first
// `out_size` hash bytes and, as the reference, the hash over the first 32 buffered bytes.
void XeCryptSha256Init(Guest g, uint32_t state);
void XeCryptSha256Update(Guest g, uint32_t state, uint32_t input, uint32_t size);
void XeCryptSha256Final(Guest g, uint32_t state, uint32_t out, uint32_t out_size);
// MD5 (RFC 1321), as Sha1 above.
class Md5 {
 public:
  Md5();
  // Resumed from a guest XECRYPT_MD5_STATE's words A-D, buffered bytes and byte count.
  Md5(const uint32_t abcd[4], const uint8_t* buffer, uint32_t count);
  const uint32_t* words() const { return abcd_; }
  const uint8_t* buffer() const { return buffer_; }
  uint64_t total() const { return total_; }
  void Update(const uint8_t* data, size_t size);
  std::array<uint8_t, 16> Final();

 private:
  void Block(const uint8_t* block);
  uint32_t abcd_[4];
  uint8_t buffer_[64];
  size_t buffered_ = 0;
  uint64_t total_ = 0;
};

// Step 12 (docs/SYS_STUBS.md: what Xenia Canary implements and the reference stubs; the source of each answer is
// Xenia's xboxkrnl_crypt.cc, the hashes and ciphers checked against their standards' test vectors).
// XeCryptMd5 / XeCryptSha256: the digest of up to three buffers (null or empty ones skipped), its first `output_size`
// bytes written.
void XeCryptMd5(Guest g, uint32_t in1, uint32_t size1, uint32_t in2, uint32_t size2, uint32_t in3, uint32_t size3, uint32_t output,
                uint32_t output_size);
void XeCryptSha256(Guest g, uint32_t in1, uint32_t size1, uint32_t in2, uint32_t size2, uint32_t in3, uint32_t size3,
                   uint32_t output, uint32_t output_size);
// Streamed MD5 on an XECRYPT_MD5_STATE (0x54 bytes: count, words A-D, 64 buffered bytes). Final writes the first
// `out_size` digest bytes and leaves the digest in the state's words.
void XeCryptMd5Init(Guest g, uint32_t state);
void XeCryptMd5Update(Guest g, uint32_t state, uint32_t input, uint32_t size);
void XeCryptMd5Final(Guest g, uint32_t state, uint32_t out, uint32_t out_size);
// HMAC-MD5 of up to three buffers; a key over 64 bytes is cut to its first 64 (as Xenia assumes the console does,
// as for HMAC-SHA-1: not checked on a console).
void XeCryptHmacMd5(Guest g, uint32_t key, uint32_t key_size, uint32_t in1, uint32_t size1, uint32_t in2, uint32_t size2,
                    uint32_t in3, uint32_t size3, uint32_t out, uint32_t out_size);
// Streamed HMAC-SHA-1 on an XECRYPT_HMACSHA_STATE (0xB0 bytes: the inner then the outer XECRYPT_SHA_STATE). Init
// starts both on the key's pads, a key over 64 bytes cut to its first 64 as the console does; Final finishes the
// inner hash, feeds its digest to the outer one and writes the first `out_size` bytes of the result.
void XeCryptHmacShaInit(Guest g, uint32_t state, uint32_t key, uint32_t key_size);
void XeCryptHmacShaUpdate(Guest g, uint32_t state, uint32_t input, uint32_t size);
void XeCryptHmacShaFinal(Guest g, uint32_t state, uint32_t out, uint32_t out_size);
// Whether XeCryptHmacSha's digest of the buffers starts with the first `verify_size` (at most 20) bytes given.
uint32_t XeCryptHmacShaVerify(Guest g, uint32_t key, uint32_t key_size, uint32_t in1, uint32_t size1, uint32_t in2,
                              uint32_t size2, uint32_t in3, uint32_t size3, uint32_t verify, uint32_t verify_size);
// Single DES on an XECRYPT_DES_STATE (one schedule of 16 subkeys, laid out as one third of XECRYPT_DES3_STATE).
void XeCryptDesKey(Guest g, uint32_t state, uint32_t key);
void XeCryptDesEcb(Guest g, uint32_t state, uint32_t in, uint32_t out, uint32_t encrypt);
void XeCryptDesCbc(Guest g, uint32_t state, uint32_t in, uint32_t size, uint32_t out, uint32_t feed, uint32_t encrypt);
// HMAC-SHA-1 of up to three buffers (empty ones skipped); a key over 64 bytes is hashed first.
void XeCryptHmacSha(Guest g, uint32_t key, uint32_t key_size, uint32_t in1, uint32_t size1, uint32_t in2, uint32_t size2,
                    uint32_t in3, uint32_t size3, uint32_t out, uint32_t out_size);
// RC4 on an XECRYPT_RC4_STATE (S, i, j). As the reference, the key schedule cycles over 16 key bytes whatever the size.
void XeCryptRc4Key(Guest g, uint32_t state, uint32_t key, uint32_t key_size);
void XeCryptRc4Ecb(Guest g, uint32_t state, uint32_t data, uint32_t size);
void XeCryptRc4(Guest g, uint32_t key, uint32_t key_size, uint32_t data, uint32_t size);
// AES-128 on an XECRYPT_AES_STATE (0x160 bytes: the 11 encryption round keys, then the decryption ones). CBC
// works in 16-byte blocks and leaves the last ciphertext block in `feed`.
void XeCryptAesKey(Guest g, uint32_t state, uint32_t key);
void XeCryptAesEcb(Guest g, uint32_t state, uint32_t in, uint32_t out, uint32_t encrypt);
void XeCryptAesCbc(Guest g, uint32_t state, uint32_t in, uint32_t size, uint32_t out, uint32_t feed, uint32_t encrypt);
// Triple DES (encrypt-decrypt-encrypt with three keys) on an XECRYPT_DES3_STATE: three schedules of 16 48-bit
// subkeys, each a little-endian 64-bit word as the reference stores them. Blocks are big-endian 64-bit words.
void XeCryptDes3Key(Guest g, uint32_t state, uint32_t keys);
void XeCryptDes3Ecb(Guest g, uint32_t state, uint32_t in, uint32_t out, uint32_t encrypt);
void XeCryptDes3Cbc(Guest g, uint32_t state, uint32_t in, uint32_t size, uint32_t out, uint32_t feed, uint32_t encrypt);
// Odd parity in each byte's low bit.
void XeCryptDesParity(Guest g, uint32_t in, uint32_t size, uint32_t out);
// Each 8-byte word byte-reversed, `count` words.
void XeCryptBnQwSwapDwQwLeBe(Guest g, uint32_t in, uint32_t out, uint32_t count);
// Random bytes from the host (the reference fills 0xFD).
void XeCryptRandom(Guest g, uint32_t buffer, uint32_t size);
// HMAC-SHA-1 with a console key: only key 0x19 (the retail key the reference knows); STATUS_UNSUCCESSFUL otherwise.
uint32_t XeKeysHmacSha(Guest g, uint32_t key_number, uint32_t in1, uint32_t size1, uint32_t in2, uint32_t size2, uint32_t in3,
                       uint32_t size3, uint32_t out, uint32_t out_size);
// Keys obscured with the key-obfuscation key (AES-ECB): obscuring, and CBC or HMAC with an obscured key.
uint32_t XeKeysObscureKey(Guest g, uint32_t in, uint32_t out);
uint32_t XeKeysAesCbcUsingKey(Guest g, uint32_t obscured_key, uint32_t in, uint32_t size, uint32_t out, uint32_t feed,
                              uint32_t encrypt);
uint32_t XeKeysHmacShaUsingKey(Guest g, uint32_t obscured_key, uint32_t in1, uint32_t size1, uint32_t in2, uint32_t size2,
                               uint32_t in3, uint32_t size3, uint32_t out, uint32_t out_size);

// The checksum of a console-signed blob: not computed (no known title depends on its value); the digest is zeroed.
void XeCryptRotSumSha(Guest g, uint32_t digest, uint32_t digest_size);
// A console's signature of a 20-byte SHA-1 `hash`, at `signature`: XE_CONSOLE_SIGNATURE, a 0x1A8-byte certificate
// (its size, the 5-byte console id) and 0x80 bytes. The console signs with its private key; here a digest keyed by
// `console`, the id of this machine, takes the key's place: only this machine's own signatures are recognised, and any
// change to the hash, the certificate or the signature is seen.
constexpr uint32_t kConsoleCertificateSize = 0x1A8, kConsoleSignatureSize = 0x228;
void XeKeysConsolePrivateKeySign(Guest g, uint32_t hash, uint32_t signature, uint64_t console);
// 1 for a signature of `hash` made by this machine, 0 otherwise; the same as a 32-bit word at `own` (may be null),
// which titles want set as well as the answer.
uint32_t XeKeysConsoleSignatureVerification(Guest g, uint32_t hash, uint32_t signature, uint32_t own, uint64_t console);
// Signatures made with the console's keys: accepted (1), as there is no key to check them against.
uint32_t XeCryptBnQwBeSigVerify();
// XeCryptBnQwNeRsaPubCrypt: out = in ^ e mod n with the public key at `key` (XECRYPT_RSA: the size in 64-bit words,
// the exponent, 8 bytes of padding, then the modulus). Numbers are arrays of big-endian 64-bit words, least significant
// word first. Returns 1, or 0 for a key of no size or an input not below the modulus (which the reference's
// BCrypt refuses).
uint32_t XeCryptBnQwNeRsaPubCrypt(Guest g, uint32_t in, uint32_t out, uint32_t key);
// XeCryptBnQwNeRsaPrvCrypt: out = in ^ d mod n with the private key at `key` (XECRYPT_RSAPRV: the XECRYPT_RSA header
// and modulus, then the primes P and Q, D mod (P - 1), D mod (Q - 1) and Q^-1 mod P, each half the modulus' words),
// by the Chinese remainder theorem. Numbers as XeCryptBnQwNeRsaPubCrypt. Returns 1, or 0 for a key of no size, of an
// odd size or above 4096 bits, even primes, or an input not below the modulus.
uint32_t XeCryptBnQwNeRsaPrvCrypt(Guest g, uint32_t in, uint32_t out, uint32_t key);
// XeCryptBnQwNeRsaKeyGen: a new key of `bits` (a multiple of 128 from 512 to 4096) with the odd public `exponent`
// (above 1): the public key (XECRYPT_RSA) at `pub`, the private key (XECRYPT_RSAPRV) at `prv`, P above Q. Returns 1, or
// 0 with nothing written for another size or exponent.
uint32_t XeCryptBnQwNeRsaKeyGen(Guest g, uint32_t bits, uint32_t exponent, uint32_t pub, uint32_t prv);
// XeKeysQwNeRsaPrvCrypt: the same with one of the console's private keys, which a host does not have:
// STATUS_UNSUCCESSFUL, the output left as it was.
inline uint32_t XeKeysQwNeRsaPrvCrypt(uint32_t, uint32_t, uint32_t) { return 0xC0000001; }
// The same for a PKCS #1 signature (1, as the reference).
uint32_t XeCryptBnDwLePkcs1Verify();
// The console's keys are not available: STATUS_UNSUCCESSFUL, the buffer zeroed.
uint32_t XeKeysGetKey(Guest g, uint32_t buffer, uint32_t size_ptr);

// --- step 12, seventh batch (source: Xenia Canary's xboxkrnl_crypt.cc and ExCrypt for the answers; FIPS 180-4 and
// PKCS #1 v1.5 for the results) ---

// SHA-512, streamed through XECRYPT_SHA512_STATE (0xC8 bytes: the byte count as 32 bits, 4 bytes of padding, eight
// big-endian state words, a 128-byte buffer). Final writes up to 64 bytes of digest, leaves the count as it was and the
// last padded block in the buffer.
void XeCryptSha512Init(Guest g, uint32_t state);
void XeCryptSha512Update(Guest g, uint32_t state, uint32_t input, uint32_t size);
void XeCryptSha512Final(Guest g, uint32_t state, uint32_t out, uint32_t out_size);
// The one-call digest on the host (64 bytes), for tests and benchmarks.
std::array<uint8_t, 64> Sha512Digest(const uint8_t* data, size_t size);
// `count` 64-bit words copied (overlap allowed).
void XeCryptBnQw_Copy(Guest g, uint32_t source, uint32_t dest, uint32_t count);
// The inverse of an odd 64-bit word modulo 2^64 (what XeCryptBnQwNeModMul takes for the modulus' low word).
uint64_t XeCryptBnQwNeModInv(uint64_t value);
// Montgomery's product out = a * b / 2^(64 * size) mod modulus, the kernel's way (the sums of a * b and m * modulus kept
// apart, subtracted at the end, the modulus added back unless the first is larger). Numbers as XeCryptBnQwNeRsaPubCrypt
// (big-endian words, least significant first); out may overlap the inputs.
void XeCryptBnQwNeModMul(Guest g, uint32_t a, uint32_t b, uint32_t out, uint64_t inverse, uint32_t modulus, uint32_t size);
// The 256-byte block XeCryptBnQwBeSigVerify compares a signature with (from the 20-byte hash and the 10-byte salt), as a
// BnQwNe number.
void XeCryptBnQwBeSigFormat(Guest g, uint32_t sig, uint32_t hash, uint32_t salt);
// A PKCS #1 v1.5 block for a SHA-1 hash as a little-endian number of `size` bytes (39 to 512, else all 0xFF): format 0
// the standard DigestInfo, 1 without its NULL parameters, 2 without DigestInfo.
void XeCryptBnDwLePkcs1Format(Guest g, uint32_t hash, uint32_t format, uint32_t sig, uint32_t size);
// The console's identity: a retail console, Xenia's fixed console id (5 bytes and its 12 hex digits, unterminated).
uint32_t XeKeysGetConsoleType(Guest g, uint32_t type_out);
uint32_t XeKeysGetConsoleID(Guest g, uint32_t raw, uint32_t hex);
// The size in bytes of a key vault entry (0 for an index the key vault does not hold).
uint32_t XeKeysGetKeyProperties(uint32_t key);

}  // namespace any360::sys
