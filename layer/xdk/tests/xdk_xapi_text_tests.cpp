// MultiByteToWideChar (any360/xdk/xapi_text.h) against the title's own function and the UTF-8 converter it calls
// (tools/xdk_title_models.py, from its generated code), the kernel scripted the same on both sides. Compared: the calls,
// their arguments, r1 and the back chain at each, r3, r1, r13-r31, every byte of memory but the calls' stack. Inputs:
// both code page paths, UTF-8 whole, cut and broken, lengths given, counted and negative, rooms of 0, too small and
// large, the converter's data as the consortium's and at random, a DPC running. Control: the native given a table one
// byte off.
// Run: xdk_xapi_text_tests <title>   (77: the title has none here)
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "xdk_test.h"
#include "xdk_xapi_text_calls.h"

using namespace xdk_test;

namespace {

constexpr uint32_t kPcr = 0x1000, kThread = 0x2000, kString = 0x10000, kWide = 0x20000, kUnder = 0x30000,
                   kTop = 0x38000, kEnd = 0x40000;

uint64_t g_answer = 0;
std::vector<uint64_t> g_log;

}  // namespace

void Import(Ctx& ctx, const Memory& m, Call call) {
  CHECK(call != Call::kUnknown);
  g_log.insert(g_log.end(), {uint64_t(call), ctx.r3.u64, ctx.r1.u64, any360::xdk::detail::GuestWord(m, ctx.r1.u32)});
  if (call == Call::kRtlMultiByteToUnicodeN) {
    g_log.insert(g_log.end(), {ctx.r4.u64, ctx.r5.u64, ctx.r6.u64, ctx.r7.u64});
    for (uint32_t i = 0; i < ctx.r7.u32 && i < 64; ++i) *m.Host(ctx.r3.u32 + i) = uint8_t(*m.Host(ctx.r6.u32 + i) + 1);
    ctx.r3.u64 = g_answer % 3 ? 0 : 0xC0000005u;
  } else {
    ctx.r3.u64 = 998;
  }
  for (auto* r : {&ctx.r4, &ctx.r5, &ctx.r6, &ctx.r7, &ctx.r8, &ctx.r9, &ctx.r10, &ctx.r11, &ctx.r12}) r->u64 = g_answer;
}

