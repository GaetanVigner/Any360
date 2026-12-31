// The console's zone settings and local time, against zones whose changes are written out by date.
#include <chrono>
#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>
#include <vector>

#include "any360/sys/alloc_meter.h"
#include "any360/sys/config.h"
#include "any360/sys/time_zone.h"

using namespace any360::sys;

namespace {

int g_failures = 0;

#define CHECK(condition)                                          \
  do {                                                            \
    if (!(condition)) {                                           \
      std::printf("%s:%d: %s\n", __FILE__, __LINE__, #condition); \
      ++g_failures;                                               \
    }                                                             \
  } while (0)

int64_t Utc(int year, unsigned month, unsigned day, int hour = 0, int minute = 0) {
  const std::chrono::sys_days date{std::chrono::year{year} / month / day};
  return int64_t(date.time_since_epoch().count()) * 86400 + hour * 3600 + minute * 60;
}
uint64_t FileTime(int64_t seconds) { return uint64_t(seconds * 10'000'000 + 116444736000000000ll); }
int64_t Seconds(int64_t utc) { return LocalTimeOffset(FileTime(utc)) / 10'000'000; }

struct Change {
  int64_t at;
  int32_t offset;
  const char* name;
};

// A zone holding `first` until the first change.
ZoneLookup Zone(int32_t first, const char* name, std::vector<Change> changes) {
  return [=](int64_t at) {
    ZonePeriod period{Utc(1900, 1, 1), Utc(2200, 1, 1), first, name};
    for (const Change& change : changes) {
      if (change.at > at) {
        period.end = change.at;
        break;
      }
      period.begin = change.at, period.offset = change.offset, period.name = change.name;
    }
    return period;
  };
}

uint32_t Bytes(uint32_t a, uint32_t b, uint32_t c, uint32_t d) { return a << 24 | b << 16 | c << 8 | d; }

void Use(const ZoneLookup& zone, bool fits) {
  CHECK(ConsoleTimeZone(zone, Utc(2026, 12, 31, 12), Console().time_zone) == fits);
}

// Offsets just before and at a change.
void Around(int64_t change, int32_t before, int32_t after) {
  CHECK(Seconds(change - 1) == before);
  CHECK(Seconds(change) == after);
}

void North() {
  Use(Zone(3600, "CET",
           {{Utc(2026, 3, 29, 1), 7200, "CEST"}, {Utc(2026, 10, 25, 1), 3600, "CET"},
            {Utc(2027, 3, 28, 1), 7200, "CEST"}, {Utc(2027, 10, 31, 1), 3600, "CET"}}),
      true);
  const uint32_t* z = Console().time_zone;
  CHECK(int32_t(z[0]) == -60 && z[1] == Bytes('C', 'E', 'T', 0) && z[2] == Bytes('C', 'E', 'S', 'T'));
  CHECK(z[3] == Bytes(10, 5, 0, 3) && z[4] == Bytes(3, 5, 0, 2) && z[5] == 0 && int32_t(z[6]) == -60);
  Around(Utc(2026, 3, 29, 1), 3600, 7200);
  Around(Utc(2026, 10, 25, 1), 7200, 3600);
  Around(Utc(2027, 3, 28, 1), 3600, 7200);
  Around(Utc(2027, 10, 31, 1), 7200, 3600);

  // The second Sunday of March and the first of November.
  Use(Zone(-18000, "EST",
           {{Utc(2026, 3, 8, 7), -14400, "EDT"}, {Utc(2026, 11, 1, 6), -18000, "EST"},
            {Utc(2027, 3, 14, 7), -14400, "EDT"}, {Utc(2027, 11, 7, 6), -18000, "EST"}}),
      true);
  CHECK(int32_t(z[0]) == 300 && z[3] == Bytes(11, 1, 0, 2) && z[4] == Bytes(3, 2, 0, 2));
  Around(Utc(2027, 3, 14, 7), -18000, -14400);
  Around(Utc(2027, 11, 7, 6), -14400, -18000);
}

void South() {
  // Daylight time over the new year.
  Use(Zone(39600, "AEDT",
           {{Utc(2026, 4, 4, 16), 36000, "AEST"}, {Utc(2026, 10, 3, 16), 39600, "AEDT"},
            {Utc(2027, 4, 3, 16), 36000, "AEST"}, {Utc(2027, 10, 2, 16), 39600, "AEDT"}}),
      true);
  const uint32_t* z = Console().time_zone;
  CHECK(int32_t(z[0]) == -600 && z[3] == Bytes(4, 1, 0, 3) && z[4] == Bytes(10, 1, 0, 2) && int32_t(z[6]) == -60);
  CHECK(Seconds(Utc(2026, 1, 1)) == 39600 && Seconds(Utc(2026, 7, 1)) == 36000);
  Around(Utc(2026, 4, 4, 16), 39600, 36000);
  Around(Utc(2026, 10, 3, 16), 36000, 39600);
}

void Fixed() {
  Use(Zone(19800, "IST", {}), true);
  const uint32_t* z = Console().time_zone;
  CHECK(int32_t(z[0]) == -330 && !z[3] && !z[4] && !z[6]);
  CHECK(Seconds(Utc(2026, 1, 1)) == 19800 && Seconds(Utc(2026, 7, 1)) == 19800);
  // A database that splits the year without changing the offset.
  Use(Zone(19800, "IST", {{Utc(2026, 5, 1), 19800, "IST"}}), true);
  CHECK(!z[3] && !z[4]);
}

void NotFitting() {
  const uint32_t* z = Console().time_zone;
  const auto today_only = [&](int32_t offset) {
    CHECK(int32_t(z[0]) == -offset / 60 && !z[3] && !z[4] && !z[6]);
  };
  // A change at half past.
  Use(Zone(0, "A", {{Utc(2026, 3, 29, 1, 30), 3600, "B"}, {Utc(2026, 10, 25, 1), 0, "A"}}), false);
  today_only(0);
  // A date the next year does not follow.
  Use(Zone(0, "A",
           {{Utc(2026, 3, 29, 1), 3600, "B"}, {Utc(2026, 10, 25, 1), 0, "A"},
            {Utc(2027, 4, 15, 1), 3600, "B"}, {Utc(2027, 10, 31, 1), 0, "A"}}),
      false);
  today_only(0);
  // One change in the year, and four.
  Use(Zone(0, "A", {{Utc(2026, 3, 29, 1), 3600, "B"}}), false);
  today_only(3600);
  Use(Zone(0, "A",
           {{Utc(2026, 2, 1), 3600, "B"}, {Utc(2026, 3, 1), 0, "A"}, {Utc(2026, 4, 1), 3600, "B"},
            {Utc(2026, 5, 1), 0, "A"}}),
      false);
  today_only(0);
}

void Settings() {
  uint32_t (&z)[7] = Console().time_zone;
  std::memset(z, 0, sizeof z);
  CHECK(LocalTimeOffset(FileTime(Utc(2026, 7, 1))) == 0);
  // A date that names no day: the bias alone.
  z[0] = 60, z[5] = uint32_t(-30), z[6] = uint32_t(-60), z[3] = Bytes(13, 1, 0, 0), z[4] = Bytes(3, 9, 0, 0);
  CHECK(Seconds(Utc(2026, 7, 1)) == -3600);
  CHECK(LocalTimeOffset(0) == -36'000'000'000ll && LocalTimeOffset(0x7FFFFFFFFFFFFFFFull) == -36'000'000'000ll);
  // With both dates the standard bias counts, unless daylight saving is off.
  z[3] = Bytes(10, 5, 0, 3), z[4] = Bytes(3, 5, 0, 2);
  CHECK(Seconds(Utc(2026, 1, 1)) == -1800 && Seconds(Utc(2026, 7, 1)) == 0);
  Console().retail_flags |= 2;
  CHECK(Seconds(Utc(2026, 1, 1)) == -3600 && Seconds(Utc(2026, 7, 1)) == -3600);
  Console().retail_flags &= ~2u;
  // Settings already set are not the host's to change.
  const uint32_t kept = z[0];
  FillTimeZoneFromHost();
  CHECK(z[0] == kept && z[5] == uint32_t(-30));
}

void Host() {
  uint32_t (&z)[7] = Console().time_zone;
  std::memset(z, 0, sizeof z);
  FillTimeZoneFromHost();
  const std::chrono::sys_seconds now = std::chrono::floor<std::chrono::seconds>(std::chrono::system_clock::now());
  try {
    const auto offset = std::chrono::current_zone()->get_info(now).offset.count();
    CHECK(Seconds(now.time_since_epoch().count()) == offset);
  } catch (const std::runtime_error&) {
    CHECK(!z[0]);
  }
}

void Allocations() {
  const AllocCounts before = ThreadAllocations();
  for (int i = 0; i < 100; ++i) LocalTimeOffset(FileTime(Utc(2026, 7, 1)));
  CHECK(ThreadAllocations().count == before.count);
}

}  // namespace

int main() {
  North();
  South();
  Fixed();
  NotFitting();
  Settings();
  Host();
  Allocations();
  std::memset(Console().time_zone, 0, sizeof Console().time_zone);
  std::printf("sys_time_zone_tests: %d failure(s)\n", g_failures);
  return g_failures ? 1 : 0;
}
