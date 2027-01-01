# Speed of the system calls the titles use: the table before any work (2026-12-31)

[TABLE.md](TABLE.md): the 443 system calls the titles import and any360::sys provides, ordered by processor time a second
in the archived profiles, then by static sites. No game launch; the bench runs of this folder add measures. Calls looked up by ordinal only are not in it.

Verdicts: no measure 249, open 102, open (stub original) 50, limit proven 33, open (differs) 8, 100x 1. Measures: indexed 182, no bench 176, benched, not indexed 73, indexed, with other calls 12.

## What the data does not say

- **No call counts.** The profiles sample processor time; none counts system calls. The order is by time, and a call
  under 1 ms a second (0.1 % of a core) is negligible at the profile.
- **A call absent from a profile is not negligible:** the text reports list only the largest host functions; the
  smallest listed value of each title is in the table below (ms/s).
- **Waiting is not counted**, processor time spent spinning or yielding inside a call is.
- **A bench row is the call that returns at once.** Where the profiled time is a wait, a yield or decoding, the verdict
  says so.
- **A row measured with other calls** (a pair of calls in one bench line) is left open.

## Profiles used

| title | Any360 | runs | seconds | smallest listed ms/s | archive | caveat |
|---|---|--:|---|--:|---|---|
| crackdown | not recorded (2026-11-19) | 7 | 80-80 | 0.182 | 2026-11-19-profile, 2026-11-19-audio-barrier/profile_after, 2026-11-19-reverb-loop-memory/profile_after, 2026-11-19-reverb-double-buffer, 2026-11-19-reverb-context-registers |  |
| mirrorsedge | not recorded (2026-11-24) | 6 | 60-60 | 0.095 | 2026-11-24-idle-backoff/route2/*-true.profile | played route, idle back-off on (the default since) |
| gta4 | 0.1.1324 | 2 | 120-120 | 0.227 | 2026-12-25-gta4-both-cards | burst threads overstated (2026-12-25-profile-and-hitch-reports) |
| farcry3 | 0.1.1450 | 1 | 170-170 | 0.278 | 2026-12-26-farcry3-new-game-profile | file log and NtReadFile trace on |
| codbo | 0.1.1152 | 1 | 60-60 | 0.307 | 2026-12-31-title-profiles/codbo.profile |  |
| simpsons | 0.1.1391 | 1 | 150-150 | 0.079 | 2026-12-31-title-profiles/simpsons.profile |  |
| splitsecond | 0.1.1533 | 1 | 55-55 | 0.056 | 2026-12-31-title-profiles/splitsecond.profile |  |
| tdu | 0.1.1439 | 1 | 60-60 | 0.053 | 2026-12-31-title-profiles/tdu.profile |  |
| sonic06 | 0.1.1391 | 1 | 90-90 | 0.009 | 2026-12-31-title-profiles/sonic06.profile |  |

[2026-12-19-profiles-backlog](../2026-12-19-profiles-backlog/) quotes, without the reports: Fable II 8.6 s in
NtYieldExecution and Forza 2 2.7 s in XMAEnableContext, each in 60 s (0.1.936 to 0.1.938): not in the table's times.

No archived profile report: burnoutparadise, fable2, forza2, nfsmw, svr2009. 
