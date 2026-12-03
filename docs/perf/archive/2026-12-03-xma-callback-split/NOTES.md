# 2026-12-03: the xma scene's audio callback split, and FFmpeg's x86 assembly on it

## Split

The bench's xma line now gives the audio callback's two parts, a frame of audio (256 samples):
- the time inside XMAEnableContext, the kicks (any360::sys decodes on the kick, through FFmpeg's xmaframes WMA Pro
  decoder);
- the mix, the title's own code: reading the voices' 16-bit outputs, gain and pan, six channels.

| part | small 0x3 | lane A 0xFF |
|---|---:|---:|
| kicks (decode, FFmpeg C) | 0.163-0.170 ms | 0.137-0.143 ms |
| mix | 0.028-0.031 ms | 0.019 ms |

That is 32 voices, about 4-5 us a voice a kick. The decode dominates.

## Checked

- **Allocations.** The decoder context, packet and frame are reused: a context is reopened only when its rate or
  channels change, and nothing is allocated per packet. The xma scene's host allocations a frame match city's.
- **Where decoding runs.** On the kick, on the kicking thread, by design. The titles' mixers take the output as
  ready once XMAEnableContext returns, as on the hardware, so decoding ahead on a worker would change when titles see
  their audio.
- **Conversion.** The float-to-16-bit conversion already has its SIMD path (XmaFrameDecoder::Convert, verified
  against ConvertReference).
- **FFmpeg's own assembly.** The bench's and the suite's builds had none: NASM is not on the PATH and the build
  directories were configured without `-DANY360_NASM`. The titles' builds have it (crackdown-any360-sys/build-any360
  uses its tools/nasm).

## The x86 assembly (NASM 2.16.03) against the C build (5 v 5 alternating; ab-*/)

Only FFmpeg's XMA path differs between the two builds.

| profile, resolution | kicks C -> asm | FPS C -> asm | 10% low | 1% low |
|---|---|---|---|---|
| small, 720p | 0.170 -> 0.146 ms | 275.4 -> 280.2 | 226.6 -> 229.5 | 180.2 -> 189.9 (n.s.) |
| small, 1440p | 0.163 -> 0.134 ms | 168.5 -> 168.5 | 148.7 -> 148.5 | 128.7 -> 128.9 |
| lane A, 720p | 0.143 -> 0.124 ms | 706.9 -> 637.6 (z 1.57) | 575.3 -> 562.8 | 513.0 -> 497.2 |
| lane A, 1440p | 0.137 -> 0.111 ms | 702.5 -> 638.3 (z 1.57) | 613.7 -> 563.8 (z 1.57) | 536.7 -> 489.4 (z 1.98, worse) |

The assembly decodes 14-19% faster, as on 2026-11-20 (-20%). Yet lane A's frame rate fell by about 10% with it, and
at 1440p its 1% low by 9% (proven). The kicks take under 0.15 ms of a 1.4 ms frame there, so the drop is not the
decode's own time.

A possible cause, not shown: FFmpeg's AVX paths changing the cores' clock under the renderer's load on this machine.
It needs a check with the CPU flags held at SSE (av_force_cpu_flags), as on 2026-11-20, before the assembly is
trusted on lane A. That matters for the titles, whose builds have it.

## Decision

- Nothing changes in any360::sys. The decode is FFmpeg's, and it already reuses its context and buffers.
- The bench keeps its C build so that its measurements stay comparable.
- What remains of the callback is about 0.1 ms a video frame: 0.69 audio frames a video frame times about 0.15 ms.
  The only lever left is the assembly, whose lane A result is unexplained, or a native WMA Pro decoder.
