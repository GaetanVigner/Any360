// host_crypt_bench: the digest calls of xboxkrnl's XeCrypt family at every size the perf index measures, three sides
// in one run on one pinned guest thread of a running reference runtime (ReXGlue, tool mode):
//   - Any360's call (any360::sys, "without the ABI": the function called with its guest addresses);
//   - ReXGlue's export (`__imp__<name>` through the PowerPC ABI) where the reference computes the digest; where its
//     export is a stub, the same digest through the reference's real export (SHA-256 through Init/Update/Final, the
//     streamed HMAC-SHA-1 through the one-call form) or none;
//   - the host's library (Windows CNG, BCryptHash) for the same digest.
// Every digest is compared byte for byte with the host library's (and the reference's where it has one) at the timed
// sizes and at the padding edges (55, 56, 63, 64, 111, 112, 119, 120, 127, 128 bytes).
// The floor rows: the latency of a dependent chain of sha1rnds4 and of sha256rnds2 (the SHA-1 and SHA-256 block's
// critical path: 20 and 32 of them), in core cycles from a calibrated chain of dependent adds, and the cost of an empty
// call through the same loop. tools/crypt_limits.py turns them into the bounds of LIMITS.md.
//   host_crypt_bench [repeats]   (results kept in docs/perf/archive/<date>-<step>/)
//   host_crypt_bench --check     (the digests only, nothing timed)
#include <rex/ppc.h>
#include <rex/runtime.h>
#include <rex/system/function_dispatcher.h>
#include <rex/system/kernel_state.h>
#include <rex/system/xmemory.h>
#include <rex/system/xthread.h>

#include <immintrin.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <functional>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#include <windows.h>
#include <bcrypt.h>
#undef CreateEvent
#endif

#include "any360/host/system.h"
#include "any360/sys/alloc_meter.h"
#include "any360/sys/crypt.h"

namespace {

using namespace any360::host::rexglue;
using any360::sys::Guest;
using Function = void (*)(PPCContext& ctx, uint8_t* base);

constexpr uint32_t kEntry = 0x82000000;
std::atomic<bool> g_done{false};
std::atomic<int> g_status{0};
rex::Runtime* g_runtime = nullptr;
uint32_t g_repeats = 7;
bool g_check_only = false;
double g_ns_per_cycle = 0;
uint8_t* g_base = nullptr;
volatile uint32_t g_sink = 0;

#if defined(_WIN32)
DWORD_PTR LowestProcessCpu() {
  DWORD_PTR process = 0, system = 0;
  if (!GetProcessAffinityMask(GetCurrentProcess(), &process, &system) || !process) return 1;
  return process & (~process + 1);
}
#endif

double AddChainNs(uint64_t adds) {
  uint64_t x = 0;
  const auto start = std::chrono::steady_clock::now();
  for (uint64_t i = 0; i < adds / 10; ++i) {
    asm volatile("add $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\t"
                 "add $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0\n\tadd $1, %0"
                 : "+r"(x));
  }
  const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
  if (x != adds / 10 * 10) std::abort();
  return ns / double(adds / 10 * 10);
}

double CalibrateNsPerCycle() {
  double best = 1e30;
  for (int r = 0; r < 5; ++r) best = std::min(best, AddChainNs(200000000));
  return best;
}

#define ANY360_X8(op) op op op op op op op op

[[gnu::target("sha,sse4.1")]] [[gnu::noinline]] __m128i Sha1Chain(__m128i a, __m128i b, uint64_t n) {
  for (uint64_t i = 0; i < n; ++i) {
    ANY360_X8(a = _mm_sha1rnds4_epu32(a, b, 0);)
    asm volatile("" : "+x"(a));
  }
  return a;
}

[[gnu::target("sha,sse4.1")]] [[gnu::noinline]] __m128i Sha256Chain(__m128i s0, __m128i s1, __m128i m, uint64_t n) {
  for (uint64_t i = 0; i < n; ++i) {
    ANY360_X8(s1 = _mm_sha256rnds2_epu32(s1, s0, m); s0 = _mm_sha256rnds2_epu32(s0, s1, m);)
    asm volatile("" : "+x"(s0), "+x"(s1));
  }
  return _mm_xor_si128(s0, s1);
}

// A table load indexed by the previous load (L1-resident table, base + index addressing as the DES rounds use).
[[gnu::noinline]] uint32_t LoadChain(const uint32_t* table, uint32_t at, uint64_t n) {
  for (uint64_t i = 0; i < n; ++i) {
    ANY360_X8(at = table[at];)
    asm volatile("" : "+r"(at));
  }
  return at;
}

// Cycles a chained operation: each run timed between two add-chain calibrations, the slower of the two taken as the
// cycle (the fastest ratio over the runs), so a clock change between calibration and run cannot shorten it.
template <typename F>
double CyclesPerOp(F&& chain, uint64_t ops) {
  double best = 1e30;
  for (int r = 0; r < 9; ++r) {
    const double before = AddChainNs(20000000);
    const auto t0 = std::chrono::steady_clock::now();
    chain();
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count();
    const double after = AddChainNs(20000000);
    best = std::min(best, ns / double(ops) / std::max(before, after));
  }
  return best;
}

struct Measure {
  double ns = 0, bytes = 0, allocations = 0;
};

uint32_t CallsFor(uint32_t size) { return std::clamp<uint32_t>(40000000u / (size + 256), 2000u, 400000u); }

Measure Time(uint32_t calls, const std::function<void()>& call) {
  Measure m{1e30, 0, 0};
  uint64_t total = 0, bytes = 0, allocs = 0;
  call();
  for (uint32_t r = 0; r < g_repeats; ++r) {
    const auto before = any360::sys::ThreadAllocations();
    const auto t0 = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < calls; ++i) call();
    const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - t0).count() / calls;
    const auto spent = any360::sys::ThreadAllocations() - before;
    total += calls, bytes += spent.bytes, allocs += spent.count;
    m.ns = std::min(m.ns, ns);
  }
  m.bytes = double(bytes) / double(total), m.allocations = double(allocs) / double(total);
  return m;
}

