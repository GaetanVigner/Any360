# The titles' XSession, XLive, XOnline, XUser, XFriends and XInvite messages

31 messages of apps 0xFB (XGI) and 0xFC (XLiveBase) that the known titles import and that are not native, ahead of a
self-hosted online play.

## Sources

The titles' own XDK wrappers (function addresses in `db/system_call_proofs/xmsg_*.json`): the buffer each one sends and
what it does with the answer. No console document or header was available, and no wrapper shows what a console with no
Live answers, so all 31 are `uncertain`.

## What changed

- No answer changed: where no source decides, a call keeps what it did before, return value included.
- The XGI rows and the named XLiveBase rows now say so in the log, once for the app and id; the 7 XLiveBase ids no row
  names keep their "not known" line.
- The logged keys are looked up without a lock after the first one (`g_seen`).
- Unit tests for the 31 by name (`sys_xmsg_title_tests`), benchmark rows in `xam_abi_bench`.

## Open

- Several answers are a success for work that did not happen: session search (3), arbitration, skill, stats reset,
  write and flush succeed with nothing done, and the logon id and NAT type are made up (1).
- The unit tests of the final sources compile; their last run had one wrong expectation each in
  `sys_xmsg_title_tests` and `sys_object_tests`, corrected since and not run again.
- The benchmark rows are built and not yet run: no times, no limit proof, so no function here is closed.