namespace {

void AppendCode(std::vector<uint8_t>& out, uint32_t code) {
  if (code < 0x80) {
    out.push_back(uint8_t(code));
  } else if (code < 0x800) {
    out.insert(out.end(), {uint8_t(0xC0 | code >> 6), uint8_t(0x80 | (code & 63))});
  } else if (code < 0x10000) {
    out.insert(out.end(), {uint8_t(0xE0 | code >> 12), uint8_t(0x80 | (code >> 6 & 63)), uint8_t(0x80 | (code & 63))});
  } else {
    out.insert(out.end(), {uint8_t(0xF0 | code >> 18), uint8_t(0x80 | (code >> 12 & 63)),
                           uint8_t(0x80 | (code >> 6 & 63)), uint8_t(0x80 | (code & 63))});
  }
}

std::vector<uint8_t> Text(std::mt19937_64& rng) {
  std::vector<uint8_t> out;
  const uint32_t length = uint32_t(rng() % 40), kind = uint32_t(rng() % 4);
  static constexpr uint32_t kRanges[] = {0x80, 0x800, 0x10000, 0x110000, 0x200000};
  for (uint32_t i = 0; i < length; ++i) {
    if (kind == 0) out.push_back(uint8_t(1 + rng() % 255));
    else AppendCode(out, uint32_t(1 + rng() % (kRanges[rng() % (kind == 1 ? 1 : 5)] - 1)));
  }
  if (kind == 3 && !out.empty()) out[rng() % out.size()] = uint8_t(1 + rng() % 255);
  return out;
}

std::vector<uint64_t> Kept(const Ctx& c) {
  return {c.r1.u64,  c.r13.u64, c.r14.u64, c.r15.u64, c.r16.u64, c.r17.u64, c.r18.u64, c.r19.u64, c.r20.u64, c.r21.u64,
          c.r22.u64, c.r23.u64, c.r24.u64, c.r25.u64, c.r26.u64, c.r27.u64, c.r28.u64, c.r29.u64, c.r30.u64, c.r31.u64};
}

struct Sides {
  uint32_t calls = 0, different = 0, utf8 = 0, short_room = 0, kernel = 0;
};

Sides Compare(const TitleModel& model, const Memory& title_side, const Memory& native_side, uint32_t table_off) {
  const uint32_t table = uint32_t(model.flag);
  std::mt19937_64 rng(5);
  Sides out;
  for (uint32_t call = 0; call < 20000; ++call) {
    g_answer = rng();
    const std::vector<uint8_t> text = Text(rng);
    const uint32_t page = rng() % 4 == 0 ? uint32_t(rng() % 2 ? 0 : 1252) : any360::xdk::kCodePageUtf8;
    const uint32_t shape = uint32_t(rng() % 8);
    const uint64_t bytes = shape < 3   ? ~0ull
                           : shape == 3 ? uint64_t(0) - rng() % 3
                           : shape == 4 && !text.empty() ? rng() % text.size()
                                                        : text.size();
    const uint64_t room = rng() % 4 == 0 ? 0 : rng() % 5 == 0 ? uint64_t(0) - 1 : 1 + rng() % (rng() % 2 ? 8 : 200);
    const bool random_data = rng() % 8 == 0;
    uint8_t random_table[256];
    uint32_t random_words[14];
    for (uint8_t& b : random_table) b = uint8_t(rng() % 10 == 0 ? 0x80 | rng() % 128 : rng() % 6);
    for (uint32_t& w : random_words) w = uint32_t(rng() >> (rng() % 32));
    const uint64_t fill = rng();
    for (const Memory& m : {title_side, native_side}) {
      std::memset(m.Host(0), int(fill & 0xFF), kEnd);
      PutStandardTables(m, table);
      if (random_data) {
        std::memcpy(m.Host(table), random_table, sizeof(random_table));
        for (int i = 0; i < 14; ++i) any360::xdk::detail::StoreBig32(m, table - 56 + 4 * i, random_words[i]);
      }
      std::memset(m.Host(kString), 0, 512);
      std::memcpy(m.Host(kString), text.data(), text.size());
      any360::xdk::detail::StoreBig32(m, kPcr + 256, kThread);
      any360::xdk::detail::StoreBig32(m, kPcr + 336, call % 7 == 0);
    }
    Ctx title;
    uint64_t kept = 0x1111000000000000ull;
    for (auto* r : {&title.r14, &title.r15, &title.r16, &title.r17, &title.r18, &title.r19, &title.r20, &title.r21,
                    &title.r22, &title.r23, &title.r24, &title.r25, &title.r26, &title.r27, &title.r28, &title.r29,
                    &title.r30, &title.r31})
      r->u64 = kept += 0x0001000100010001ull;
    title.r1.u64 = kTop, title.r13.u64 = kPcr, title.lr = 0x82001234;
    title.r3.u64 = page, title.r4.u64 = rng(), title.r5.u64 = kString, title.r6.u64 = bytes, title.r7.u64 = kWide,
    title.r8.u64 = room;
    Ctx mine = title;
    g_log.clear();
    model.run(title, title_side);
    std::vector<uint64_t> asked;
    asked.swap(g_log);
    Native(mine, native_side, table + table_off);
    const bool same = asked == g_log && title.r3.u64 == mine.r3.u64 && Kept(title) == Kept(mine) &&
                      std::memcmp(title_side.Host(0), native_side.Host(0), kUnder) == 0 &&
                      std::memcmp(title_side.Host(kTop), native_side.Host(kTop), kEnd - kTop) == 0;
    ++out.calls;
    out.utf8 += page == any360::xdk::kCodePageUtf8;
    out.short_room += title.r3.u64 == 0 && any360::xdk::detail::GuestWord(title_side, kThread + 352) == 122;
    out.kernel += !asked.empty();
    if (!same && ++out.different == 1 && !table_off) {
      std::printf("  call %u: page %u, %zu bytes (r6 %llx), room %llx: r3 %016llx, native %016llx\n", call, page,
                  text.size(), (unsigned long long)bytes, (unsigned long long)room, (unsigned long long)title.r3.u64,
                  (unsigned long long)mine.r3.u64);
    }
  }
  return out;
}

}  // namespace

int main(int argc, char** argv) {
  const char* const title = argc > 1 ? argv[1] : "";
  Memory title_side, native_side;
  if (!leaf_space::Reserve(title_side) || !leaf_space::Reserve(native_side)) return 1;
  uint32_t found = 0;
  for (const TitleModel* m = kTitleModels; m->title; ++m) {
    if (*title && std::strcmp(title, m->title)) continue;
    ++found;
    const uint32_t table = uint32_t(m->flag);
    for (const Memory& side : {title_side, native_side}) {
      CHECK(leaf_space::Commit(side, 0, kEnd));
      CHECK(leaf_space::Commit(side, (table - 64) & ~0xFFFu, 0x2000));
    }
    const Sides ours = Compare(*m, title_side, native_side, 0), other = Compare(*m, title_side, native_side, 1);
    std::printf("RESULT|%s|%08X|MultiByteToWideChar|%u|%u different|%u UTF-8, %u short of room, %u to the kernel|control, "
                "the table a byte off: %u different\n",
                m->title, m->address, ours.calls, ours.different, ours.utf8, ours.short_room, ours.kernel,
                other.different);
    CHECK(ours.different == 0);
    CHECK(other.different > 500);
  }
  if (!found) {
    std::printf("xdk_xapi_text_tests: no function of %s here\n", title);
    return 77;
  }
  return Finish("xdk_xapi_text_tests");
}