[[gnu::noinline]] void Empty(Guest, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t, uint32_t) {
  asm volatile("");
}

// A call through the PowerPC ABI: r3..r10, then the arguments past the eighth as both sides read them (a 32-bit word
// at r1 + 0x54, one 8-byte slot each).
struct Abi {
  PPCContext start;
  uint32_t frame = 0;
  void operator()(Function f, std::initializer_list<uint32_t> args) const {
    PPCContext ctx = start;
    ctx.r1.u64 = frame;
    PPCRegister* regs[] = {&ctx.r3, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10};
    unsigned i = 0;
    for (const uint32_t a : args) {
      if (i < 8) {
        regs[i]->u64 = a;
      } else {
        Guest{g_base}.Store32(frame + 0x54 + (i - 8) * 8, a);
      }
      ++i;
    }
    ctx.lr = 0x82000000;
    f(ctx, g_base);
  }
};

#if defined(_WIN32)
struct Cng {
  BCRYPT_ALG_HANDLE handle = nullptr;
  Cng(const wchar_t* id, ULONG flags) {
    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&handle, id, nullptr, flags))) handle = nullptr;
  }
  ~Cng() {
    if (handle) BCryptCloseAlgorithmProvider(handle, 0);
  }
  void Hash(const uint8_t* key, uint32_t key_size, const uint8_t* data, uint32_t size, uint8_t* out, uint32_t out_size) const {
    BCryptHash(handle, const_cast<PUCHAR>(key), key_size, const_cast<PUCHAR>(data), size, out, out_size);
  }
};
#endif

#if defined(_WIN32)
struct CngDes {
  BCRYPT_ALG_HANDLE handle = nullptr;
  BCRYPT_KEY_HANDLE key = nullptr;
  explicit CngDes(const uint8_t* bytes, const wchar_t* id = BCRYPT_DES_ALGORITHM, ULONG size = 8) {
    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&handle, id, nullptr, 0))) {
      BCryptGenerateSymmetricKey(handle, &key, nullptr, 0, const_cast<PUCHAR>(bytes), size, 0);
    }
  }
  ~CngDes() {
    if (key) BCryptDestroyKey(key);
    if (handle) BCryptCloseAlgorithmProvider(handle, 0);
  }
  void Cbc(bool encrypt, const uint8_t* in, uint32_t size, uint8_t* out, const uint8_t* feed) const {
    uint8_t iv[8];
    std::memcpy(iv, feed, 8);
    ULONG done = 0;
    if (encrypt) {
      BCryptEncrypt(key, const_cast<PUCHAR>(in), size, nullptr, iv, 8, out, size, &done, 0);
    } else {
      BCryptDecrypt(key, const_cast<PUCHAR>(in), size, nullptr, iv, 8, out, size, &done, 0);
    }
  }
};
#endif

