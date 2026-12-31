// The console's local time: the zone its XCONFIG_USER_TIME_ZONE_* settings hold (config.h), in the form the statically
// linked GetTimeZoneInformation of the titles reads, and the host's zone put into those settings.
#pragma once

#include <cstdint>
#include <functional>
#include <string>

namespace any360::sys {

// UTC to the console's local time at `instant` (a FILETIME in UTC), in 100 ns units, daylight saving included.
// Settings 1 to 7: bias (minutes, UTC = local + bias), two 4-character names, the dates standard and daylight time
// start on as {month, week 1-5 (5 the last), weekday 0 Sunday, hour} bytes, the standard and daylight biases. With a date
// whose month is 0 or that names no day, or with daylight saving off (retail flags bit 1), the bias alone counts.
int64_t LocalTimeOffset(uint64_t instant);

// A zone's offset from UTC over [begin, end), times in seconds since 1970 UTC.
struct ZonePeriod {
  int64_t begin = 0, end = 0;
  int32_t offset = 0;  // local = UTC + offset, seconds
  std::string name;
};
using ZoneLookup = std::function<ZonePeriod(int64_t)>;

// The seven settings for `zone` in the year of `now`. False when its rules do not fit them (not two changes a year, a
// change off the hour, or a date the next year does not follow): the settings then hold the offset of `now` alone.
bool ConsoleTimeZone(const ZoneLookup& zone, int64_t now, uint32_t (&settings)[7]);

// Puts the host's zone into the console's settings, unless one of them is already set. For the start of a title.
void FillTimeZoneFromHost();

}  // namespace any360::sys
