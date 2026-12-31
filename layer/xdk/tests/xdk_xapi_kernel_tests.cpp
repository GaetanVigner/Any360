// XAPI's functions over one kernel or xam call (any360/xdk/xapi_kernel.h) against the title's own (tools/xapi_kernel.py,
// from its generated code, their callees with them), the kernel scripted the same on both sides. Compared: the calls in
// their order, their arguments and what those point to, r1 and the frame's back chain at each, r3, r1, r13-r31, every
// byte of memory above the call's stack. The control runs the next function's native, which must be caught.
// Run: xdk_xapi_kernel_tests <title>   (77: the title has none here)
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <random>
#include <string_view>
#include <vector>

#include "xdk_test.h"
#include "xdk_xapi_kernel_calls.h"

using namespace xdk_test;

namespace {

constexpr uint32_t kPcr = 0x1000, kThread = 0x2000, kObjects = 0x8000, kTop = kArena - 0x4000, kUnder = kTop - 0x1000;

uint32_t Get(const Memory& m, uint32_t at) { return any360::xdk::detail::GuestWord(m, at); }
void Put(const Memory& m, uint32_t at, uint32_t v) { any360::xdk::detail::StoreBig32(m, at, v); }

// What the kernel answers, and what one side asked it.
struct Script {
  uint64_t answers[8];
  uint32_t version, state[8], dpc_from;
};
Script g_script;
std::vector<uint64_t> g_log;
uint32_t g_calls = 0;

int Arguments(Call call) {
  switch (call) {
    case Call::kNtClearEvent:
    case Call::kNtClose:
    case Call::kRtlNtStatusToDosError:
    case Call::kXamUserGetSigninState: return 1;
    case Call::kNtSetEvent:
    case Call::kNtPulseEvent:
    case Call::kNtReleaseMutant:
    case Call::kMmFreePhysicalMemory:
    case Call::kXMsgCancelIORequest:
    case Call::kRtlInitAnsiString: return 2;
    case Call::kNtReleaseSemaphore:
    case Call::kKeDelayExecutionThread:
    case Call::kXamUserGetXUID:
    case Call::kXamUserCheckPrivilege: return 3;
    case Call::kNtWaitForSingleObjectEx:
    case Call::kNtCreateEvent: return 4;
    default: return 0;
  }
}

}  // namespace

void Import(Ctx& ctx, const Memory& m, Call call) {
  CHECK(call != Call::kUnknown);
  const uint64_t arguments[] = {ctx.r3.u64, ctx.r4.u64, ctx.r5.u64, ctx.r6.u64};
  g_log.push_back(uint64_t(call));
  g_log.insert(g_log.end(), arguments, arguments + Arguments(call));
  g_log.push_back(ctx.r1.u64);
  if (ctx.r1.u32 < kTop) g_log.push_back(Get(m, ctx.r1.u32));
  const auto pointed = [&](uint64_t at, int words) {
    for (int i = 0; at && i < words; ++i) g_log.push_back(Get(m, uint32_t(at) + 4 * i));
  };
  if (call == Call::kNtWaitForSingleObjectEx) pointed(ctx.r6.u64, 2);
  if (call == Call::kKeDelayExecutionThread) pointed(ctx.r5.u64, 2);
  if (call == Call::kNtCreateEvent) pointed(ctx.r4.u64, 3);
  if (call == Call::kNtCreateEvent && ctx.r4.u32) pointed(Get(m, ctx.r4.u32 + 4), 2);
  const uint32_t n = g_calls++;
  const uint64_t answer = g_script.answers[n % 8];
  switch (call) {
    case Call::kNtCreateEvent: Put(m, ctx.r3.u32, uint32_t(answer * 0x9E3779B1u)); break;
    case Call::kRtlInitAnsiString: Put(m, ctx.r3.u32, 0x00050006), Put(m, ctx.r3.u32 + 4, ctx.r4.u32); break;
    default: break;
  }
  if (n == g_script.dpc_from) Put(m, kPcr + 336, 1);
  ctx.r3.u64 = call == Call::kXamGetSystemVersion     ? g_script.version
               : call == Call::kXamUserGetSigninState ? g_script.state[n % 8]
               : n >= 6 && uint32_t(answer) == 257    ? 0
                                                      : answer;
  for (auto* r : {&ctx.r0, &ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12})
    r->u64 = answer * 0x9E3779B97F4A7C15ull + n;
}

