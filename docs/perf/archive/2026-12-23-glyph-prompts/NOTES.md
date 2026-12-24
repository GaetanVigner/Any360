# 2026-12-23: glyph mechanism C, declared prompt functions

`any360/sys/input_prompts.h` / `src/input_prompts.cpp` (PromptTable, its declaration file, XboxPlaceOf,
ChoosePrompt) and `any360/host/prompts.h` (PromptIdBinding, ANY360_PROMPT_BIND, ChoosePromptFor). docs/GLYPHS.md,
"Declared prompt functions".

## Design

- **The core is pure and decides; the host header only marshals.** The titles at hand pass prompt ids in several
  shapes. Far Cry 3 has three:
  - a record holding the controls as engine strings (its text prompts);
  - an id read from an object, then turned into a name (its QTE prompts);
  - a name passed to a texture loader.

  So only one shape, an id in an argument register, gets a generic binding. The other shapes call `ChoosePromptFor`
  from the title's own wrapper. A wrapper that marshals one engine's strings would go to `layer/engines/<engine>` only
  once a second title of that engine needs it.
- **One query.** The binding asks the host's `PlayerGlyph` (players.h, under its mutex, safe from the game's threads; the views it returns hold because the bindings are set once at
  start, in settings.cpp).
  It never keeps a second `GlyphQuery`, so the prompts, the glyph pages and the input all follow one active device
  and one profile chain.
- **The inverse binding is a pure function of the answer.** `XboxPlaceOf` takes the glyph's pad control by position
  and returns its place on an Xbox pad (OwnPlace, plus the eight stick halves). The title's art for a family is drawn
  by position, which is how SDL 3 and the bindings name controls (C2).
- **Three outcomes.**
  - The title's art: the family is declared and the place has an id.
  - Any360's glyphs: no art for the family, or no id for the place. The title draws the id it asked for, and its
    glyph pages (mechanism A) draw over it.
  - Unbound.

  A title without art for a family never gets a remapped id that its own art would show wrongly.
- **The art set a function draws.** The binding carries the art set its function draws from (-1: the adapter
  switches it). Without that, a family the title has art for in another set would get a remapped id drawn from the
  wrong art, and mechanism A would stay off for it.
- **Refresh.** C answers when the title builds a prompt. The generation (`PlayerGlyphGeneration`) is the adapter's
  signal to rebuild what the title keeps. Where glyph pages cover the same art, the rebuild is required: a stale
  remapped id under a page keyed to that id draws the wrong binding.
- **Limits, written in the doc.**
  - An inverted axis keeps the half asked: the glyph answer names the axis, not its sign.
  - A family listed in two art sets belongs to the first one.

## Rejected

- **Patching the title's prompt strings or records in guest memory from the host.** That shape is engine-specific,
  and it writes into the title's objects.
- **A GlyphQuery of the binding's own.** It would drift from the input's profile and active device.

## Measures

Lane A (NVIDIA, the lock held), Any360 built off origin/main ba6bb8e7, 10 million calls a row. Raw output:
`sys_input_prompts_bench.txt`, `host_prompts_bench.txt`. No original: the titles have no such function.

| Call | ns a call | bytes a call | allocations a call |
|---|---:|---:|---:|
| `ChoosePrompt`, id 1 (A, swapped to B, PS5) | 13.70 | 0 | 0 |
| `ChoosePrompt`, id 17 (left stick up, axes swapped) | 49.52 | 0 | 0 |
| `ChoosePrompt`, id 30 (start) | 45.01 | 0 | 0 |
| host: `GlyphQuery::For`, same controls | 3.04 / 3.28 / 3.85 | 0 | 0 |
| the title function alone (through the ABI) | 0.40 | 0 | 0 |
| bound (`PromptIdCall`: `PlayerGlyph` under its lock, then `ChoosePrompt`) | 21.33 | 0 | 0 |

`ChoosePrompt` costs 10-46 ns more than the host query it reads. Nearly all of it is `ParsePadControl` turning the
answer's control name back into a place, worst for the names it reaches last: stick halves, start. It runs once each
time the title builds a prompt, not on every input read. A place carried in `Glyph` beside its name would remove the
parse. That is a change to the glyph query, left for when a title builds prompts every frame: none known yet, and
FC3's call rate is not measured.

Suite (`layer\sys\test.ps1 -Gpus NVIDIA`): both new tests pass. 4 of 116 ctest tests fail, all Sonic 06 XAudio
(`xdk_xaudio_{mix,i3dl2,effect}_builds_tests_sonic06`, `tools_xaudio_bindings_tests`'s Sonic 06 mix and reverb rows).
The change touches no XAudio code. The failures were real on main: Sonic 06's code had been generated again with the
fused vmaddfp (09:39-09:59, before this run's build at 10:03) and its rows still said kSplit. The rows were corrected
afterwards; the suite on 0.1.1140 passes 126 of 126.
