# D3D_LinkShaders on every build of the runtime

Written, not compiled or run: no result yet. No title binds a form of this step before its test has passed.

`D3D_LinkShaders` gives a vertex shader's export instructions the registers the pixel shader reads. The native
(`any360/host/d3d_draw.h`) knew one build. The titles' builds differ in four places, which are parameters of the same
native now, `LinkShadersWith<first register, no-link byte, counts, outputs>`:

| Form | Titles |
|---|---|
| `<3, unread, 20, 9>` | Crackdown, Fable II, Mirror's Edge |
| `<3, 8, 20, 9>` | Call of Duty: Black Ops, Far Cry 3, Split/Second (game and skipper) |
| `<4, 8, 20, 9>` | Burnout Paradise (game and launcher), Forza 2, GTA IV, The Simpsons Game, Sonic '06, SvR 2009 |
| `<3, 0, 16, 10>` | Need for Speed: Most Wanted |
| `<4, 0, 16, 10>` | Test Drive Unlimited |

- first register: r3, or r4 behind the device in r3;
- no-link byte: the byte whose low 3 bits at 7 say there is nothing to link; "unread" where the function leaves that test
  to its callers;
- counts: the word with the number of outputs or inputs; outputs: the first word of the outputs past the fetch list.

`tools/d3d_link_shaders.py --generated <folder>` reads the four from the title's own instructions and prints the bind
line. It refuses a function, or one of the two it calls, whose other instructions are not those of a shape this test runs.
`LinkShadersOrOriginal`, which Call of Duty: Black Ops and Mirror's Edge bind today, is `<3, 8, 20, 9>`: Call of Duty's own
form. On Mirror's Edge's and Crackdown's functions, which do not test the byte, it differs only on a part whose byte says
nothing to link, which their callers do not send.

## Test

`host_d3d_link_shaders_tests`: each of the sixteen modules' own recompiled function (`tools/d3d_link_shaders_models.py`)
against the bound handler, 20,000 calls a module: every byte of guest memory but the dead stack, r1, r13-r31 and lr.
Then the 23 other combinations of the four parameters on the title's inputs: each must give another result than the
title's code. Then what is left to the title's code with nothing written (helpers off, an address in the GPU's register
window, an export list with no end). `tools_d3d_link_shaders_tests`: the parameters read, a changed function refused.

Not covered: the volatile registers after the call (r3-r12, the condition fields), which the title's function leaves as
its last instructions did; the title's own shaders (the parts here are made up); export lists over 4096 words.

`host_d3d_link_shaders_tests --bench [calls]`: a call of the title's code and of the handler, 8 outputs and 6 inputs.
