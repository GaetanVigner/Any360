// The session search messages (online_search.h): XSessionSearch (0xB0016), XSessionSearchByID (0xB001B) and
// XSessionSearchEx (0xB001C), each buffer as the XDK wrapper builds it, every byte written checked against the model.
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include "any360/sys/online_search.h"
#include "any360/sys/xam_messages.h"

// The empty answers go through the XGI table, so a row routed back to Accept fails their tests; the directory's answers
// are called directly.

namespace {

using namespace any360::sys;

int g_failures = 0;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

constexpr uint8_t kGarbage = 0xCD;
constexpr uint32_t kBuffer = 0x100, kProperties = 0x200, kContexts = 0x300, kResults = 0x1000, kMemory = 0x8000;
constexpr uint32_t kTitle = 0x4D5307DC, kOtherTitle = 0x545407F2;

uint32_t ById(Guest g, uint32_t buffer, uint32_t length) { return xmsg::Dispatch(g, xmsg::kAppXgi, 0xB001B, buffer, length); }
uint32_t Ex(Guest g, uint32_t buffer, uint32_t length) { return xmsg::Dispatch(g, xmsg::kAppXgi, 0xB001C, buffer, length); }

struct Memory {
  std::vector<uint8_t> bytes = std::vector<uint8_t>(kMemory, kGarbage);
  Guest g{bytes.data()};
};

// XSessionSearchByID's buffer: user, XNKID, results' size, results' address.
void BuildById(Guest g, uint32_t size, uint32_t results) {
  g.Store32(kBuffer, 0);
  g.Store64(kBuffer + 4, 0x0102030405060708ull);
  g.Store32(kBuffer + 12, size);
  g.Store32(kBuffer + 16, results);
}

// XSessionSearchEx's buffer: procedure, user, result count, properties and contexts counts, their addresses, results'
// size and address, users.
void BuildEx(Guest g, uint32_t count, uint32_t size, uint32_t results) {
  const uint32_t words[] = {1, 0, count};
  for (uint32_t i = 0; i < 3; ++i) g.Store32(kBuffer + 4 * i, words[i]);
  g.Store16(kBuffer + 12, 0);
  g.Store16(kBuffer + 14, 0);
  g.Store32(kBuffer + 16, 0);
  g.Store32(kBuffer + 20, 0);
  g.Store32(kBuffer + 24, size);
  g.Store32(kBuffer + 28, results);
  g.Store32(kBuffer + 32, 1);
}

// `m` differs from `before` only in the 8 zero bytes of the header.
bool OnlyHeader(const Memory& m, std::vector<uint8_t> before) {
  std::memset(before.data() + kResults, 0, 8);
  return before == m.bytes;
}

void EmptyById() {
  for (const uint32_t size : {8u, 1334u}) {
    Memory m;
    BuildById(m.g, size, kResults);
    const auto before = m.bytes;
    CHECK(ById(m.g, kBuffer, 20) == xmsg::kHrSuccess);
    CHECK(OnlyHeader(m, before));
  }
}

void EmptyEx() {
  Memory m;
  BuildEx(m.g, 2, 2 * 1326 + 8, kResults);
  const auto before = m.bytes;
  CHECK(Ex(m.g, kBuffer, 36) == xmsg::kHrSuccess);
  CHECK(OnlyHeader(m, before));
}

void Refused() {
  Memory m;
  const auto unchanged = [&](auto call, uint32_t buffer, uint32_t length) {
    const auto before = m.bytes;
    CHECK(call(m.g, buffer, length) == xmsg::kHrSuccess);
    CHECK(before == m.bytes);
  };
  BuildById(m.g, 1334, kResults);
  unchanged(ById, 0, 20);
  unchanged(ById, kBuffer, 36);
  BuildById(m.g, 7, kResults);
  unchanged(ById, kBuffer, 20);
  BuildById(m.g, 1334, 0);
  unchanged(ById, kBuffer, 20);
  BuildEx(m.g, 1, 1334, kResults);
  unchanged(Ex, 0, 36);
  unchanged(Ex, kBuffer, 20);
  BuildEx(m.g, 1, 7, kResults);
  unchanged(Ex, kBuffer, 36);
  BuildEx(m.g, 1, 1334, 0);
  unchanged(Ex, kBuffer, 36);
}

// A header the title did not zero is written: no count or pointer left as it was.
void HeaderNotLeftAsItWas() {
  Memory a, b;
  BuildById(a.g, 1334, kResults);
  BuildEx(b.g, 1, 1334, kResults);
  ById(a.g, kBuffer, 20);
  Ex(b.g, kBuffer, 36);
  CHECK(a.g.Load32(kResults) == 0 && a.g.Load32(kResults + 4) == 0);
  CHECK(b.g.Load32(kResults) == 0 && b.g.Load32(kResults + 4) == 0);
}

using online::Advert;
using online::MemoryDirectory;
using online::Property;

Property Number(uint32_t id, uint64_t value) { return {id, {uint8_t(id >> 28), value, {}}}; }

// A UTF-16BE string of `text`, its NUL included.
Property Text(uint32_t id, const std::string& text) {
  Property p{id, {online::kUserDataUnicode, 0, {}}};
  for (const char c : text) p.data.blob.insert(p.data.blob.end(), {0, uint8_t(c)});
  p.data.blob.insert(p.data.blob.end(), {0, 0});
  return p;
}

Property Binary(uint32_t id, size_t size) {
  Property p{id, {online::kUserDataBinary, 0, {}}};
  for (size_t i = 0; i < size; ++i) p.data.blob.push_back(uint8_t(i + 1));
  return p;
}

// An advert with the XNKID `key`, no address, and abOnline filled.
Advert Session(uint16_t key, uint32_t title = kTitle) {
  Advert a;
  a.title_id = title;
  a.info[0] = uint8_t(key >> 8), a.info[1] = uint8_t(key);
  for (size_t i = 24; i < a.info.size(); ++i) a.info[i] = uint8_t(key + i);
  a.open_public = 3, a.open_private = 2, a.filled_public = 5, a.filled_private = 1;
  return a;
}

// XSessionSearch's buffer (32 bytes), or XSessionSearchEx's with `users` (36).
void BuildSearch(Guest g, uint32_t asked, uint32_t size, uint32_t results, uint32_t users = 1) {
  BuildEx(g, asked, size, results);
  g.Store32(kBuffer + 32, users);
}

// Where `a`'s data ends when it starts at `at`.
uint64_t DataEnd(const Advert& a, uint64_t at) {
  if (!a.properties.empty()) at = (at + 7) / 8 * 8 + 24 * a.properties.size();
  if (!a.contexts.empty()) at = (at + 3) / 4 * 4 + 8 * a.contexts.size();
  for (const Property& p : a.properties) {
    if (p.data.type == online::kUserDataUnicode) at = (at + 1) / 2 * 2 + p.data.blob.size() + 2;
    if (p.data.type == online::kUserDataBinary) at = (at + 1) / 2 * 2 + p.data.blob.size();
  }
  return at;
}

// Reads the results back through their pointers: each value is the advert's, each result that fits is whole and each
// other one a bare record, and every byte of memory no structure holds is as it was (`before`), the ones past `size`
// among them. `found`: the sessions the search has, newest first.
void Verify(const Memory& m, const std::vector<uint8_t>& before, uint32_t size, uint32_t asked,
            const std::vector<Advert>& found) {
  if (size < 8) {
    CHECK(before == m.bytes);
    return;
  }
  const Guest g = m.g;
  const uint64_t end = uint64_t(kResults) + size;
  std::vector<bool> written(kMemory, false);
  const auto claim = [&](uint64_t at, uint64_t bytes) {
    const bool inside = at >= kResults && at + bytes <= end && end <= kMemory;
    CHECK(inside);
    if (!inside) return false;
    for (uint64_t i = at; i < at + bytes; ++i) {
      CHECK(!written[i]);
      written[i] = true;
    }
    return true;
  };
  const uint32_t count = uint32_t(std::min<size_t>({asked, found.size(), (size - 8) / 92}));
  claim(kResults, 8);
  CHECK(g.Load32(kResults) == count);
  CHECK(g.Load32(kResults + 4) == (count ? kResults + 8 : 0));
  uint64_t cursor = kResults + 8 + 92ull * count;
  for (uint32_t i = 0; i < count; ++i) {
    const Advert& a = found[i];
    const uint32_t record = kResults + 8 + 92 * i;
    if (!claim(record, 92)) return;
    CHECK(std::memcmp(g.host(record), a.info.data(), 60) == 0);
    CHECK(g.Load32(record + 60) == a.open_public && g.Load32(record + 64) == a.open_private);
    CHECK(g.Load32(record + 68) == a.filled_public && g.Load32(record + 72) == a.filled_private);
    if (DataEnd(a, cursor) > end) {
      for (uint32_t at = 76; at < 92; at += 4) CHECK(g.Load32(record + at) == 0);
      continue;
    }
    const uint32_t properties = g.Load32(record + 84), contexts = g.Load32(record + 88);
    CHECK(g.Load32(record + 76) == a.properties.size() && g.Load32(record + 80) == a.contexts.size());
    CHECK(a.properties.empty() ? properties == 0 : properties >= cursor && properties % 8 == 0);
    CHECK(a.contexts.empty() ? contexts == 0 : contexts >= cursor && contexts % 4 == 0);
    for (size_t p = 0; p < a.properties.size(); ++p) {
      const Property& want = a.properties[p];
      const uint32_t at = properties + uint32_t(24 * p);
      if (!claim(at, 24)) return;
      CHECK(g.Load32(at) == want.id && g.Load32(at + 4) == 0);
      CHECK(g.Load64(at + 8) == uint64_t(want.data.type) << 56);
      const bool text = want.data.type == online::kUserDataUnicode;
      if (!text && want.data.type != online::kUserDataBinary) {
        CHECK(g.Load64(at + 16) == want.data.value);
        continue;
      }
      const uint32_t bytes = g.Load32(at + 20);
      CHECK(g.Load32(at + 16) == want.data.blob.size());
      CHECK(bytes != 0 && bytes >= cursor && bytes % 2 == 0);
      if (!claim(bytes, want.data.blob.size() + (text ? 2 : 0))) return;
      CHECK(std::equal(want.data.blob.begin(), want.data.blob.end(), g.host(bytes)));
      if (text) CHECK(g.Load16(bytes + uint32_t(want.data.blob.size())) == 0);
    }
    for (size_t c = 0; c < a.contexts.size(); ++c) {
      const uint32_t at = contexts + uint32_t(8 * c);
      if (!claim(at, 8)) return;
      CHECK(g.Load32(at) == a.contexts[c].id && g.Load32(at + 4) == a.contexts[c].value);
    }
    cursor = DataEnd(a, cursor);
  }
  bool untouched = true;
  for (uint32_t i = 0; i < kMemory; ++i) untouched &= written[i] || m.bytes[i] == before[i];
  CHECK(untouched);
}

// One session with an INT32, a string of cbData 6 and a context: the record ends at 100, the properties take 104..152,
// the context 152..160, the string and its NUL 160..168.
void ExactLayout() {
  MemoryDirectory directory;
  Advert a = Session(1);
  a.properties = {Number(0x1000000E, 0x0000002A00000000ull), Text(0x40008109, "ab")};
  a.contexts = {{0x0000800B, 7}};
  directory.Publish(a);
  for (const uint32_t size : {99u, 100u, 167u, 168u, 1334u}) {
    Memory m;
    BuildSearch(m.g, 1, size, kResults);
    const auto before = m.bytes;
    CHECK(online::Search(m.g, kBuffer, 32, directory, kTitle) == xmsg::kHrSuccess);
    Verify(m, before, size, 1, {a});
    CHECK(m.g.Load32(kResults) == (size >= 100 ? 1u : 0u));
    if (size < 100) continue;
    CHECK(m.g.Load32(kResults + 8 + 76) == (size >= 168 ? 2u : 0u));
    if (size < 168) continue;
    CHECK(m.g.Load32(kResults + 8 + 84) == kResults + 104);
    CHECK(m.g.Load32(kResults + 8 + 88) == kResults + 152);
    CHECK(m.g.Load32(kResults + 104 + 24 + 20) == kResults + 160);
  }
}

void Selection() {
  MemoryDirectory directory;
  Advert full = Session(1), open = Session(2), other = Session(3, kOtherTitle), huge = Session(4), over = Session(5);
  full.open_public = full.open_private = 0;
  huge.open_public = 255, huge.open_private = 1;
  over.open_public = 256;
  for (const Advert& a : {full, open, other, huge, over}) directory.Publish(a);
  CHECK(!directory.Find(over.id()));
  for (uint32_t Advert::*slots : {&Advert::open_public, &Advert::open_private, &Advert::filled_public,
                                        &Advert::filled_private}) {
    Advert a = Session(6);
    a.*slots = 256;
    CHECK(!online::ValidAdvert(a, nullptr));
    a.*slots = 255;
    CHECK(online::ValidAdvert(a, nullptr));
  }
  const auto search = [&](uint32_t asked, const std::vector<Advert>& want) {
    Memory m;
    BuildSearch(m.g, asked, 1334, kResults);
    const auto before = m.bytes;
    CHECK(online::Search(m.g, kBuffer, 32, directory, kTitle) == xmsg::kHrSuccess);
    Verify(m, before, 1334, asked, want);
  };
  search(50, {huge, open, full});
  search(2, {huge, open});
  search(0, {huge, open, full});
  const auto ex = [&](uint32_t users, const std::vector<Advert>& want) {
    Memory m;
    BuildSearch(m.g, 50, 1334, kResults, users);
    const auto before = m.bytes;
    CHECK(online::SearchEx(m.g, kBuffer, 36, directory, kTitle) == xmsg::kHrSuccess);
    Verify(m, before, 1334, 50, want);
  };
  ex(0, {huge, open, full});
  ex(1, {huge, open});
  ex(5, {huge, open});
  ex(6, {huge});
  const auto by_id = [&](const Advert& a, const std::vector<Advert>& want) {
    Memory m;
    BuildById(m.g, 1334, kResults);
    std::copy_n(a.info.begin(), 8, m.g.host(kBuffer + 4));
    const auto before = m.bytes;
    CHECK(online::SearchById(m.g, kBuffer, 20, directory, kTitle) == xmsg::kHrSuccess);
    Verify(m, before, 1334, 1, want);
  };
  by_id(open, {open});
  by_id(full, {full});
  by_id(other, {});
  by_id(Session(9), {});
}

void DirectoryRefused() {
  MemoryDirectory directory;
  directory.Publish(Session(1));
  const auto unchanged = [&](auto call, uint32_t buffer, uint32_t length) {
    Memory m;
    BuildById(m.g, 1334, kResults);
    if (length != 20) BuildSearch(m.g, 1, 1334, kResults);
    const auto before = m.bytes;
    CHECK(call(m.g, buffer, length, directory, kTitle) == xmsg::kHrSuccess);
    CHECK(before == m.bytes);
  };
  unchanged(online::SearchById, 0, 20);
  unchanged(online::SearchById, kBuffer, 32);
  unchanged(online::Search, 0, 32);
  unchanged(online::Search, kBuffer, 36);
  unchanged(online::SearchEx, 0, 36);
  unchanged(online::SearchEx, kBuffer, 32);
  for (const auto& [size, results] : {std::pair{7u, kResults}, std::pair{1334u, 0u}}) {
    Memory m;
    BuildSearch(m.g, 1, size, results);
    auto before = m.bytes;
    CHECK(online::Search(m.g, kBuffer, 32, directory, kTitle) == xmsg::kHrSuccess);
    CHECK(online::SearchEx(m.g, kBuffer, 36, directory, kTitle) == xmsg::kHrSuccess);
    CHECK(before == m.bytes);
    BuildById(m.g, size, results);
    before = m.bytes;
    CHECK(online::SearchById(m.g, kBuffer, 20, directory, kTitle) == xmsg::kHrSuccess);
    CHECK(before == m.bytes);
  }
}

// Every size from the header alone to three results at the wrapper's budget, the middle one too large for most.
void EverySize() {
  MemoryDirectory directory;
  Advert small = Session(1), large = Session(2), text = Session(3);
  small.properties = {Number(0x1000000E, 1ull << 32), Text(0x40008109, "")};
  large.properties = {Binary(0x60000001, 1023), Number(0x20008107, 0x0102030405060708ull)};
  large.contexts = {{0x0000800A, 1}, {0x0000800B, 2}, {0x00000001, 3}};
  text.properties = {Text(0x40008109, "fifteen letters"), Binary(0x60000002, 0)};
  text.contexts = {{0x0000800B, 4}};
  for (const Advert& a : {small, large, text}) directory.Publish(a);
  const std::vector<Advert> found = {text, large, small};
  for (uint32_t size = 8; size <= 8 + 3 * 1326; ++size) {
    Memory m;
    BuildSearch(m.g, 3, size, kResults);
    const auto before = m.bytes;
    CHECK(online::SearchEx(m.g, kBuffer, 36, directory, kTitle) == xmsg::kHrSuccess);
    Verify(m, before, size, 3, found);
  }
}

void RandomAdverts() {
  std::mt19937 random(20270101);
  const auto up_to = [&](uint32_t most) { return uint32_t(random() % (most + 1)); };
  for (uint32_t round = 0; round < 500; ++round) {
    MemoryDirectory directory;
    std::vector<Advert> found;
    const uint32_t sessions = up_to(8);
    for (uint32_t s = 0; s < sessions; ++s) {
      Advert a = Session(uint16_t(s + 1));
      a.open_public = up_to(8) + 1;
      for (uint32_t p = up_to(6); p > 0; --p) {
        switch (up_to(2)) {
          case 0: a.properties.push_back(Number(0x20000000 + p, uint64_t(random()) << 32 | random())); break;
          case 1: a.properties.push_back(Text(0x40000000 + p, std::string(up_to(15), 'x'))); break;
          default: a.properties.push_back(Binary(0x60000000 + p, up_to(300))); break;
        }
      }
      for (uint32_t c = up_to(4); c > 0; --c) a.contexts.push_back({c, uint32_t(random())});
      directory.Publish(a);
      found.insert(found.begin(), a);
    }
    CHECK(directory.Search(kTitle, UINT32_MAX).size() == found.size());
    const uint32_t size = 8 + up_to(6000), asked = up_to(10);
    Memory m;
    BuildSearch(m.g, asked, size, kResults);
    const auto before = m.bytes;
    CHECK(online::Search(m.g, kBuffer, 32, directory, kTitle) == xmsg::kHrSuccess);
    Verify(m, before, size, asked, found);
  }
}

void Validation() {
  const auto valid = [](const Advert& a) {
    std::string why;
    const bool ok = online::ValidAdvert(a, &why);
    CHECK(ok == why.empty());
    CHECK(online::ValidAdvert(a, nullptr) == ok);
    return ok;
  };
  CHECK(valid(Session(1)));  // abOnline alone
  {
    Advert a = Session(1);
    const uint8_t ina[] = {192, 168, 1, 5};
    std::copy_n(ina, 4, a.info.begin() + 8);
    CHECK(!valid(a));
  }
  {
    Advert a = Session(1);
    const uint8_t enet[] = {0x02, 0x00, 0xC0, 0xA8, 0x01, 0x05};
    std::copy_n(enet, 6, a.info.begin() + 18);
    CHECK(!valid(a));
  }
  for (size_t at = 8; at < 24; ++at) {
    Advert a = Session(1);
    a.info[at] = 1;
    CHECK(!valid(a));
  }
  const auto with = [&](const Property& p) {
    Advert a = Session(1);
    a.properties = {p};
    return valid(a);
  };
  CHECK(with(Text(0x40008109, "fifteen letters")));
  CHECK(!with(Text(0x40008109, "sixteen letters!")));
  Property unterminated = Text(0x40008109, "fifteen letters");
  unterminated.data.blob.resize(30);
  CHECK(with(unterminated));
  unterminated.data.blob.insert(unterminated.data.blob.end(), {0, '!'});
  CHECK(!with(unterminated));
  Property odd = Text(0x40008109, "a");
  odd.data.blob.pop_back();
  CHECK(!with(odd));
  Property long_tail = Text(0x40008109, "a");
  long_tail.data.blob.resize(34);
  CHECK(!with(long_tail));
  CHECK(with(Binary(0x60000001, online::kMaxBinaryBytes)));
  CHECK(!with(Binary(0x60000001, online::kMaxBinaryBytes + 1)));
  CHECK(!with(Property{0x40008109, {online::kUserDataInt32, 0, {}}}));
  CHECK(!with(Property{0x00008001, {0, 0, {}}}));
  CHECK(!with(Property{0x80000001, {8, 0, {}}}));
  CHECK(!with(Property{0x10000001, {0xFF, 0, {}}}));
  CHECK(!with(Property{0x10000001, {online::kUserDataInt32, 0, {1, 2}}}));
  Advert many = Session(1);
  many.properties.assign(online::kMaxProperties, Number(0x10000001, 0));
  many.contexts.assign(online::kMaxContexts, {1, 1});
  CHECK(valid(many));
  many.properties.push_back(Number(0x10000001, 0));
  CHECK(!valid(many));
  many.properties.pop_back();
  many.contexts.push_back({1, 1});
  CHECK(!valid(many));
}

void PublishRefusedAndCapped() {
  std::vector<std::string> lines;
  xmsg::SetLog([&](const std::string& line) { lines.push_back(line); });
  MemoryDirectory directory;
  Advert kept = Session(1);
  directory.Publish(kept);
  Advert bad = kept;
  bad.info[8] = 192;
  bad.open_public = 99;
  directory.Publish(bad);
  directory.Publish(bad);
  CHECK(lines.size() == 1);
  CHECK(directory.Search(kTitle, UINT32_MAX).size() == 1);
  CHECK(directory.Find(kept.id()) && directory.Find(kept.id())->open_public == kept.open_public);
  for (uint32_t key = 2; key <= online::kMaxAdverts; ++key) directory.Publish(Session(uint16_t(key)));
  directory.Publish(Session(2));
  CHECK(directory.Search(kTitle, UINT32_MAX).size() == online::kMaxAdverts && directory.Find(kept.id()));
  directory.Publish(Session(uint16_t(online::kMaxAdverts + 1)));
  CHECK(directory.Search(kTitle, UINT32_MAX).size() == online::kMaxAdverts && !directory.Find(kept.id()));
  xmsg::SetLog({});
}

void QueryLogged() {
  std::vector<std::string> lines;
  xmsg::SetLog([&](const std::string& line) { lines.push_back(line); });
  const MemoryDirectory directory;
  Memory m;
  BuildSearch(m.g, 1, 1334, kResults);
  m.g.Store32(kBuffer, 7);
  m.g.Store16(kBuffer + 12, 1);
  m.g.Store16(kBuffer + 14, 1);
  m.g.Store32(kBuffer + 16, kProperties);
  m.g.Store32(kBuffer + 20, kContexts);
  m.g.Store32(kProperties, 0x1000000E);
  m.g.Store32(kContexts, 0x0000800B);
  online::Search(m.g, kBuffer, 32, directory, kTitle);
  online::SearchEx(m.g, kBuffer, 36, directory, kTitle);
  CHECK(lines.size() == 1);
  CHECK(!lines.empty() && lines[0] == "online: session search procedure 7 not applied, properties 0x1000000E, contexts 0x0000800B");
  m.g.Store32(kProperties, 0x10000001);
  online::Search(m.g, kBuffer, 32, directory, kTitle);
  CHECK(lines.size() == 1);
  m.g.Store32(kBuffer, 9);
  online::Search(m.g, kBuffer, 32, directory, kTitle);
  CHECK(lines.size() == 2 && lines[1] == "online: session search procedure 9 not applied, properties 0x10000001, contexts 0x0000800B");
  xmsg::SetLog({});
}

}  // namespace

