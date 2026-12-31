# WSAEventSelect on a socket already selected

## The bug

Crackdown's system link loop (sub_82461B30) re-selects its TCP socket and its VDP socket with WSAEventSelect (FD_READ),
waits for any of the two events, and never resets one itself. WSACreateEvent makes a manual-reset event, and
WSAEventSelect did not clear it: once the TCP event had been set, the wait answered index 0 for ever and the VDP socket
was never read ("the other player's system is not responding"). `ReselectedSockets` in sys_adapter_tests is that loop;
it failed 6 checks before the change.
`StreamAndDatagramEvents` is the online handler's repro of the same loop.

## The change

WSAEventSelect clears the event, then sets it again at once when a socket of that event still holds what it selected. An FD_CONNECT or FD_CLOSE already signalled is signalled again, so a re-select
before the wait does not lose it. A new connect on the socket forgets them.

This is not what desktop Windows does: its page says the event is reset through WSAEnumNetworkEvents, and ReactOS's
AfdEventSelect only sets it. The justification is the title's code: the loop above can only read its second socket if
the console's stack drops the answered signal. No Xbox 360 document was read, and no console run confirms it.

## Measures

`xam_abi_bench_run1.txt` (machine lock, 9 repeats): 85 ns when the watch thread still waits on the socket (no host call,
no allocation). Its "original" column (102 ns) is the reference's stub, which does none of the work: not a speed
comparison. A socket whose signal was already reported is checked with one host select: about 1.2 us (`bound: select`
0.89 us, plus the event's clear and set), measured before the idle path was added.

The system link itself was not replayed here: no game run in this phase.
