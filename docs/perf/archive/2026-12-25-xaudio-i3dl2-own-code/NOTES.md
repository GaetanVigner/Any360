# XAudio's I3DL2 reverb on nine titles' own code, run again (2026-12-25)

`xdk::XAudioI3dl2Reverb` against the frame function of each title's recompiled code (tools/ppc_model.py), the programs
`xdk_xaudio_i3dl2_builds_tests_<title>` run again as they were built on 2026-12-24 at 18:15. Their `layer/xdk` sources and
tools/ppc_model.py are those of 0.1.1324 (no difference but two tables of the D3D tests), so the proofs carry that version:
the earlier ones (0.1.1035) came before the native's last change.

Every program: 0 failing, 0 different (`runs.txt`). A frame compares the state, the output, the caller's word and the
control word.

| Title | Address | Build | vmaddfp | Frames |
|---|---|---|---|---|
| fable2 | 82CD6010 | kA | kFused | 252 |
| svr2009 | 8275DD78 | kA | kFused | 252 |
| crackdown | 82A4DCF0 | kB | kFused | 252 |
| forza2 | 823EFE68 | kB | kFused | 252 |
| simpsons | 82C50660 | kC | kSplit | 504 |
| tdu | 826B2260 | kD | kFused | 252 |
| sonic06 | 82562E70 | kD | kFused | 252 |
| mirrorsedge | 82826620 | kE | kFused | 252 |
| gta4 | 8216EC60 | kE | kFused | 252 |

A split build runs its frames twice, with and without the host's FMA; a fused one only with it.

The form tested is the one each port's recompiled code has today (`tools/xaudio_bindings.py --vmaddfp-form` on its
generated folder), and the one its bind line names in the eight ports that have the line. Test Drive Unlimited has no line on
any branch since 65ac7c3, which took it out for want of a call; the line it had was `kD, kFused`.