void Row(const char* name, uint32_t size, const Measure& ours, const char* versus, double versus_ns, double host_ns) {
  std::printf("  %-36s | %6u B | %10.1f | %6.1f %6.3f | %-8s %10.1f | host %10.1f\n", name, size, ours.ns, ours.bytes,
              ours.allocations, versus, versus_ns, host_ns);
}

void Mismatch(const char* name, uint32_t size, const char* against) {
  std::printf("  !! %s at %u bytes differs from %s\n", name, size, against);
  g_status = 1;
}

void Entry(PPCContext& ctx, uint8_t* base) {
#if defined(_WIN32)
  SetThreadAffinityMask(GetCurrentThread(), LowestProcessCpu());
  SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_HIGHEST);
#endif
  g_base = base;
  std::string error;
  SystemOptions options;
  options.kernel_heap_size = 16 << 20;
  if (!StartSystem(options, error)) {
    std::printf("host_crypt_bench: StartSystem: %s\n", error.c_str());
    g_status = 2, g_done = true;
    return;
  }
  const Guest g{base};
  const uint32_t arena = g_runtime->memory()->SystemHeapAlloc(0x30000);
  const uint32_t kIn = arena, kOut = arena + 0x10000, kState = arena + 0x10400, kKey = arena + 0x10800,
                 kTheirs = arena + 0x10C00, kDesState = arena + 0x10D00, kFeed = arena + 0x10E00,
                 kDesKey = arena + 0x10E40, kDesOut = arena + 0x11000, kBn = arena + 0x21000, kSig = arena + 0x22000,
                 kDes3State = arena + 0x23000, kDes3Key = arena + 0x23200, kStack = arena + 0x2F000;
  for (uint32_t i = 0; i < 0x10000; ++i) g.Store8(kIn + i, uint8_t(i * 131 + 7));
  std::memset(g.host(kKey), 0x0b, 64);
  const Abi abi{ctx, kStack};

  const Function rex_sha = ReferenceExport("__imp__XeCryptSha");
  const Function rex_sha256_init = ReferenceExport("__imp__XeCryptSha256Init");
  const Function rex_sha256_update = ReferenceExport("__imp__XeCryptSha256Update");
  const Function rex_sha256_final = ReferenceExport("__imp__XeCryptSha256Final");
  const Function rex_hmac_sha = ReferenceExport("__imp__XeCryptHmacSha");
  const Function rex_key_properties = ReferenceExport("__imp__XeKeysGetKeyProperties");
  if (!rex_sha || !rex_sha256_init || !rex_sha256_update || !rex_sha256_final || !rex_hmac_sha || !rex_key_properties) {
    std::printf("host_crypt_bench: the runtime lacks one of the reference's crypt exports\n");
    g_status = 2, g_done = true;
    return;
  }
#if defined(_WIN32)
  const Cng md5(BCRYPT_MD5_ALGORITHM, 0), sha1(BCRYPT_SHA1_ALGORITHM, 0), sha256(BCRYPT_SHA256_ALGORITHM, 0),
      sha512(BCRYPT_SHA512_ALGORITHM, 0), hmac_md5(BCRYPT_MD5_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG),
      hmac_sha1(BCRYPT_SHA1_ALGORITHM, BCRYPT_ALG_HANDLE_HMAC_FLAG);