// Through the XGI table: the console's directory and the running title's id (0 with no XEX header).
uint32_t Sent(Guest g, uint32_t id, uint32_t length) { return xmsg::Dispatch(g, xmsg::kAppXgi, id, kBuffer, length); }

void Routed() {
  online::Directory& directory = *online::Online().directory;
  const Advert own = Session(0x0101, 0), other = Session(0x0202, 7);
  const auto count = [](const Memory& m) { return m.g.Load32(kResults); };
  const auto first_id = [](const Memory& m) {
    const uint32_t record = m.g.Load32(kResults + 4);
    return record ? uint16_t(m.g.Load8(record) << 8 | m.g.Load8(record + 1)) : uint16_t(0);
  };
  {
    Memory m;  // XSessionSearch (0xB0016), empty directory: 0 sessions
    BuildSearch(m.g, 4, 4 * 1326 + 8, kResults);
    CHECK(Sent(m.g, 0xB0016, 32) == xmsg::kHrSuccess && count(m) == 0 && m.g.Load32(kResults + 4) == 0);
  }
  directory.Publish(own);
  directory.Publish(other);
  {
    Memory m;  // XSessionSearch (0xB0016): the running title's session only
    BuildSearch(m.g, 4, 4 * 1326 + 8, kResults);
    CHECK(Sent(m.g, 0xB0016, 32) == xmsg::kHrSuccess && count(m) == 1 && first_id(m) == 0x0101);
  }
  for (const uint32_t users : {5u, 6u}) {
    Memory m;  // XSessionSearchEx (0xB001C): 3 + 2 open slots
    BuildSearch(m.g, 4, 4 * 1326 + 8, kResults, users);
    CHECK(Sent(m.g, 0xB001C, 36) == xmsg::kHrSuccess && count(m) == (users <= 5 ? 1u : 0u));
  }
  for (const uint16_t key : {uint16_t(0x0101), uint16_t(0x0202)}) {
    Memory m;  // XSessionSearchByID (0xB001B): another title's session is not given
    BuildById(m.g, 1334, kResults);
    m.g.Store8(kBuffer + 4, uint8_t(key >> 8)), m.g.Store8(kBuffer + 5, uint8_t(key));
    for (uint32_t i = 6; i < 12; ++i) m.g.Store8(kBuffer + i, 0);
    CHECK(Sent(m.g, 0xB001B, 20) == xmsg::kHrSuccess && count(m) == (key == 0x0101 ? 1u : 0u));
  }
  for (const auto& [id, length] : {std::pair{0xB0016u, 36u}, {0xB001Cu, 32u}, {0xB001Bu, 36u}}) {
    Memory m;  // a length the wrappers do not send: nothing written
    BuildSearch(m.g, 4, 4 * 1326 + 8, kResults);
    const auto before = m.bytes;
    CHECK(Sent(m.g, id, length) == xmsg::kHrSuccess && before == m.bytes);
  }
  directory.Withdraw(own.id());
  directory.Withdraw(other.id());
}

int main() {
  EmptyById();
  EmptyEx();
  Refused();
  HeaderNotLeftAsItWas();
  ExactLayout();
  Selection();
  DirectoryRefused();
  EverySize();
  RandomAdverts();
  Validation();
  PublishRefusedAndCapped();
  QueryLogged();
  Routed();
  if (g_failures) std::printf("%d check(s) failed\n", g_failures);
  return g_failures != 0;
}
