# Current-thread pseudo handle reference (2026-12-17)

ObReferenceObjectByHandle on the current-thread pseudo handle (-2) returned the thread's object without taking a
reference. The title's matching ObDereferenceObject then dropped the reference the thread holds on its own object
until it ends. When another thread closed the last handle while that thread still ran, the object was freed: its
free hook joined the thread's host thread under the object lock, while that thread waited for the same lock to drop
its final reference. A host deadlock; every guest wait then blocked on the lock.

Seen in a title: a boot hang now and then (host stack dump: NtClose -> Release -> Scheduler::OnFree -> join, against
Scheduler::Run -> DereferenceObject and the main thread's wait blocked on the object lock). There since the object
manager landed (84f73471).

Fix: the pseudo handle references the thread as any handle does.

Proof (sys_object_tests, 3 runs each; `proof.ps1`): old objects.cpp 1 failing check in 3 of 3, fix 0 in 3 of 3.
Fast suite lane A NVIDIA green (1339 lines). 5 replays of the title on the fixed build all got past the boot.