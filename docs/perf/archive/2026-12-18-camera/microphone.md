# XamVoice* / MicDeviceRequest: how headset audio reaches a title (static RE, read-only)

Sources: ReXGlue generated C++ of Crackdown (`F:\Crackdown\crackdown-xbox360-recompiled\generated\default`, "CD"),
GTA IV (`F:\GTA4\GTA4Rewrite`, same XHV build as CD, addresses differ), TDU, Forza 2, Fable 2, CoD BO, Far Cry 3,
Mirror's Edge, Simpsons, Split/Second. Images: `out/image/*_image.bin`. Helper scripts/indexes: `F:\scratch\xamvoice\`.

## 1. The XHV static library (IXHVEngine), call arguments

All titles link the XDK XHV engine; every Xam voice call is inside it, never in game code.

| Call | Site (CD) | Args | Success |
|---|---|---|---|
| XamVoiceCreate | sub_82A8FA80 @0x82A8FAA8 (recomp.149.cpp:30865); GTA4 0x829B9020 | r3 = user index (0-3), r4 = 15 (constant in every title/XDK version; meaning unknown), r5 = &talker->hVoice (talker+8) | r3 >= 0. On <0 the talker is not registered; if *r5 != 0 it calls XamVoiceClose(*r5) and zeroes it |
| XamVoiceHeadsetPresent | sub_82A8ED90 @0x82A8EDAC (recomp.162.cpp:29799) | r3 = hVoice | BOOL, cached in talker+192 |
| XamVoiceSubmitPacket (capture) | sub_82A929C8 @0x82A92A38 (recomp.125.cpp:32043); GTA4 0x829BC470 | r3 = hVoice, r4 = 1, r5 = packet | r3 >= 0 = queued; <0: library sets pkt+0 = 0xC0000001, pkt+4 = pkt+12 |
| XamVoiceSubmitPacket (render) | sub_82A8F578 @0x82A8F7F0 (recomp.65.cpp:32750); GTA4 0x829B8D68 | r3 = hVoice, r4 = 0, r5 = packet | r3 >= 0; <0: pkt+0 = 0 and packet recycled |
| XamVoiceClose | sub_82A8FA80 (failure), recomp.114:30644, 81:31953 | r3 = hVoice | ignored |

Capture is submitted only when `talker->hVoice != 0` and `talker+196 & 0xF0000` (communications privilege bits,
from XamUserCheckPrivilege 252/251, or forced by XHV_INIT_PARAMS.bRelaxPrivileges, or signed-out default 0x26404).

## 2. Packet structure and data format

Packet (24+ bytes, big-endian), both directions:
- +0 status: library polls it; 259 (STATUS_PENDING) = not done, anything else = complete (0 = success, <0 = failed:
  buffer zeroed with memset). The library does NOT write 259 before submitting: XAM must (or complete synchronously).
- +4 completed bytes (library recomputes it on capture completion).
- +8 buffer pointer, +12 buffer size in bytes.
- +16 written by XAM (device info?): VAD adds +200 to threshold when `(v & 0xF0000000) == 0x40000000 && (v & 0xFF) >= 9`.
- +20 format code. Library sets it before capture submit from talker+140 (= 1, sub_82A8FB38 @0x82A8FE8C) after
  dividing +12 by 4; it reads it back at completion (sub_82A92BD8), so XAM may change it:
  - 0: raw PCM16 (no expansion; but +12 was already /4, so only a quarter of the buffer).
  - 1: 4-bit ADPCM, ITU G.726-style (sub_82A914B8 is the Sun g72x `fmult`/predictor code; 54-byte state template
    at 0x8205B128), two codes per byte, decoded output <<2 -> PCM16. Two halves decoded (r31 = size/2).
  - 2: 8-bit G.711 mu-law (table CD 0x82AF34C0, GTA4 0x82A98510 = exact mu-law), each byte written twice (8 kHz -> 16 kHz).
  After decode +12 <<= 2, +20 = 0.
- Render (r4 = 0): library converts title PCM16 in place to the same 4-bit codec (clamped to +-7880), +12 >>= 2,
  +20 = 1. So the headset render wire format is the same 4:1 codec.
- Rate: 16 kHz mono PCM16 after decode (constant 16000 in sub_82A92808 VAD: ms = samples*1000/16000).
- Pacing: sub_82A92BD8 consumes one completed packet per 20 ms of elapsed time (tick accumulator obj+20 >= 20), and
  resubmits it; 10 capture packets per talker (sub_82A8FE7C r5 = 10). Packet PCM size = LCM of the enabled modes'
  encoder frame sizes (sub_82A92618); not resolved statically. 20 ms pacing implies 640 B PCM = 160 B in format 1 /
  format 2 (inference).

