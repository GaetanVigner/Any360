# A host camera as the Xbox Live Vision camera (2026-12-18)

The owner asked to choose, in the launcher, the camera and the microphone titles see. This step gives titles a host
camera through the XUsbcam family; the microphone is left out (see the end).

## The guest contract, from Burnout Paradise

Burnout Paradise's title DLL (BURNOUTUPDATE.XEX, image 0x88000000) links the XDK's camera library at
0x886C3000-0x886CC000; every XUsbcam call is inside it. Read from the recompiled code (`generated/burnoutupdate`) and
the decrypted image (`out/image/burnoutupdate_image.bin`):

| Call | Arguments | Result |
|---|---|---|
| XUsbcamCreate | r3 the driver's working block (0x4B000 bytes the library allocates), r4 its size, r5 where the handle goes (0x88C0F598) | Win32 code; the library takes a non-zero handle as created (sub_886C4E18) |
| XUsbcamDestroy | r3 the handle | the library frees the working block after it (sub_886C4F38) |
| XUsbcamGetState | none | 0 not connected, 1 not ready, 2 ready: the library maps 2 to success, 1 to ERROR_NOT_READY (21), the rest to ERROR_DEVICE_NOT_CONNECTED (1167) (sub_886CB020) |
| XUsbcamSetCaptureMode | r3 handle, r4 4, r5 the address of a big-endian media subtype GUID, r6 width, r7 height, r8 the frame interval in 100 ns units (10,000,000 / fps, sub_886CACE0), r9 0, r10 completion routine, 9th argument (r1+0x54) its context | Win32 code, 997 pending (sub_886C5210) |
| XUsbcamSetConfig | r3 handle, r4 unit, r5 selector, r6 the address of the value, r7 its size (1, 2 or 4), r8 completion routine, r9 its context | Win32 code, 997 pending (sub_886C5038, sub_886CB4F0) |
| XUsbcamReadFrame | r3 handle, r4 buffer, r5 the caller's bytes a row (2 x width; corrected 2026-12-19, below), r6 completion routine, r7 its context | Win32 code, 997 pending (sub_886C5330) |

- The subtype Burnout passes (0x8893B810) is `{3231564E-0000-0010-8000-00AA00389B71}`, MEDIASUBTYPE_NV12, stored
  big-endian (Data1 the FourCC 'NV12'). Its default mode (0x8893B84C) is 0x0500 x 0x03C0, 1280 x 960; the frame
  queue (sub_886C8F08) keeps five buffers of width x height x 2 bytes, at 30 frames a second (sub_886C4B20).
- Completion routines are called as routine(context, result, bytes). The library's routines write the overlapped's
  status (+0), byte count (+4) and extended error (+24), then queue an APC or set the event (sub_886CB308,
  sub_886CB148). A call that answers anything but 997 has its context freed by the wrapper (sub_886CAD78), so the
  routine must then never run; a call that answers 997 must run it exactly once. The wrapper stores the call's result
  into the overlapped after the call returns, so the routine has to run after that: Any360 runs it on the camera's
  own guest context, never inside the call.
- The (unit, selector, size) triples come from the library's property table (sub_886CAC08): properties 2-4 are unit
  1, selectors 2-4 (sizes 1, 1, 4); 101-111 unit 2, selectors 1-11 (2 bytes, 105 and 111 one byte); 202 and 204
  unit 3, selectors 2 and 4 (1 byte). These match USB Video Class controls: unit 1 the camera terminal (auto-exposure
  mode, priority, absolute exposure time), unit 2 the processing unit (backlight, brightness, contrast, gain, power
  line frequency (1 byte), hue, saturation, sharpness, gamma, white balance temperature and its auto switch (1 byte)),
  unit 3 an extension unit. GetState answering 2 makes the library send three presets of them at once (ids 300, 301,
  105, sub_886CAE98); any result but 0 or 997 turns its state to 3.
- GetConfig, Snapshot, SetView, GetView and Reset: no known title imports them (db/system_calls.json), and Burnout's
  library calls none, so their layouts are unknown. They keep answering as with no camera.

