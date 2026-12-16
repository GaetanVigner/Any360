# Infinite NT intervals (2026-12-16)

KeDelayExecutionThread converted a relative interval to nanoseconds with `-interval * 100`. Sleep(INFINITE) and
SleepEx(INFINITE, alertable) pass INT64_MIN, which overflowed to 0: the delay returned at once, unless an APC was
already queued. Waits (WaitLimit) had the same conversion, and a relative timer due time could wrap.

Seen in a title: its loader issues ReadFileEx, then one SleepEx(INFINITE, TRUE), then uses the buffer. With reads
completing inside the call the APC is already queued and nothing shows; with overlapped reads (any360_sys_async_io)
the sleep returned before the read completed (10 of 10 boots crashed with a 100 ms completion delay).

Fix: an interval past half of what nanoseconds hold (146 years; INT64_MIN among them) is for ever, in the delay and
every wait; a relative timer due time saturates. An alertable infinite delay ends only on an APC; a non-alertable
one does not return.

Proof (sys_object_tests, 3 runs each; `proof.ps1`): old scheduler.cpp + objects.cpp 6 failing checks in 3 of 3,
fix 0 in 3 of 3. Fast suite lane A NVIDIA green (1333 lines).