#endif
  uint8_t host_out[64];
  uint8_t* const ours_out = g.host(kOut);
  uint8_t* const theirs_out = g.host(kTheirs);

  auto any_sha = [&](uint32_t n) { any360::sys::XeCryptSha(g, kIn, n, 0, 0, 0, 0, kOut, 20); };
  auto rex_sha_call = [&](uint32_t n) { abi(rex_sha, {kIn, n, 0, 0, 0, 0, kTheirs, 20}); };
  auto any_sha256 = [&](uint32_t n) { any360::sys::XeCryptSha256(g, kIn, n, 0, 0, 0, 0, kOut, 32); };
  auto rex_sha256 = [&](uint32_t n) {
    abi(rex_sha256_init, {kState + 0x200});
    abi(rex_sha256_update, {kState + 0x200, kIn, n});
    abi(rex_sha256_final, {kState + 0x200, kTheirs, 32});
  };
  auto any_md5 = [&](uint32_t n) { any360::sys::XeCryptMd5(g, kIn, n, 0, 0, 0, 0, kOut, 16); };
  auto any_md5_streamed = [&](uint32_t n) {
    any360::sys::XeCryptMd5Init(g, kState);
    for (uint32_t at = 0; at < n; at += 64) any360::sys::XeCryptMd5Update(g, kState, kIn + at, std::min(64u, n - at));
    any360::sys::XeCryptMd5Final(g, kState, kOut, 16);
  };
  auto any_sha512 = [&](uint32_t n) {
    any360::sys::XeCryptSha512Init(g, kState);
    any360::sys::XeCryptSha512Update(g, kState, kIn, n);
    any360::sys::XeCryptSha512Final(g, kState, kOut, 64);
  };
  auto any_hmac_md5 = [&](uint32_t n) { any360::sys::XeCryptHmacMd5(g, kKey, 16, kIn, n, 0, 0, 0, 0, kOut, 16); };
  auto any_hmac_sha = [&](uint32_t n) { any360::sys::XeCryptHmacSha(g, kKey, 20, kIn, n, 0, 0, 0, 0, kOut, 20); };
  auto rex_hmac_sha_call = [&](uint32_t n) { abi(rex_hmac_sha, {kKey, 20, kIn, n, 0, 0, 0, 0, kTheirs, 20}); };
  auto any_hmac_sha_streamed = [&](uint32_t n) {
    any360::sys::XeCryptHmacShaInit(g, kState, kKey, 20);
    any360::sys::XeCryptHmacShaUpdate(g, kState, kIn, n);
    any360::sys::XeCryptHmacShaFinal(g, kState, kOut, 20);
  };

  // Bit-exactness first: the timed sizes and the padding edges.
  for (uint32_t n : {0u, 1u, 16u, 55u, 56u, 63u, 64u, 65u, 111u, 112u, 119u, 120u, 127u, 128u, 129u, 256u, 1000u, 1024u,
                     4096u, 65536u}) {
#if defined(_WIN32)
    const uint8_t* in = g.host(kIn);
    const uint8_t* key = g.host(kKey);
    any_sha(n), rex_sha_call(n), sha1.Hash(nullptr, 0, in, n, host_out, 20);
    if (std::memcmp(ours_out, host_out, 20)) Mismatch("XeCryptSha", n, "CNG");
    if (std::memcmp(ours_out, theirs_out, 20)) Mismatch("XeCryptSha", n, "ReXGlue");
    any_sha256(n), rex_sha256(n), sha256.Hash(nullptr, 0, in, n, host_out, 32);
    if (std::memcmp(ours_out, host_out, 32)) Mismatch("XeCryptSha256", n, "CNG");
    if (std::memcmp(ours_out, theirs_out, 32)) Mismatch("XeCryptSha256", n, "ReXGlue Init+Update+Final");
    any_md5(n), md5.Hash(nullptr, 0, in, n, host_out, 16);
    if (std::memcmp(ours_out, host_out, 16)) Mismatch("XeCryptMd5", n, "CNG");
    any_sha512(n), sha512.Hash(nullptr, 0, in, n, host_out, 64);
    if (std::memcmp(ours_out, host_out, 64)) Mismatch("XeCryptSha512", n, "CNG");
    any_hmac_md5(n), hmac_md5.Hash(key, 16, in, n, host_out, 16);
    if (std::memcmp(ours_out, host_out, 16)) Mismatch("XeCryptHmacMd5", n, "CNG");
    any_hmac_sha(n), rex_hmac_sha_call(n), hmac_sha1.Hash(key, 20, in, n, host_out, 20);
    if (std::memcmp(ours_out, host_out, 20)) Mismatch("XeCryptHmacSha", n, "CNG");
    if (std::memcmp(ours_out, theirs_out, 20)) Mismatch("XeCryptHmacSha", n, "ReXGlue");
    any_hmac_sha_streamed(n);
    if (std::memcmp(ours_out, host_out, 20)) Mismatch("HmacSha Init+Update+Final", n, "CNG");
    std::memcpy(g.host(kOut + 0x80), host_out, 20);
    if (!any360::sys::XeCryptHmacShaVerify(g, kKey, 20, kIn, n, 0, 0, 0, 0, kOut + 0x80, 20)) {
      Mismatch("XeCryptHmacShaVerify", n, "CNG (a match refused)");
    }
    g.Store8(kOut + 0x80, uint8_t(host_out[0] ^ 1));
    if (any360::sys::XeCryptHmacShaVerify(g, kKey, 20, kIn, n, 0, 0, 0, 0, kOut + 0x80, 20)) {
      Mismatch("XeCryptHmacShaVerify", n, "CNG (a mismatch accepted)");
    }
#endif
  }

