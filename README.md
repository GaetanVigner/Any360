# Any360

**A toolkit for turning Xbox 360 games into portable native codebases.** It starts from a static recompilation
([ReXGlue](https://github.com/rexglue/rexglue-sdk)), which runs the game on day one and serves as the reference,
then replaces, piece by piece, what the recompilation still simulates, and finally the game's own code, each piece
checked against the original. The goal is a game that builds natively for Windows, Linux, macOS, Android, x86-64,
ARM64 and WebAssembly from the player's own copy of the game data, the way the projects on
[awesome-decomp-games](https://submitgame.github.io/awesome-decomp-games/) do. What one title needed is reused by
the next: Any360 lists every function of the platform a port must provide, and how much of it is native.

Started from the [Crackdown port](https://github.com/GaetanVigner/CrackdownRewrite) (ReXGlue v0.10.0); thirteen more titles have
followed it onto Any360 (`titles/`), five of them shown below.

## Games running on Any360

Each frame below was drawn by Any360's own renderer (`any360::gfx`, Vulkan) from the game's recompiled code. Click a
game to open its repository.

| [Crackdown](https://github.com/GaetanVigner/CrackdownRewrite) | [The Simpsons Game](https://github.com/GaetanVigner/TheSimpsonsGameRewrite) | [Test Drive Unlimited](https://github.com/GaetanVigner/TDURewrite) |
|:---:|:---:|:---:|
| [![Crackdown on Any360](docs/showcase/crackdown.jpg)](https://github.com/GaetanVigner/CrackdownRewrite) | [![The Simpsons Game on Any360](docs/showcase/simpsons.jpg)](https://github.com/GaetanVigner/TheSimpsonsGameRewrite) | [![Test Drive Unlimited on Any360](docs/showcase/tdu.jpg)](https://github.com/GaetanVigner/TDURewrite) |
| Pacific City, in game | Split-screen co-op | Title screen |

| [Call of Duty: Black Ops](https://github.com/GaetanVigner/CoDBoRewrite) | [Mirror's Edge](https://github.com/GaetanVigner/MirrorsEdgeRewrite) |
|:---:|:---:|
| [![Call of Duty: Black Ops on Any360](docs/showcase/codbo.jpg)](https://github.com/GaetanVigner/CoDBoRewrite) | [![Mirror's Edge on Any360](docs/showcase/mirrorsedge.jpg)](https://github.com/GaetanVigner/MirrorsEdgeRewrite) |
| Zombies, Kino der Toten | The first level's rooftops |

Call of Duty: Black Ops, started on 2026-11-11, runs a campaign level and Zombies on `any360::sys` and `any360::gfx` alone,
with the network it needed (its local server's sockets, kept on the machine). Mirror's Edge, started on 2026-11-19,
the first title on Unreal Engine 3, is playable through its first level the same way; its depth pre-pass, predicated
tiling and shadow maps fixed renderer bugs every title shares (depth read as colour, textures over resolves in bands,
one viewport for every draw).

**No game data, no game binaries.** Any360 holds the toolkit, the system layer, the renderer and reports made of counts,
hashes, addresses and public API names. A title's reconstructed source lives in that title's own repository. Bring
your own copy of the game.

## How it works

A static recompilation already runs an Xbox 360 game on a PC: the game's code is translated once. But every frame
the PC still pretends to be an Xbox 360 (left): it simulates the console's system and its graphics chip,
re-reading each graphics command the game writes and redrawing the scene tile by tile, as the console's video
memory required. Any360 keeps the same game code and replaces these simulated parts with code written for the PC
(right), one function at a time, each checked against the original before the game uses it.

That is where the performance comes from: graphics commands prepared up to 4.4 times faster (measured function by
function, none slower), no Xbox graphics chip left to simulate, and no simulation layer between the game and
Windows or Linux. Once nothing is simulated, the game's own code is rewritten the same way, until it builds as an
ordinary native codebase. The stages and milestones are in [docs/DESIGN.md](docs/DESIGN.md).

<table>
<tr><th>ReXGlue alone: the PC simulates an Xbox 360</th><th>Any360: the simulated parts replaced</th></tr>
<tr>
<td><img src="docs/img/how-it-works-rexglue.svg" width="440" alt="The game talks to a simulated Xbox system and a simulated graphics chip that re-reads each command and redraws the scene per tile"></td>
<td><img src="docs/img/how-it-works-any360.svg" width="440" alt="The same game talks to a native system and native drawing read by a Vulkan renderer without translation, with three numbered gains"></td>
</tr>
</table>

## Progress

[![Any360 progress](docs/progress.svg)](https://gaetanvigner.github.io/Any360/progress.html)

Live page: **https://gaetanvigner.github.io/Any360/** (click the map).

The database, the layers, the tools and how to run them: [docs/REPOSITORY.md](docs/REPOSITORY.md). What is not native
yet, most called first (what runs through ReXGlue counts as not migrated): [docs/ROADMAP.md](docs/ROADMAP.md); the
first of it, Any360's PowerPC translator: [docs/CPU.md](docs/CPU.md); every measured function's time and memory a
call: [docs/perf/FUNCTIONS.md](docs/perf/FUNCTIONS.md).

## License

BSD 3-Clause ([LICENSE](LICENSE)). ReXGlue, which stage 0 patches and links, is BSD 3-Clause too; the vendored FFmpeg
XMA decoder is LGPL-2.1. See [NOTICE.md](NOTICE.md) for the third-party code and for what the repository may and may
not contain. Contributing: [CONTRIBUTING.md](CONTRIBUTING.md).

## Thanks to the contributors

Thank you to everyone who improves Any360:

- [kte122](https://github.com/kte122): 2x MSAA row and layer copies drawn on NVIDIA cards, without stencil export
  ([#2](https://github.com/GaetanVigner/Any360/pull/2))
