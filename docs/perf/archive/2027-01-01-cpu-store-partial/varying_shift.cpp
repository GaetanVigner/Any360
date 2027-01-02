#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>

union Vec {
  uint8_t u8[16];
  uint16_t u16[8];
  uint32_t u32[4];
  uint64_t u64[2];
};

inline void Store8(uint8_t* b, uint32_t a, uint8_t v) { *reinterpret_cast<volatile uint8_t*>(b + a) = v; }
inline void Store16(uint8_t* b, uint32_t a, uint16_t v) { *reinterpret_cast<volatile uint16_t*>(b + a) = __builtin_bswap16(v); }
inline void Store32(uint8_t* b, uint32_t a, uint32_t v) { *reinterpret_cast<volatile uint32_t*>(b + a) = __builtin_bswap32(v); }
inline void Store64(uint8_t* b, uint32_t a, uint64_t v) { *reinterpret_cast<volatile uint64_t*>(b + a) = __builtin_bswap64(v); }

__attribute__((noinline)) void LoopRight(uint8_t* base, uint32_t ea, const Vec& v) {
  const Vec lanes = v;
  for (size_t i = 0; i < (ea & 0xF); i++) Store8(base, ea - i - 1, lanes.u8[i]);
}

__attribute__((noinline)) void SizedRight(uint8_t* base, uint32_t ea, const Vec& v) {
  const Vec lanes = v;
  const uint32_t n = ea & 0xF;
  if (n >= 8) { uint64_t part; __builtin_memcpy(&part, lanes.u8 + n - 8, 8); Store64(base, ea - n, part); Store64(base, ea - 8, lanes.u64[0]); }
  else if (n >= 4) { uint32_t part; __builtin_memcpy(&part, lanes.u8 + n - 4, 4); Store32(base, ea - n, part); Store32(base, ea - 4, lanes.u32[0]); }
  else if (n >= 2) { uint16_t part; __builtin_memcpy(&part, lanes.u8 + n - 2, 2); Store16(base, ea - n, part); Store16(base, ea - 2, lanes.u16[0]); }
  else if (n) Store8(base, ea - n, lanes.u8[0]);
}

int main() {
  static uint8_t memory[1 << 16];
  static uint32_t addresses[4096];
  Vec v;
  for (int i = 0; i < 16; ++i) v.u8[i] = uint8_t(i + 1);
  for (const bool vary : {false, true}) {
    std::srand(1);
    for (auto& a : addresses) a = 32 + 16 * (std::rand() % 4000) + (vary ? std::rand() % 16 : 8);
    for (const auto [name, f] : {std::pair{"loop", &LoopRight}, std::pair{"sized", &SizedRight}}) {
      double best = 1e9;
      for (int run = 0; run < 15; ++run) {
        const auto start = std::chrono::steady_clock::now();
        for (int round = 0; round < 500; ++round)
          for (const uint32_t a : addresses) f(memory, a, v);
        const double ns = std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count();
        if (ns / (500 * 4096) < best) best = ns / (500 * 4096);
      }
      std::printf("%s shift, %s: %.3f ns a call (lowest of 15)\n", vary ? "random" : "fixed 8", name, best);
    }
  }
  return memory[40] == 0xFF;
}
