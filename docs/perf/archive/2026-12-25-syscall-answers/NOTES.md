# System calls that answered without doing the work

Found by the synthetic bench's coverage pass: the answers below had no source but Any360 or the reference runtime.
Tests: `sys_adapter_tests`. No game has run with these changes. The signature pair, found in the same pass, has its own
folder (2026-12-25-console-signature).

## NetDll_XNetSetSystemLinkPort: 0 instead of 1

- Read: Far Cry 3 (83B7EE40) goes on to XHttpStartup from 0 and calls WSACleanup otherwise; Split/Second (88D4DFAC)
  goes on from 0 and logs an error otherwise. The 1 was the reference's.

## ExRegisterTitleTerminateNotification: the routines run

- Read: a registration is {routine, priority, LIST_ENTRY}. Priorities seen: 0x6F000000 (XAPI's cache partition) and
  0x7D800000. A routine gets its registration in r3 (Forza 2 82755098 passes r3 straight to
  ExRegisterTitleTerminateNotification with r4 = 0; another library's compares it with its own registration). The cache
  routine sets an event and waits for its thread, so the title's threads must still run.
- **Inferred, not read**: the highest priority runs first (from the original Xbox's shutdown notifications).
- **Our choice, not the console's**: 2 seconds for all the routines. When it is reached, a log line names the routine
  that was running and the title closes without it and the ones after it.
- Run at XamLoaderTerminateTitle, XamLoaderLaunchTitle and the window's closing (`StopSystemFromSettings`), once. Not at
  HalReturnToFirmware, a bug check or an uncaught exception: nothing read says the console does.
- Not covered by a test: the window's closing itself.

## Overlapped Winsock and WSAEventSelect on the loopback sockets

- Read in the titles: 0 is followed at once by WSAGetOverlappedResult, 997 is pending, 10054 tries again, 10038 is a
  closed socket (Forza 2 826EA8D8); WSAEventSelect with FD_READ, then a wait on the event (Crackdown 824617A8, 82461B30);
  Forza 2 gives no completion routine there (the other sites were not checked for it).
- Read in Microsoft's public pages of Windows' Winsock (WSARecvFrom, WSAGetOverlappedResult, WSAEventSelect): the values
  returned, the event cleared at the start and set at the end, the event ignored when there is a completion routine, the
  calls that arm an event again, the non-blocking switch, what an accepted socket inherits.
- **Inferred, not read**: that the console's Winsock does the same; the fields of WSAOVERLAPPED (Windows' ones); the NT
  status kept in Internal.
- Limits: a completion routine gets three arguments, not its flags; FD_OOB is never reported; on Windows a receive the
  title makes on a blocking socket at the same instant as a pending one can hold the watching thread until data comes.
- Nothing leaves the machine. One thread, started by the first pending operation or WSAEventSelect, sleeps in select.

## RtlCaptureContext: the registers written

- Read: titles keep 0xA40 bytes for it and then store the program counter at +8 themselves; the callers are XAPI's
  unwinder (Forza 2 8275DDB0) and the stack cookie report (82803E70).
- **Inferred, not read**: the program counter is the caller's return address.
- Left as they were, values not known: the flags (+0), MSR (+4), the vector status (+0x228 to +0x23F). A register the
  recompiled code keeps in a host local is not in the context it hands over, so its value here can be an older one.

## IoCompleteRequest: not fixed

- Read: seven titles call it, from the dispatch routines of their own file system drivers, with the status at +16 and the
  information at +20 of the packet. `Xam::CreateDevice` keeps no driver, and no code found here sends a packet to one.
- Not known: where the console's packet keeps its caller's status block and event. The answer is kept, with one log line
  a run.
