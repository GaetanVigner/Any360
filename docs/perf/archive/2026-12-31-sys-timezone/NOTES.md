# The console's time zone filled from the host's

## What titles read

The XTL's `GetTimeZoneInformation`, linked into the title, reads `ExGetXConfigSetting` (category 3) settings 1 to 7, then
12. A static scan of the recompiled code found its reader in all 14 titles (Crackdown `sub_82AD74D0`; spot-checked in
Need for Speed and Fable 2); not verified in the Call of
Duty multiplayer module and Far Cry 3's Uplay browser, which have no image. An XTL helper returning the bias plus the
bias active now feeds a "time minus bias" function (by its shape `FileTimeToLocalFileTime`) in six titles. Names are
read from behaviour; indirect calls were not searched.

## Settings

Read in the Crackdown reader: 1 bias in minutes (UTC = local + bias); 2 and 3 four characters of the standard and
daylight names; 4 and 5 the standard and daylight dates as the bytes month, week (5 the last), weekday, hour; 6 and 7 the
standard and daylight biases. A transition date is on the clock in force before it, as Win32's
`TIME_ZONE_INFORMATION`.

In Crackdown, read for what it does with them: `sub_82AD6FC0` (`GetTimeZoneInformation`) clears the daylight fields when
setting 12 (retail flags) has bit 1, and compares now, in UTC, with each date plus the bias in force before it
(`sub_82AD7278`: weekday 0 Sunday, week 5 the last). The XTL bias helper (read in Need for Speed, `sub_8284F088`) adds
to the bias the standard or daylight bias only when the state is known: without dates, the bias alone.

## Behaviour

- At the start of a title the host fills settings left all zero from its own zone: the current year's two changes,
  checked against the next year's. Rules that do not fit leave today's offset and one log line. Tests, benches and tools
  do not fill them: UTC.
- `GetLocalTime` and `FileTimeToLocalFileTime` apply the daylight saving of now, as Win32 and the XTL helper.
  `XamFormatDateString` and `XamFormatTimeString` apply that of the date shown. Rules are those of the settings, so a
  date of a year with other rules is shown under the current ones (the host's database gave its year's before).
- Visible effect: the local time a title computes itself goes from UTC to the host's time.
- Not checked against a console, nor in a running title.

## Cost

`sys_abi_bench_run1.txt` (`sys_misc_calls_bench`, a zone with daylight saving): `FileTimeToLocalFileTime` 46.7 ns and
`GetLocalTime` 57.9 ns, from 23.4 and 32.3 ns without it. The original column is the reference's stub, which does
nothing but log: not a speed comparison.