namespace {

std::vector<uint64_t> Kept(const Ctx& c) {
  return {c.r1.u64,  c.r13.u64, c.r14.u64, c.r15.u64, c.r16.u64, c.r17.u64, c.r18.u64, c.r19.u64, c.r20.u64, c.r21.u64,
          c.r22.u64, c.r23.u64, c.r24.u64, c.r25.u64, c.r26.u64, c.r27.u64, c.r28.u64, c.r29.u64, c.r30.u64, c.r31.u64};
}

struct Sides {
  uint32_t calls = 0, different = 0, failures = 0, waited_again = 0;
};

Sides Compare(const TitleModel& model, int native, uint32_t seed) {
  Pair memory(seed);
  std::mt19937_64 rng(seed);
  Sides out;
  static constexpr uint32_t kStatuses[] = {0,          1,          192,        257,        258,        128,
                                           0x40000000, 0x40000001, 0x40000024, 0x80000005, 0xC0000008, 0xC0000022,
                                           0x80070005, 0x800704C6, 0x80004005, 0xFFFFFFFF, 0x7FFFFFFF, 0xA0070012};
  static constexpr uint32_t kFlags[] = {0, 1, 255, 256, 0x101, 0x100};
  static constexpr uint32_t kTimes[] = {0, 1, 16, 1000, 0x7FFFF, 0xFFFFFFFE, 0xFFFFFFFF};
  constexpr uint32_t kVersion = any360::xdk::kXapiPrivilegeSystemVersion;
  const std::string_view name = kNatives[model.flag].name;
  for (uint32_t call = 0; call < 6000; ++call) {
    for (uint64_t& a : g_script.answers) {
      a = kStatuses[rng() % std::size(kStatuses)];
      if (rng() % 3 == 0) a |= rng() << 32;
    }
    g_script.version = rng() % 2 ? kVersion - 1 + uint32_t(rng() % 3) : uint32_t(rng());
    for (uint32_t& s : g_script.state) s = uint32_t(rng() % 3);
    g_script.dpc_from = rng() % 8 ? ~0u : uint32_t(rng() % 3);
    Ctx title;
    uint64_t kept = 0x1111000000000000ull;
    for (auto* r : {&title.r14, &title.r15, &title.r16, &title.r17, &title.r18, &title.r19, &title.r20, &title.r21,
                    &title.r22, &title.r23, &title.r24, &title.r25, &title.r26, &title.r27, &title.r28, &title.r29,
                    &title.r30, &title.r31})
      r->u64 = kept += 0x0001000100010001ull;
    title.r1.u64 = kTop, title.r13.u64 = kPcr, title.lr = 0x82001234;
    for (auto* r : {&title.r3, &title.r4, &title.r5, &title.r6})
      r->u64 = (kObjects + (rng() % 0x4000 & ~3u)) | (rng() % 4 == 0 ? rng() << 32 : 0);
    const uint32_t time = rng() % 3 ? kTimes[rng() % std::size(kTimes)] : uint32_t(rng());
    const uint32_t flag = kFlags[rng() % std::size(kFlags)];
    if (name.starts_with("Wait")) title.r4.u32 = time, title.r5.u32 = flag;
    if (name.starts_with("Sleep")) title.r3.u32 = time, title.r4.u32 = flag;
    if (name == "CreateEventA") {
      title.r4.u32 = flag, title.r5.u32 = kFlags[rng() % std::size(kFlags)];
      if (rng() % 2) title.r6.u32 = 0;
    }
    if (name == "XUserCheckPrivilege") title.r3.u32 = rng() % 2 ? 255 : uint32_t(rng() % 4);
    if (name == "SetLastNtError") title.r3.u64 = g_script.answers[7];
    if (name == "XGetOverlappedExtendedError" && rng() % 4 == 0) title.r3.u32 = 0;
    for (const Memory& m : {memory.a, memory.b}) {
      Put(m, kPcr + 256, kThread), Put(m, kPcr + 336, call % 5 == 0 ? 1 : 0);
      if (name == "XGetOverlappedExtendedError" && title.r3.u32 && call % 2) Put(m, title.r3.u32, 997);
    }
    Ctx mine = title;
    g_log.clear(), g_calls = 0;
    model.run(title, memory.b);
    std::vector<uint64_t> asked;
    asked.swap(g_log);
    out.waited_again += g_calls > 1 && asked[0] == uint64_t(Call::kNtWaitForSingleObjectEx) && asked[7] == asked[0];
    out.failures += std::find(asked.begin(), asked.end(), uint64_t(Call::kRtlNtStatusToDosError)) != asked.end();
    g_calls = 0;
    kNatives[native].run(mine, memory.a);
    const bool same = asked == g_log && title.r3.u64 == mine.r3.u64 && Kept(title) == Kept(mine) &&
                      std::memcmp(memory.a.Host(0), memory.b.Host(0), kUnder) == 0 &&
                      std::memcmp(memory.a.Host(kTop), memory.b.Host(kTop), kArena - kTop) == 0;
    ++out.calls;
    if (!same) {
      if (++out.different == 1 && native == model.flag)
        std::printf("  %s, call %u: r3 %016llx, native %016llx; %zu words asked, native %zu\n", kNatives[native].name, call,
                    (unsigned long long)title.r3.u64, (unsigned long long)mine.r3.u64, asked.size(), g_log.size());
      std::memcpy(memory.a.Host(0), memory.b.Host(0), kArena);
    }
  }
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  const char* const title = argc > 1 ? argv[1] : "";
  uint32_t found = 0;
  for (const TitleModel* m = kTitleModels; m->title; ++m) {
    if (*title && std::strcmp(title, m->title)) continue;
    ++found;
    const Sides ours = Compare(*m, m->flag, 11), other = Compare(*m, (m->flag + 1) % kFunctions, 11);
    std::printf("RESULT|%s|%08X|%s|%u|%u different|%u failed calls|control, %s: %u different\n", m->title, m->address,
                kNatives[m->flag].name, ours.calls, ours.different, ours.failures,
                kNatives[(m->flag + 1) % kFunctions].name, other.different);
    CHECK(ours.different == 0);
    CHECK(other.different > 500);
  }
  if (!found) {
    std::printf("xdk_xapi_kernel_tests: no function of %s here\n", title);
    return 77;
  }
  return Finish("xdk_xapi_kernel_tests");
}
