# LzmaDec_DecodeReal with its input in the dictionary (Far Cry 3, 31 December 2026)

Far Cry 3's two callers of the decoder (`8242E610`, `829BFA58`) decompress in place, the input at the end of the output
buffer, read from the recompiled code. The native refused any input overlapping the dictionary, so it would have declined
those calls; it now takes them. Tests with the input in place, against the title's own code and through the handler: 0
different. Not checked in the game, and nothing is bound.

Times after the change (`times/`, two rounds, parts of the title's image packed by the test's encoder), ns a byte decoded:

| Bytes | Title | Native | Gain | At most |
|---:|---:|---:|---:|---:|
| 4,096 | 15.0-15.3 | 9.9 | 1.51-1.55x | 4.2-4.3x |
| 65,536 | 21.3 | 10.1 | 2.11-2.12x | 6.3x |
| 1,048,576 | 19.2-19.8 | 8.9-9.0 | 2.13-2.24x | 5.6-5.8x |
| 4,194,304 | 20.0-20.5 | 8.9 | 2.24-2.32x | 5.7-5.8x |

"At most" is the title over the bound: the chain of the bits' ranges, each depending on the one before. The native's times
are those of 30 December (`../2026-12-30-library-own-code/`); the title's code is faster on the large sizes here.