## What Any360 does

With no camera chosen (the default) every answer is the one of 0.1.925: Create and Destroy 0, GetState 0, the others
STATUS_DEVICE_NOT_CONNECTED with nothing written (sys_io_tests' 11 cases against the model, unchanged).

With `--any360_camera=<part of a device name>` (the launcher's Caméra option):
- GetState 2; Create writes the handle 'UCM1' and starts the camera's completion thread (a guest context of its own,
  as the DPC worker); Destroy stops the capture and completes every pending read with ERROR_OPERATION_ABORTED (995)
  before it returns.
- SetCaptureMode takes NV12, YUY2 or UYVY (anything else: ERROR_NOT_SUPPORTED, 50) at up to 4096 x 4096 and starts
  the host device near that size and rate.
- SetConfig keeps the control's value (`UsbCamera::Config`) and succeeds; the host device's own controls are not
  changed.
- ReadFrame checks the buffer holds a frame (ERROR_INSUFFICIENT_BUFFER, 122) and completes with the first host frame
  that arrives after it: the host frame scaled (nearest sample) and converted (BT.601, limited range, from BGRA) into
  the subtype and size the title set, the byte count the frame's. Without a completion routine it waits up to one
  second for that frame (ERROR_TIMEOUT, 1460).
- Host devices: Media Foundation's video capture sources on Windows (source reader, the native mode closest to the
  title's, NV12, YUY2 or UYVY kept as delivered, anything else, MJPEG included, converted to RGB32 by the reader), V4L2
  capture nodes on Linux (memory-mapped streaming, YUYV, UYVY or NV12; a camera that offers only MJPEG cannot be
  used). `--any360_list_devices=<file>` writes `{"cameras": [names]}` and ends the process before the title starts:
  the launcher lists the devices with the game's own build, so a name means the same device to both.
- The ReXGlue SDK's SDL3 (3.5) has only the dummy camera driver compiled in, so SDL could not serve as the backend.

## Tests

`sys_io_tests`: the 11 no-camera cases (64 trials each) and the fake-device scenario: GetState, Create's handle,
SetConfig through a routine and without one (bad size 87, bad handle 6, the values kept), SetCaptureMode refusing an
unknown subtype (50) and starting the device at 64 x 48, 30 fps (interval 333333), ReadFrame before a mode (21), too
small a buffer (122), pending until a frame, then every byte of the NV12 frame from a red 128 x 96 BGRA frame (Y 82,
U 90, V 240) and nothing past it, a YUY2 frame at its own size copied unchanged, Destroy completing a pending read
with 995 before it returns, and the no-camera answers once the device is removed. The five completions are checked
(routine, context, result, bytes) in order.

## Benchmark

`sys_abi_bench 5 "XUsbcam (host camera)"` (bench.txt; bench-before.txt the first version of the conversion). No
original to time: the reference library has no XUsbcam export, and the console's calls go to its camera driver. A
frame's conversion runs on the host device's thread, not on a title's.

| Call | Any360 ns | B/call | allocs |
|---|---|---|---|
| XUsbcamGetState, no camera | 2.9 | 0 | 0 |
| XUsbcamReadFrame, no camera | 4.7 | 0 | 0 |
| XUsbcamSetConfig, no camera | 4.5 | 0 | 0 |
| XUsbcamGetState, camera chosen | 2.8 | 0 | 0 |
| XUsbcamSetConfig (1 byte, no routine), camera chosen | 6.8 | 0 | 0 |
| a frame BGRA 640x480 -> NV12 640x480 | 574,765 (1,360,980 before) | 0 | 0 |
| a frame YUY2 640x480 -> NV12 640x480 | 255,175 (779,425 before) | 0 | 0 |
| a frame BGRA 1280x720 -> NV12 640x480 | 575,845 (1,369,365 before) | 0 | 0 |
| host: memcpy of one NV12 640x480 frame | 6,495 | | |

The conversion was first one function switching on the source format for every sample, with a 64-bit division per
column: specialised per source format (luma alone where only luma is needed) and a 32.32 fixed-point column step, it
is 2.4x (BGRA) and 3.1x (YUY2) faster, the tests unchanged. At 30 frames a second it takes 0.8-1.7% of one core.

## The microphone: left out

Every Xam voice call (XamVoiceCreate, XamVoiceHeadsetPresent, XamVoiceSubmitPacket, XamVoiceClose) sits in the XDK's
XHV voice engine. In the ten titles checked (Crackdown, GTA IV, TDU, Forza 2, Fable 2, CoD BO, Far Cry 3,
Split/Second, Mirror's Edge, The Simpsons Game), captured audio goes only to the voice-chat encoders (other players,
online) and the loopback to the player's own headset; no title registers a raw-audio callback that does anything,
and none has speech recognition. Split/Second's MicDeviceRequest only asks for status, capabilities and USB audio
volume ranges: no samples pass through it. Any360 has no online play, so a host microphone would reach nothing a
player hears or sees: the picker would be a choice with nothing behind it, so it is left out until a title uses
captured audio. Findings (packet layout: +0 status, +4 bytes, +8 buffer, +12 size, +20 format, 16 kHz, 20 ms
packets; formats 0 raw PCM, 1 4-bit ADPCM, 2 mu-law) are kept for that day in microphone.md.

## Correction (2026-12-19): ReadFrame's third argument is a row pitch

Burnout Paradise's driver photo came out flat magenta. With the camera log, run 031 showed the title asking NV12 at
160 x 120 and its first ReadFrame passing 320 bytes, refused with 122. The library's own check in sub_886C5330 refuses
only a non-zero value under twice the mode's width. Its frame queue (sub_886C8F08) gives each read the pair
{2 x width, a buffer in a block of width x height x 2 bytes a frame}. So r5 is the caller's bytes a row, not the
buffer's size, and every read had failed. The photo was the queue's 0xCD fill: Y = U = V = 0xCD is about
RGB(255, 127, 255) in BT.601, and the saved Mugshots held 0xCD only.

Any360 now refuses a non-zero pitch under 2 x width (122), as the library does, and writes the frame packed from the
buffer's start, `FrameBytes` of the subtype (NV12 1.5 bytes a pixel, YUY2 / UYVY 2), within the width x height x 2
block. Whether the console lays NV12 rows at that pitch is not known: the title's use of the frame was not read. The
next photo test settles it: a sheared or striped image means rows at the pitch.

The log now counts reads, on the 1st, 10th, 100th completed read and so on, with the refused count, and prints the
mean luma of frame 31 beside the first one: a black first frame from a camera warming up is told apart from a dark
feed. sys_io_tests: the read as the library makes it (pitch 2 x width, the block 0xCD-filled, every byte checked),
a pitch one under (122), and a YUY2 128 x 96 frame scaled to NV12 64 x 48 checked byte by byte.

## Correction (2026-12-21): the frame is YUY2 rows at the caller's pitch

Burnout Paradise on 0.1.968 (camera sending black: Y 16, U and V 128) showed its photo green at the top and bottom
with one flat mid-grey band at about 50-75% of the height. That is what the title shows when it reads the buffer as
2-byte-a-pixel 4:2:2 rows at its pitch of 320 (2 x 160), while Any360 wrote NV12 packed from the start:
- rows 0-59 held our Y plane (16): read as Y = U = V = 16, dark green;
- rows 60-89 held our UV plane (128): Y = U = V = 128, mid grey;
- rows 90-119 were untouched zeros: green again.
The top and bottom greens are the same colour, and only this reading gives a grey band. Reading NV12 at a 320
pitch would give a bright green band instead.

So XUsbcamReadFrame now writes YUY2 rows (Y0 U Y1 V) at buffer + y x pitch whatever the subtype the title asked for
(Burnout asks NV12), 2 x width bytes a row; the completion's byte count is 2 x width x height. This also matches the
XDK library's buffers (2 x width a row, w x h x 2 a block) and its pitch check.

Still unverified: YUY2 against UYVY order. A uniform black frame cannot tell them apart. With a real picture, the
wrong order shows as a half-resolution, posterised image.