#if defined(_WIN32)
  for (uint32_t i = 0; i < 8; ++i) g.Store8(kDesKey + i, uint8_t(0x13 + 0x2F * i)), g.Store8(kFeed + i, uint8_t(0xA5 ^ i));
  any360::sys::XeCryptDesKey(g, kDesState, kDesKey);
  const CngDes des(g.host(kDesKey));
  for (uint32_t n : {8u, 16u, 64u, 1024u, 65536u}) {
    std::vector<uint8_t> host_des(n);
    for (const uint32_t encrypt : {1u, 0u}) {
      uint8_t feed[8];
      std::memcpy(feed, g.host(kFeed), 8);
      any360::sys::XeCryptDesCbc(g, kDesState, kIn, n, kDesOut, kFeed, encrypt);
      des.Cbc(encrypt, g.host(kIn), n, host_des.data(), feed);
      std::memcpy(g.host(kFeed), feed, 8);
      if (std::memcmp(g.host(kDesOut), host_des.data(), n)) Mismatch(encrypt ? "XeCryptDesCbc" : "XeCryptDesCbc decrypt", n, "CNG");
    }
  }
  {
    // One ECB block is CBC's first block with a zero feed.
    const uint8_t zero[8] = {};
    uint8_t host_block[8];
    any360::sys::XeCryptDesEcb(g, kDesState, kIn, kDesOut, 1);
    des.Cbc(true, g.host(kIn), 8, host_block, zero);
    if (std::memcmp(g.host(kDesOut), host_block, 8)) Mismatch("XeCryptDesEcb", 8, "CNG");
  }
  for (uint32_t i = 0; i < 24; ++i) g.Store8(kDes3Key + i, uint8_t(0x31 + 0x3B * i));
  any360::sys::XeCryptDes3Key(g, kDes3State, kDes3Key);
  const CngDes des3(g.host(kDes3Key), BCRYPT_3DES_ALGORITHM, 24);
  for (uint32_t n : {8u, 64u, 1024u, 65536u}) {
    std::vector<uint8_t> host_des(n);
    for (const uint32_t encrypt : {1u, 0u}) {
      uint8_t feed[8];
      std::memcpy(feed, g.host(kFeed), 8);
      any360::sys::XeCryptDes3Cbc(g, kDes3State, kIn, n, kDesOut, kFeed, encrypt);
      des3.Cbc(encrypt, g.host(kIn), n, host_des.data(), feed);
      std::memcpy(g.host(kFeed), feed, 8);
      if (std::memcmp(g.host(kDesOut), host_des.data(), n)) Mismatch(encrypt ? "XeCryptDes3Cbc" : "XeCryptDes3Cbc decrypt", n, "CNG");
    }
  }
  for (uint32_t n : {0u, 1u, 55u, 56u, 63u, 64u, 65u, 127u, 128u, 1000u, 65536u}) {
    uint8_t host_md5[16];
    any_md5_streamed(n);
    md5.Hash(nullptr, 0, g.host(kIn), n, host_md5, 16);
    if (std::memcmp(g.host(kOut), host_md5, 16)) Mismatch("Md5 Init+Update/64+Final (0x54)", n, "CNG");
  }
