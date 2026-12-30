# FlushShaders: two builds, each on its title's own code (F102, F134)

## The builds

`tools/d3d_flush_shaders.py` takes a function only when its whole body is one of the listed shapes, and prints the bind.

| title | address | build | bind |
|---|---|---|---|
| Crackdown | 826C6C48 | first | `FlushShadersOrOriginal` |
| Forza Motorsport 2 | 82383A70 | first | `FlushShadersOrOriginal` |
| Simpsons | 8245FA00 | tail | `FlushShadersWith<13488, 0>` |
| GTA IV | 829DAD70 | tail | `FlushShadersWith<13488, 13496>` |
| Burnout Paradise (update) | 88698678 | tail | `FlushShadersWith<13504, 13512>` |

Burnout Paradise's launcher module has the tail build too (825C9F28); it is not tested: the image at hand is the
update's. Mirror's Edge, SvR 2009, Split/Second, Black Ops, Fable II, Far Cry 3, Test Drive Unlimited, Need for Speed and
Sonic have neither build: the finder refuses them.

The tail build's parameters are the device offsets of its hold word and of the hold's state word (0: the build has none).

## What the tail build declines

- `hold` at 0 with a shader whose flag 0x10 is set: the title would go on to report r3 = 245.
- A null bound render target: the title reads through it at +0x1C.

## The stack frames are not a parameter

The patch of the fetches (826C6010 in Crackdown, 8245EDC8 in Simpsons) reads a halfword of its frame that nothing set. Only
its bit 0 gets past the `ori 14`, and it then masks entries of the title's swizzle table. Its eight halfwords are E000 1C00
0380 0070 0008 000A 0008 000E in all five titles, bit 0 clear in each. So the halfword cannot show, and a control with
the frame 32 bytes off saw 0 differences in about 3,800 calls a title. The parameter and that control are gone; the
test checks the table's bit 0.

## The test

`host_d3d_flush_shaders_tests <title> check | control | bench`, on the title's recompiled flush and all it calls.

- check: 63,488 calls, as PM4 and as records, byte 8 at 7 or not, dirty bits 17-20 none, alone and together, with and
  without patched copies and constant lists. A call the native declines is counted, not compared.
- control: each layout field, each mask and the tail build's two parameters made wrong in turn; each must be seen. Where
  the right native declines, a wrong one that takes the call counts as seen: the title's own code is not run there, as it
  may need memory the test does not give.

## Results (5241bb63, `check.txt`, `control.txt`)

| title | compared | declined | different |
|---|---|---|---|
| Crackdown | 61,430 | 2,058 | 0 |
| Forza Motorsport 2 | 61,430 | 2,058 | 0 |
| Simpsons | 60,119 | 3,369 | 0 |
| GTA IV | 60,210 | 3,278 | 0 |
| Burnout Paradise (update) | 60,234 | 3,254 | 0 |

Every control is seen in every title; the right layout and form again: 0 different.

**One difference stands, on a direct call only.** Crackdown's link 826C67A0 called directly with byte 8 at 7: 1,773 of
2,000 calls differ from the native's. Crackdown's flush never makes that call: its copy 826C68E0 asked for the link
10,579 times with byte 8 at 7 and called 826C67A0 0 times; run directly, 826C68E0 did the same (0 of 2,000). The four
other titles' link is 0 different in both states.

Not measured: speed (`bench` is written, not run). Not covered: a case of the tail build in the in-port self-test.
Nothing here allows a bind of the tail build before its speed is known.
