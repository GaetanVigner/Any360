#include "any360/sys/time_zone.h"

#include <algorithm>
#include <chrono>
#include <cstring>

#include "any360/sys/config.h"
#include "any360/sys/xam_messages.h"

namespace any360::sys {
namespace {

namespace chrono = std::chrono;

constexpr int64_t kEpochFileTime = 116444736000000000ll, kDay = 86400;

int Year(int64_t seconds) {
  return int(chrono::year_month_day{chrono::floor<chrono::days>(chrono::sys_seconds{chrono::seconds{seconds}})}.year());
}

int64_t NewYear(int year) {
  return int64_t(chrono::sys_days{chrono::year{year} / 1 / 1}.time_since_epoch().count()) * kDay;
}

struct Date {
  uint32_t month, week, weekday, hour;
};
Date Unpack(uint32_t setting) { return {setting >> 24, (setting >> 16) & 0xFF, (setting >> 8) & 0xFF, setting & 0xFF}; }
uint32_t Pack(const Date& d) { return d.month << 24 | d.week << 16 | d.weekday << 8 | d.hour; }
bool Names(const Date& d) {
  return d.month >= 1 && d.month <= 12 && d.week >= 1 && d.week <= 5 && d.weekday <= 6 && d.hour <= 23;
}

// The wall-clock time `date` names in `year`, in seconds since 1970 as if it were UTC.
int64_t Wall(const Date& date, int year) {
  const chrono::year_month month{chrono::year{year}, chrono::month{date.month}};
  const chrono::weekday weekday{date.weekday};
  const chrono::sys_days day = date.week == 5 ? chrono::sys_days{month / weekday[chrono::last]}
                                              : chrono::sys_days{month / weekday[date.week]};
  return int64_t(day.time_since_epoch().count()) * kDay + date.hour * 3600;
}

// The date rule a change at `wall` follows; false when it is not on an hour.
bool RuleOf(int64_t wall, Date& date) {
  if (wall % 3600) return false;
  const chrono::sys_days day = chrono::floor<chrono::days>(chrono::sys_seconds{chrono::seconds{wall}});
  const chrono::year_month_day ymd{day};
  const unsigned number = unsigned(ymd.day());
  const unsigned length = unsigned((ymd.year() / ymd.month() / chrono::last).day());
  date = {unsigned(ymd.month()), number + 7 > length ? 5u : (number - 1) / 7 + 1, chrono::weekday{day}.c_encoding(),
          uint32_t((wall - int64_t(day.time_since_epoch().count()) * kDay) / 3600)};
  return true;
}

uint32_t Name(const std::string& name) {
  uint32_t packed = 0;
  for (size_t i = 0; i < 4; ++i) packed = packed << 8 | (i < name.size() ? uint8_t(name[i]) : 0);
  return packed;
}

// Seconds from UTC to the settings' local time at `utc`.
int64_t OffsetAt(const uint32_t (&zone)[7], int64_t utc) {
  const int64_t bias = int32_t(zone[0]);
  const Date to_standard = Unpack(zone[3]), to_daylight = Unpack(zone[4]);
  // As the titles' GetTimeZoneInformation: without both dates, or with daylight saving turned off (retail flag 2),
  // the bias alone counts.
  if ((Console().retail_flags & 2) || !Names(to_standard) || !Names(to_daylight)) return -bias * 60;
  const int64_t standard = -(bias + int32_t(zone[5])) * 60;
  const int64_t daylight = -(bias + int32_t(zone[6])) * 60;
  const int year = Year(utc + standard);
  // Each date is on the clock in force before it.
  const int64_t starts = Wall(to_daylight, year) - standard, ends = Wall(to_standard, year) - daylight;
  const bool saving = starts < ends ? utc >= starts && utc < ends : utc >= starts || utc < ends;
  return saving ? daylight : standard;
}

}  // namespace

int64_t LocalTimeOffset(uint64_t instant) {
  const int64_t since = int64_t(instant) - kEpochFileTime;
  return OffsetAt(Console().time_zone, since / 10'000'000 - (since % 10'000'000 < 0)) * 10'000'000;
}

bool ConsoleTimeZone(const ZoneLookup& zone, int64_t now, uint32_t (&settings)[7]) {
  const ZonePeriod current = zone(now);
  std::fill(std::begin(settings), std::end(settings), 0u);
  settings[0] = uint32_t(-current.offset / 60);
  settings[1] = settings[2] = Name(current.name);

  const int year = Year(now);
  const int64_t next_year = NewYear(year + 1);
  struct Change {
    int64_t at;
    int32_t from, to;
    std::string name;
  } changes[2];
  int count = 0;
  ZonePeriod period = zone(NewYear(year));
  // A zone's database may split a year into periods of one offset: only a change of offset counts.
  for (int i = 0; i < 16 && period.end < next_year; ++i) {
    ZonePeriod next = zone(period.end);
    if (next.offset != period.offset) {
      if (count == 2) return false;
      changes[count++] = {period.end, period.offset, next.offset, next.name};
    }
    if (next.end <= period.end) break;
    period = std::move(next);
  }
  if (!count) return current.offset % 60 == 0;
  if (count != 2 || changes[0].from != changes[1].to || changes[0].to != changes[1].from) return false;
  const Change& up = changes[changes[0].to > changes[0].from ? 0 : 1];
  const Change& down = changes[changes[0].to > changes[0].from ? 1 : 0];
  if (down.to % 60 || up.to % 60) return false;

  Date dates[2];
  const Change* const of[2] = {&down, &up};
  for (int i = 0; i < 2; ++i) {
    if (!RuleOf(of[i]->at + of[i]->from, dates[i])) return false;
    const int64_t again = Wall(dates[i], year + 1) - of[i]->from;
    if (zone(again - 1).offset != of[i]->from || zone(again).offset != of[i]->to) return false;
  }
  settings[0] = uint32_t(-down.to / 60);
  settings[1] = Name(down.name);
  settings[2] = Name(up.name);
  settings[3] = Pack(dates[0]);
  settings[4] = Pack(dates[1]);
  settings[6] = uint32_t(-(up.to - down.to) / 60);
  return true;
}

void FillTimeZoneFromHost() {
  uint32_t(&settings)[7] = Console().time_zone;
  if (std::any_of(std::begin(settings), std::end(settings), [](uint32_t value) { return value != 0; })) return;
  try {
    const chrono::time_zone* const host = chrono::current_zone();
    const ZoneLookup lookup = [host](int64_t seconds) {
      const chrono::sys_info info = host->get_info(chrono::sys_seconds{chrono::seconds{seconds}});
      return ZonePeriod{info.begin.time_since_epoch().count(), info.end.time_since_epoch().count(),
                        int32_t(info.offset.count()), info.abbrev};
    };
    const int64_t now = chrono::floor<chrono::seconds>(chrono::system_clock::now()).time_since_epoch().count();
    if (!ConsoleTimeZone(lookup, now, settings)) {
      xmsg::LogLineOnce("xconfig: the host's daylight saving rules do not fit the console's settings: today's offset, "
                        "no change of time");
    }
  } catch (const std::exception&) {
    xmsg::LogLineOnce("xconfig: the host's time zone is not available: the console's settings stay UTC");
  }
}

}  // namespace any360::sys
