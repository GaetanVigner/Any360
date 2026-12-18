# The USB camera's system calls (2026-12-18, Any360 0.1.925)

Burnout Paradise's title DLL (BURNOUTUPDATE.XEX) imports XUsbcamDestroy, XUsbcamSetConfig, XUsbcamSetCaptureMode and
XUsbcamReadFrame; any360::sys had only XUsbcamCreate and XUsbcamGetState, so the DLL did not link. The whole family
(ordinals 538-547 and 612) is now native, as a console with no Xbox Live Vision camera answers:

| Call | Any360 |
|---|---|
| XUsbcamCreate, XUsbcamDestroy | 0 (the buffers; a failed create stops some titles' loading, as the reference notes) |
| XUsbcamGetState | 0 (not connected) |
| XUsbcamSetCaptureMode, GetConfig, SetConfig, ReadFrame, Snapshot, SetView, GetView, Reset | STATUS_DEVICE_NOT_CONNECTED (0xC000009D), nothing written |

STATUS_DEVICE_NOT_CONNECTED follows HidReadKeys for an absent device. The reference runtime (ReXGlue) implements
Create (0) and GetState (0) and leaves the rest as stubs that log and return whatever r3 held, so a title could
take its first argument as a status; the reference library the tests link has none of these exports.

Tests: `sys_io_tests` runs each of the eleven against its model on random arguments (pointers into the test blocks,
null pointers, the 640x480 buffer size), 64 trials each: the status, and every byte of both blocks unchanged.

Benchmark: each call is one register write (about 1 ns through the ABI, no allocation). There is no original to time:
the reference library lacks the exports and the console's own calls go to the camera driver. A camera is not
emulated; these calls stay off any frame's path.