After decode (sub_82A92808, CD; CoD BO sub_824EF548 identical):
1. If engine+40 (= XHV_INIT_PARAMS+32, pfnMicrophoneRawDataReady) != 0: call it (userIndex, pcm, bytes, &voiceDetected).
2. If engine+32 (bCustomVADProvided) == 0: built-in VAD (mean |sample| vs threshold, 300/500/600 ms hangover).
3. If voice detected: copied to each enabled processing mode's encoder (sub_82A92A98 -> sub_82A89C98 / sub_82A89CC0),
   i.e. XHV voice-chat codec packets for IXHVEngine::GetLocalChatData, and the loopback mode (plays own voice back
   to the headset through the render path).
Engine layout: XHV_INIT_PARAMS copied to engine+8 (48 B in CD/GTA4 sub_82A8CD40, 52 B in CoD BO sub_824E9680).

## 3. What XamVoiceHeadsetPresent controls
talker+192. On a change it re-reads the profile voice settings (XamUserReadProfileSettings 0x1004000C-E: muted,
voice through speakers, volume) and privileges, then notifies the engine (sub_82A8C1A0). Visible to the title through
IXHVEngine::IsHeadsetPresent (HUD headset icons, "voice through speakers" routing). It does not gate capture by
itself; XamVoiceCreate's success does (the handle).

## 4. Split/Second MicDeviceRequest
Library at 0x88DBBxxx-0x88DBDxxx (sub_88DBBD60, sub_88DBC410, sub_88DBCBC8, public entries sub_88DBCDC0 /
sub_88DBD0B0 / sub_88DBD2D8 / sub_88DBCC58, called by title code sub_88BB66D0, sub_88BB6E70, sub_88BB5D80). It maps a
device to class 0x50000000 -> RmcDeviceRequest or 0x60000000 -> MicDeviceRequest. Requests: type 0 status
(port at +2, result at +4: 1-3 or 5), type 9 capabilities, and USB Audio Class control transfers (bmRequestType 0xA1,
GET_MIN 0x82 / GET_MAX 0x83, wValue 0x0200 = volume, wLength 2, data at device+128) with completion routine at +0x10
(state machine sub_88DBC410, states at +36). Only control/volume: no sample buffer ever passes through it. It is a
USB microphone/Vision-camera *control* path, not an audio path; I could not find where Split/Second would read that
mic's samples (not via XamVoice; XHV engine there has pfn = 0). Not determined whether it is the Vision camera.

## 5. Who consumes microphone audio (XHV_INIT_PARAMS.pfnMicrophoneRawDataReady at params+32)

| Title | XHVCreateEngine call | pfn | bCustomVAD |
|---|---|---|---|
| Crackdown | sub_823C5F68 (recomp.147:8634) -> sub_82A89BA8 | 0 | 0 (2 local modes, 1 remote) |
| GTA IV | sub_82768990 (recomp.138) -> sub_829B3DE8 | 0 | 0 (1 mode) |
| TDU | sub_826A4A90 (recomp.40:11802) | 0 | 0 (2 local modes) |
| Forza 2 | sub_82299C88 (recomp.16:3828) | 0 | 0 |
| Fable 2 | sub_82304008 (recomp.176:2772) | 0 | 0 |
| CoD BO | sub_823C5990 (recomp.19:19236) | 0 | 0 |
| Far Cry 3 | sub_83B11D80 (recomp.258:35181) | 0 | 0 |
| Split/Second | sub_886159A0 (recomp.204:10466) | 0 | 0 |
| Mirror's Edge (UE3) | sub_827F26C8 | 0x827F25F0 | ? |
| Mirror's Edge / Simpsons (EA DirtySDK 'voip') | sub_829D8748 / sub_824276A0 | *0x830ADB44 / Simpsons global, only if set; bCustomVAD = 1 then | |

Mirror's Edge UE3 callback 0x827F25F0 forwards (user, pcm, samples) to vtable+96 of the global voice object
(*0x830F5D0C, vtable 0x821CC5A8, the only vtable with that Init); slot +96 = sub_82550298 = empty `return`.
DirtySDK: the global is set only by VoipHeadsetControl selector 'mrdr' (0x6D726472, sub_829D8618 /
Simpsons sub_82427D40); no caller passes that literal selector in either title, so it stays 0.

Conclusion: in every title examined, captured audio only feeds the XHV voice-chat encoders (sent with
GetLocalChatData to remote players) and the loopback mode (own voice back to the headset). No title uses mic audio
offline: no raw-data callback that does anything, no speech recognition found. Feeding a host microphone would only
matter with online voice chat (which Any360 does not have) or for loopback. If ever implemented: return a handle from
XamVoiceCreate, HeadsetPresent = 1, and for r4 = 1 fill +12 bytes in format 2 (mu-law at 8 kHz, simplest) or 1
(G.726-style 4-bit at 16 kHz), set +20 accordingly, +0 = 259 then 0 at 20 ms per packet.

Not determined: meaning of XamVoiceCreate r4 = 15; exact capture packet byte size; XAM's +16 field; Crackdown's mode
pointers (no image); Simpsons/ME computed (non-literal) control selectors were not exhaustively ruled out.