#endif
  if (g_check_only) {
    std::printf("host_crypt_bench --check: %s\n", g_status ? "digests differ" : "all digests match CNG and ReXGlue");
    g_done = true;
    return;
  }
  g_ns_per_cycle = CalibrateNsPerCycle();
  constexpr uint64_t kChain = 20000000;
  const __m128i seed = _mm_set_epi32(1, 2, 3, 4);
  __m128i sink = seed;
  const double sha1_latency = CyclesPerOp([&] { sink = Sha1Chain(sink, seed, kChain / 8); }, kChain);
  const double sha256_latency = CyclesPerOp([&] { sink = Sha256Chain(sink, seed, seed, kChain / 16); }, kChain);
  g_sink = g_sink + uint32_t(_mm_cvtsi128_si32(sink));
  alignas(64) uint32_t chase[64];
  for (uint32_t i = 0; i < 64; ++i) chase[i] = (i * 37 + 11) & 63;
  uint32_t at = 0;
  const double load_latency = CyclesPerOp([&] { at = LoadChain(chase, at, kChain / 8); }, kChain);
  g_sink = g_sink + at;
  const Measure floor = Time(1000000, [&] { Empty(g, kIn, 0, 0, 0, 0, 0, kOut, 20); });
  std::printf("host_crypt_bench: best of %u runs, %.3f ns a core cycle (%.2f GHz)\n", g_repeats, g_ns_per_cycle,
              1.0 / g_ns_per_cycle);
  std::printf("  latency: sha1rnds4 %.2f cycles, sha256rnds2 %.2f cycles, L1 load %.2f cycles (dependent chains of %llu)\n",
              sha1_latency, sha256_latency, load_latency, (unsigned long long)kChain);
  std::printf("  floor: an empty call through the same loop %.2f ns\n", floor.ns);
  std::printf("  %-36s | %8s | %10s | %6s %6s | %-8s %10s | host %10s\n", "row", "size", "ns", "bytes", "allocs", "versus",
              "ns", "ns");

  const uint32_t sizes[] = {0, 16, 64, 256, 1024, 4096, 65536};
  [[maybe_unused]] const uint8_t* in = g.host(kIn);
  [[maybe_unused]] const uint8_t* key = g.host(kKey);
  auto host = [&](const std::function<void()>& call, uint32_t calls) {
#if defined(_WIN32)
    return Time(calls, call).ns;
#else
    (void)call, (void)calls;
    return 0.0;
#endif
  };
  for (uint32_t n : sizes) {
    const uint32_t c = CallsFor(n);
    Row("XeCryptSha", n, Time(c, [&] { any_sha(n); }), "original", Time(c, [&] { rex_sha_call(n); }).ns,
        host([&] { sha1.Hash(nullptr, 0, in, n, host_out, 20); }, c));
  }
  for (uint32_t n : sizes) {
    const uint32_t c = CallsFor(n);
    Row("XeCryptSha256", n, Time(c, [&] { any_sha256(n); }), "original", Time(c, [&] { rex_sha256(n); }).ns,
        host([&] { sha256.Hash(nullptr, 0, in, n, host_out, 32); }, c));
  }
  for (uint32_t n : sizes) {
    const uint32_t c = CallsFor(n);
    const double h = host([&] { sha512.Hash(nullptr, 0, in, n, host_out, 64); }, c);
    Row("XeCryptSha512 Init+Update+Final", n, Time(c, [&] { any_sha512(n); }), "host", h, h);
  }
  for (uint32_t n : sizes) {
    const uint32_t c = CallsFor(n);
    const double h = host([&] { md5.Hash(nullptr, 0, in, n, host_out, 16); }, c);
    Row("XeCryptMd5", n, Time(c, [&] { any_md5(n); }), "host", h, h);
  }
  for (uint32_t n : sizes) {
    const uint32_t c = CallsFor(n);
    const double h = host([&] { hmac_md5.Hash(key, 16, in, n, host_out, 16); }, c);
    Row("XeCryptHmacMd5", n, Time(c, [&] { any_hmac_md5(n); }), "host", h, h);
  }
  for (uint32_t n : sizes) {
    const uint32_t c = CallsFor(n);
    Row("HmacSha Init+Update+Final (0xB0)", n, Time(c, [&] { any_hmac_sha_streamed(n); }), "original",
        Time(c, [&] { rex_hmac_sha_call(n); }).ns, host([&] { hmac_sha1.Hash(key, 20, in, n, host_out, 20); }, c));
  }
  for (uint32_t n : sizes) {
    const uint32_t c = CallsFor(n);
    any_hmac_sha(n);
    std::memcpy(g.host(kOut + 0x80), ours_out, 20);
    const double h = host([&] {
      hmac_sha1.Hash(key, 20, in, n, host_out, 20);
      g_sink = g_sink + uint32_t(std::memcmp(host_out, g.host(kOut + 0x80), 20) == 0);
    }, c);
    Row("XeCryptHmacShaVerify", n, Time(c, [&] {
          g_sink = g_sink + any360::sys::XeCryptHmacShaVerify(g, kKey, 20, kIn, n, 0, 0, 0, 0, kOut + 0x80, 20);
        }),
        "host", h, h);
  }
  // A new key every call (the pad states kept for a repeated key do not help): the cost of a first use.
  for (uint32_t n : {0u, 256u}) {
    const uint32_t c = 200000;
    uint8_t flip = 0;
    const double h = host([&] {
      g.Store8(kKey, ++flip);
      hmac_md5.Hash(key, 16, in, n, host_out, 16);
    }, c);
    Row("XeCryptHmacMd5 (new key each call)", n, Time(c, [&] {
          g.Store8(kKey, ++flip);
          any_hmac_md5(n);
        }),
        "host", h, h);
    const double hs = host([&] {
      g.Store8(kKey, ++flip);
      hmac_sha1.Hash(key, 20, in, n, host_out, 20);
    }, c);
    Row("XeCryptHmacSha (new key each call)", n, Time(c, [&] {
          g.Store8(kKey, ++flip);
          any_hmac_sha(n);
        }),
        "original", Time(c, [&] {
          g.Store8(kKey, ++flip);
          rex_hmac_sha_call(n);
        }).ns,
        hs);
  }
  for (uint32_t n : {8u, 64u, 1024u, 65536u}) {
    const uint32_t c = CallsFor(n * 4);
    const double h = host([&] { des.Cbc(true, in, n, g.host(kDesOut), g.host(kFeed)); }, c);
    Row("XeCryptDesCbc", n, Time(c, [&] { any360::sys::XeCryptDesCbc(g, kDesState, kIn, n, kDesOut, kFeed, 1); }), "host",
        h, h);
  }
  for (uint32_t n : {8u, 1024u}) {
    const uint32_t c = CallsFor(n * 4);
    const double h = host([&] { des.Cbc(false, in, n, g.host(kDesOut), g.host(kFeed)); }, c);
    Row("XeCryptDesCbc decrypt", n, Time(c, [&] { any360::sys::XeCryptDesCbc(g, kDesState, kIn, n, kDesOut, kFeed, 0); }),
        "host", h, h);
  }
  Row("XeCryptDesKey (0x80)", 8, Time(200000, [&] { any360::sys::XeCryptDesKey(g, kTheirs, kDesKey); }), "-", 0.0, 0.0);
  {
    const uint8_t zero[8] = {};
    uint8_t block[8];
    const double h = host([&] { des.Cbc(true, in, 8, block, zero); }, 200000);
    Row("XeCryptDesEcb", 8, Time(200000, [&] { any360::sys::XeCryptDesEcb(g, kDesState, kIn, kDesOut, 1); }), "host", h, h);
  }
  Row("XeCryptDes3Key (0x180)", 24, Time(100000, [&] { any360::sys::XeCryptDes3Key(g, kSig, kDes3Key); }), "-", 0.0, 0.0);
  for (uint32_t n : {8u, 64u, 1024u, 65536u}) {
    const uint32_t c = CallsFor(n * 12);
    const double h = host([&] { des3.Cbc(true, in, n, g.host(kDesOut), g.host(kFeed)); }, c);
    Row("XeCryptDes3Cbc", n, Time(c, [&] { any360::sys::XeCryptDes3Cbc(g, kDes3State, kIn, n, kDesOut, kFeed, 1); }), "host",
        h, h);
  }
  for (uint32_t n : {8u, 1024u}) {
    const uint32_t c = CallsFor(n * 12);
    const double h = host([&] { des3.Cbc(false, in, n, g.host(kDesOut), g.host(kFeed)); }, c);
    Row("XeCryptDes3Cbc decrypt", n, Time(c, [&] { any360::sys::XeCryptDes3Cbc(g, kDes3State, kIn, n, kDesOut, kFeed, 0); }),
        "host", h, h);
  }
  for (uint32_t n : sizes) {
    const uint32_t c = CallsFor(n);
    const double h = host([&] { md5.Hash(nullptr, 0, in, n, host_out, 16); }, c);
    Row("Md5 Init+Update/64+Final (0x54)", n, Time(c, [&] { any_md5_streamed(n); }), "host", h, h);
  }
  // Numbers of 1024, 2048 and 4096 bits (16, 32, 64 words), the modulus odd with its top bit set.
  const uint32_t kA = kBn, kB = kBn + 0x200, kM = kBn + 0x400, kR = kBn + 0x600;
  for (uint32_t i = 0; i < 64; ++i) {
    g.Store64(kA + 8 * i, 0x9E3779B97F4A7C15ull * (i + 1)), g.Store64(kB + 8 * i, 0xC2B2AE3D27D4EB4Full * (i + 3));
    g.Store64(kM + 8 * i, 0xFF51AFD7ED558CCDull * (i + 7) | (i == 63 ? 1ull << 63 : 0) | (i == 0 ? 1 : 0));
  }
  const uint64_t inverse = any360::sys::XeCryptBnQwNeModInv(g.Load64(kM));
  for (uint32_t words : {16u, 32u, 64u}) {
    g.Store64(kM + 8 * (words - 1), g.Load64(kM + 8 * (words - 1)) | 1ull << 63);
    Row("XeCryptBnQwNeModMul", words * 8, Time(words == 64 ? 20000 : 100000, [&] {
          any360::sys::XeCryptBnQwNeModMul(g, kA, kB, kR, inverse, kM, words);
        }),
        "-", 0.0, 0.0);
  }
  uint64_t v = 0x123456789ABCDEF1ull;
  Row("XeCryptBnQwNeModInv", 8, Time(1000000, [&] { v = any360::sys::XeCryptBnQwNeModInv(v) | 1; }), "-", 0.0, 0.0);
  g_sink = g_sink + uint32_t(v);
  for (uint32_t words : {16u, 64u}) {
    const double h = Time(1000000, [&] { std::memmove(g.host(kR), g.host(kA), size_t(words) * 8); }).ns;
    Row("XeCryptBnQw_Copy", words * 8, Time(1000000, [&] { any360::sys::XeCryptBnQw_Copy(g, kA, kR, words); }), "host", h, h);
  }
  Row("XeCryptBnDwLePkcs1Format", 256, Time(1000000, [&] { any360::sys::XeCryptBnDwLePkcs1Format(g, kIn, 0, kR, 256); }), "-",
      0.0, 0.0);
  Row("XeKeysGetConsoleID", 5, Time(1000000, [&] { any360::sys::XeKeysGetConsoleID(g, kOut, kOut + 16); }), "-", 0.0, 0.0);
  Row("XeKeysGetConsoleType", 4, Time(1000000, [&] { any360::sys::XeKeysGetConsoleType(g, kOut); }), "-", 0.0, 0.0);
  std::memcpy(g.host(kKey), "XBOX360SVC", 10);
  Row("XeCryptBnQwBeSigFormat", 256, Time(200000, [&] { any360::sys::XeCryptBnQwBeSigFormat(g, kSig, kIn, kKey); }), "-", 0.0,
      0.0);
  uint32_t property = 0;
  Row("XeKeysGetKeyProperties", 0, Time(1000000, [&] { g_sink = g_sink + any360::sys::XeKeysGetKeyProperties(property++ & 0x7F); }),
      "original", Time(1000000, [&] { abi(rex_key_properties, {property++ & 0x7F}); }).ns, 0.0);
  g_done = true;
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--check") == 0) {
    g_check_only = true;
  } else if (argc > 1) {
    g_repeats = uint32_t(std::max(1, std::atoi(argv[1])));
  }
  const std::filesystem::path root = std::filesystem::temp_directory_path() / "any360-host-crypt-bench";
  std::filesystem::create_directories(root);
  rex::Runtime runtime(root);
  rex::RuntimeConfig config;
  config.tool_mode = true;
  if (runtime.Setup(std::move(config)) != 0) {
    std::printf("host_crypt_bench: the reference runtime did not set up\n");
    return 2;
  }
  g_runtime = &runtime;
  auto* dispatcher = runtime.function_dispatcher();
  if (!dispatcher->InitializeFunctionTable(kEntry, 0x10000, kEntry, 0x20000, true) || !dispatcher->SetFunction(kEntry, &Entry)) {
    std::printf("host_crypt_bench: cannot register the guest function\n");
    return 2;
  }
  auto thread = rex::system::make_object<rex::system::XThread>(runtime.kernel_state(), 256 * 1024, 0, kEntry, 0, 0, true, true);
  if (thread->Create() != 0) {
    std::printf("host_crypt_bench: cannot create the guest thread\n");
    return 2;
  }
  const auto deadline = std::chrono::steady_clock::now() + std::chrono::minutes(20);
  while (!g_done && std::chrono::steady_clock::now() < deadline) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  std::fflush(stdout);
  std::_Exit(g_done ? g_status.load() : 3);
}
