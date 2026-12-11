// The renderer maps' hash over a key's bytes (bytes_hash.h, docs/perf/gpu-functions.md row #11).
//
//   gfx_bytes_hash_tests           checks: equal keys hash equal, every bit of a key reaches the hash, realistic keys
//                                  spread over a map's buckets, a map of them finds each key and no other
//   gfx_bytes_hash_tests --bench   the pipeline lookup's parts, ns a lookup: the hash before (a 32-bit word chain) and
//                                  now, std::unordered_map's find with each, and the floor (the key compared with the
//                                  last one: what a lookup costs when it needs no map)
#include <algorithm>
#include <bit>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <random>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "any360/gfx/bytes_hash.h"

namespace {
using namespace any360::gfx;

int g_failures = 0;
#define CHECK(c)                                                         \
  do {                                                                   \
    if (!(c)) ++g_failures, std::printf("FAIL %s:%d %s\n", __FILE__, __LINE__, #c); \
  } while (0)

// The renderer's PipelineKey's layout (renderer.h): 120 bytes, no padding.
struct Key {
  uint64_t vs_module, ps_module, layout;
  uint32_t topology, cull_mode, front_face_clockwise, polygon_mode, depth_control, depth_format;
  uint32_t color_formats[4], blend_controls[4];
  uint32_t color_masks, primitive_restart, samples, view_mask, patch_control_points, padding_tess;
  uint64_t tess_vertex_module, tess_control_module;
  bool operator==(const Key& o) const { return std::memcmp(this, &o, sizeof(*this)) == 0; }
};
static_assert(sizeof(Key) == 120);

// The hash the renderer used before: FNV-1a over the key's 32-bit words, one multiply waiting on the last.
struct WordChainHash {
  template <typename T>
  size_t operator()(const T& key) const {
    uint32_t words[sizeof(T) / 4];
    std::memcpy(words, &key, sizeof(T));
    uint64_t h = 0xCBF29CE484222325ull;
    for (uint32_t w : words) h = (h ^ w) * 0x100000001B3ull;
    return size_t(h ^ (h >> 29));
  }
};

// Keys as a title makes them: shader modules and layouts are handles (heap addresses), the rest a few formats,
// blend modes and render states.
std::vector<Key> RealisticKeys(uint32_t count, uint32_t seed) {
  std::mt19937_64 rng(seed);
  std::vector<uint64_t> modules, layouts;
  for (uint32_t i = 0; i < 400; ++i) modules.push_back(0x000001F3A0000000ull + 0x1C0ull * (rng() % 50000));
  for (uint32_t i = 0; i < 12; ++i) layouts.push_back(0x000001F3B0000000ull + 0x40ull * i);
  const uint32_t formats[] = {0, 37, 44, 64, 97, 122};
  const uint32_t blends[] = {0x00010001, 0x00010001, 0x07040704, 0x00050004, 0x01010101};
  std::unordered_set<Key, WordChainHash> seen;
  std::vector<Key> keys;
  while (keys.size() < count) {
    Key k{};
    k.vs_module = modules[rng() % modules.size()];
    k.ps_module = modules[rng() % modules.size()];
    k.layout = layouts[rng() % layouts.size()];
    k.topology = uint32_t(rng() % 4), k.cull_mode = uint32_t(rng() % 3), k.front_face_clockwise = uint32_t(rng() & 1);
    k.depth_control = uint32_t(rng() % 3) * 0x00700070u;
    k.depth_format = rng() & 1 ? 130 : 0;
    const uint32_t targets = 1 + uint32_t(rng() % 2);
    for (uint32_t t = 0; t < targets; ++t) k.color_formats[t] = formats[1 + rng() % 5], k.blend_controls[t] = blends[rng() % 5];
    k.color_masks = targets == 1 ? 0xF : 0xFF;
    k.samples = rng() % 4 ? 1 : 4;
    if (seen.insert(k).second) keys.push_back(k);
  }
  return keys;
}

void Checks() {
  // Equal bytes, equal hash; the hash does not change from a call to the next.
  const std::vector<Key> keys = RealisticKeys(4096, 1);
  Key copy = keys[7];
  CHECK(BytesHash{}(copy) == BytesHash{}(keys[7]));
  CHECK(HashBytes(&copy, sizeof(copy)) == HashBytes(&keys[7], sizeof(keys[7])));

  // Every bit of the key reaches the hash, and each flips about half of it.
  uint32_t unchanged = 0;
  double flipped = 0;
  for (const Key& base : {keys[0], keys[1], Key{}}) {
    const uint64_t h = HashBytes(&base, sizeof(base));
    for (uint32_t bit = 0; bit < 8 * sizeof(Key); ++bit) {
      Key k = base;
      reinterpret_cast<unsigned char*>(&k)[bit / 8] ^= uint8_t(1u << (bit % 8));
      const uint64_t g = HashBytes(&k, sizeof(k));
      unchanged += g == h;
      flipped += std::popcount(g ^ h);
    }
  }
  const double mean = flipped / (3.0 * 8 * sizeof(Key));
  std::printf("bit flips: %u left the hash as it was, %.1f of 64 bits change on average\n", unchanged, mean);
  CHECK(unchanged == 0);
  CHECK(mean > 24 && mean < 40);

  // Swapped 16-byte pairs hash apart (each pair is mixed with its position).
  Key swapped = keys[3];
  std::swap_ranges(reinterpret_cast<unsigned char*>(&swapped), reinterpret_cast<unsigned char*>(&swapped) + 16,
                   reinterpret_cast<unsigned char*>(&swapped) + 16);
  CHECK(!(swapped == keys[3]) && HashBytes(&swapped, 120) != HashBytes(&keys[3], 120));

  // Realistic keys spread over a power-of-two table's buckets (the low bits) and a prime-sized one's.
  for (uint32_t buckets : {1024u, 1031u}) {
    std::vector<uint32_t> load(buckets);
    for (const Key& k : keys) ++load[BytesHash{}(k) % buckets];
    const uint32_t most = *std::max_element(load.begin(), load.end());
    std::printf("4096 keys in %u buckets: at most %u in one (4 on average)\n", buckets, most);
    CHECK(most <= 16);
  }

  // Short keys (a surface's 16 bytes, 4, 12, 20): distinct keys, distinct hashes over a sample.
  for (size_t bytes : {size_t(4), size_t(12), size_t(16), size_t(20)}) {
    std::unordered_set<uint64_t> hashes;
    uint32_t words[5] = {};
    for (uint32_t i = 0; i < 20000; ++i) {
      words[0] = i * 0x1000u, words[bytes / 4 - 1] ^= i & 7, words[1 % (bytes / 4)] += 0x80;
      hashes.insert(HashBytes(words, bytes));
    }
    CHECK(hashes.size() >= 19990);
  }

  // A map of 4096 keys finds each one's value and none of 4096 others.
  std::unordered_map<Key, uint32_t, BytesHash> map;
  for (uint32_t i = 0; i < keys.size(); ++i) map.emplace(keys[i], i);
  uint32_t found = 0, absent = 0;
  for (uint32_t i = 0; i < keys.size(); ++i) {
    const auto it = map.find(keys[i]);
    found += it != map.end() && it->second == i;
  }
  for (const Key& k : RealisticKeys(8192, 2)) absent += !map.count(k) || std::find(keys.begin(), keys.end(), k) != keys.end();
  CHECK(found == keys.size());
  CHECK(absent == 8192);
}

double Median(std::vector<double> v) {
  std::sort(v.begin(), v.end());
  return v[v.size() / 2];
}

template <typename F>
double NsEach(uint32_t calls, F&& f) {
  std::vector<double> passes;
  for (int pass = 0; pass < 7; ++pass) {
    const auto start = std::chrono::steady_clock::now();
    for (uint32_t i = 0; i < calls; ++i) f(i);
    passes.push_back(std::chrono::duration<double, std::nano>(std::chrono::steady_clock::now() - start).count() / calls);
  }
  return Median(passes);
}

template <typename H>
double FindNs(const std::vector<Key>& keys, const std::vector<uint32_t>& order, uint64_t& sink) {
  std::unordered_map<Key, uint64_t, H> map;
  for (uint32_t i = 0; i < keys.size(); ++i) map.emplace(keys[i], i);
  return NsEach(uint32_t(order.size()), [&](uint32_t i) { sink += map.find(keys[order[i]])->second; });
}

void Bench() {
  uint64_t sink = 0;
  std::printf("row #11 pipeline lookup (median of 7 passes, ns a lookup; a 120-byte key):\n");
  std::printf("  keys  hash before  hash now  find before  find now  floor (key == last)\n");
  for (uint32_t count : {64u, 512u, 4096u}) {
    const std::vector<Key> keys = RealisticKeys(count, 3);
    std::mt19937 rng(4);
    std::vector<uint32_t> order(1 << 20);
    for (uint32_t& o : order) o = rng() % count;  // a draw's key: any of the frame's pipelines
    const uint32_t n = uint32_t(order.size());
    const double before = NsEach(n, [&](uint32_t i) { sink += WordChainHash{}(keys[order[i]]); });
    const double now = NsEach(n, [&](uint32_t i) { sink += BytesHash{}(keys[order[i]]); });
    const double find_before = FindNs<WordChainHash>(keys, order, sink), find_now = FindNs<BytesHash>(keys, order, sink);
    Key last = keys[0];
    const double floor = NsEach(n, [&](uint32_t i) {
      const Key& k = keys[order[i] & 1];
      if (std::memcmp(&k, &last, sizeof(Key)) == 0) ++sink;
      else last = k;
    });
    std::printf("  %4u  %11.2f  %8.2f  %11.2f  %8.2f  %19.2f\n", count, before, now, find_before, find_now, floor);
  }
  // Row #12's map (surfaces_): a 16-byte key, an EDRAM base, pitch, format and sample count.
  struct Surface {
    uint32_t base, pitch, format, samples;
    bool operator==(const Surface& o) const { return std::memcmp(this, &o, sizeof(*this)) == 0; }
  };
  std::printf("row #12 surface lookup (a 16-byte key):\n  keys  hash before  hash now  find before  find now\n");
  for (uint32_t count : {16u, 256u}) {
    std::mt19937 rng(5);
    std::vector<Surface> keys(count);
    for (Surface& k : keys) k = {(rng() % 2048) * 80, 1280u + 64 * (rng() % 4), 6u + rng() % 4, 1u << (rng() % 3)};
    std::vector<uint32_t> order(1 << 20);
    for (uint32_t& o : order) o = rng() % count;
    const uint32_t n = uint32_t(order.size());
    const double before = NsEach(n, [&](uint32_t i) { sink += WordChainHash{}(keys[order[i]]); });
    const double now = NsEach(n, [&](uint32_t i) { sink += BytesHash{}(keys[order[i]]); });
    auto find = [&](auto hash) {
      std::unordered_map<Surface, uint64_t, decltype(hash)> map;
      for (uint32_t i = 0; i < count; ++i) map.emplace(keys[i], i);
      return NsEach(n, [&](uint32_t i) {
        auto it = map.find(keys[order[i]]);
        sink += it == map.end() ? 0 : it->second;
      });
    };
    std::printf("  %4u  %11.2f  %8.2f  %11.2f  %8.2f\n", count, before, now, find(WordChainHash{}), find(BytesHash{}));
  }
  std::printf("[%llu]\n", (unsigned long long)sink);
}

}  // namespace

int main(int argc, char** argv) {
  if (argc > 1 && std::strcmp(argv[1], "--bench") == 0) {
    Bench();
    return 0;
  }
  Checks();
  std::printf(g_failures ? "gfx_bytes_hash_tests: %d failed\n" : "gfx_bytes_hash_tests: all passed\n", g_failures);
  return g_failures ? 1 : 0;
}
