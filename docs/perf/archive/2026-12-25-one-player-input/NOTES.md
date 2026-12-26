# One player, a scale per glyph page, half sticks and held buttons (2026-12-25)

## One player (F96)

Crackdown reads user 0 only. Any360's player slots gave its second pad to user 1, where it did nothing; its port worked
around it by giving ReXGlue's input system a `SharedAssignment`, which `InstallPlayers` replaces once the input group is
on `any360::sys`.

- **Where:** `PlayerSlots::set_one_player` changes the answers (`UserOf`, `PadIn`, `Connected`, `keyboard_user`), the slots
  underneath stay as with several players. `PlayerAssignment::DevicesForUser` gives user 0 every device; the runtime's own
  `InputSystem` then merges the states and sends the vibration, as for a pad and a keyboard today. Nothing is merged twice.
- **Vibration to every pad**, not to the pad in use only: a stop always reaches every motor, and changing hands during a
  rumble needs no state of its own. An idle pad on the table rumbles too.
- **Which pad is in use:** `ObservePlayer` read the player's one pad alone to tell it from the keyboard. With one player
  each pad is read alone. The keyboard is never read alone: ReXGlue's keyboard and mouse driver empties its mouse motion at
  each read (`MnkInputDriver::GetDeviceState`), so an extra read would take motion from the title. The keyboard's part is
  what the merged state holds beyond the pads (`sys::WithoutPad`), against each pad's state at this read and the one before,
  because a press can arrive between the merged read and the pad's own.
- **Letting go does not take over:** with two pads held, releasing one is a change but not a use.
- **A pad only connected** shows its prompts at once while the keyboard was never used: the runtime always has a synthetic
  device (its "None" driver), known before the pads when the title polls early, which otherwise shows keys until the first press.
- **Taken once:** `SetOnePlayer` does nothing after `InstallPlayers`; moving pads between users in a running title was not wanted.
- **Seen on the way, not changed:** `HostControllerConnected` reads the whole state only to answer connected or not, and
  `Xam` calls it just before each sample. By the reading of the driver above, that first read empties the mouse motion the
  second one should give the title, one player or several. Not measured.

Poll cost, before and after: `host_players_bench` (`several|one <pads>`), written, **not run** (no timed window). The file
also builds on the tree before this change, for the "before" column. By count, a poll of user 0 with a keyboard device
makes 3 calls of the runtime's `GetState` with several players, and 2 plus one a pad with one player. Commands, each
under the machine lock:

    host_players_bench several 1
    host_players_bench several 2
    host_players_bench one 1
    host_players_bench one 2
    host_players_bench one 4

## A scale per glyph page (F97)

`GlyphPages` enlarged every page by one scale, 4 by default: a 2048x1024 atlas is an 8192x4096 image, 128 MiB and 170.7
with its mips.

- `GlyphPage::scale` comes after `cells`, so adapters that fill the first four fields build and behave the same; 0 is the common scale.
- **Changing a page's scale was broken in the renderer:** the texture cache kept one image per patched texture and copied
  the new patch's levels into it whatever its size. The scale is now part of the image's key. The new size has no earlier
  image to show, so its first draw waits for the composition once, as a page never shown does.
- A patch larger than the device's `maxImageDimension2D` is left out (the title's own texture is drawn) instead of asking
  Vulkan for an image it cannot have.
- Memory, summed from the levels `ComposePatched` and `BuildMips` make (`gfx_patch_tests` prints and checks them): 11,184,812
  bytes at 1x, 44,739,244 at 2x, 178,956,972 at 4x. While a page is composed the main memory also holds the decoded page (8 MiB)
  and the copy for the upload, then a staging buffer of that size while the copy still lives. These peaks are read from the
  code, not measured.

## Half a stick, a held button (F98, asked by the Far Cry 3 port)

- **One rule for halves:** the glyph query answers them (`Glyph::plus`, `minus`); the glyph cells and `ChoosePrompt` both take
  that answer. An axis bound with `invert` keeps the half asked, as mechanism C already did, with its test unchanged: on an
  inverted axis the picture shows the way the title asks for, not the way the hand moves. Changing that is one line in
  `HalfName` (input_glyphs.cpp) and moves both mechanisms together.
- **What changed in mechanism C:** an axis driven by buttons. Before, both halves showed the first button bound; now each shows
  its own.
- **Held picture:** no set has pressed art. Two forms were drawn for the owner to judge: A, the art smaller (0.85 or 0.92); B,
  0.88, a little lower, over a pale halo. One `HeldLook` holds the parameters of either; `kHeldLook` is the one place that
  chooses, 0.92 with no halo until the owner answers. Form B as drawn: `{.size = 0.88, .drop = 0.03, .halo = 1.2, .halo_radius = 0.12}`. Only cells an adapter marks `held` use it.
- The halo is a Gaussian of the smaller glyph's alpha, faded out towards the cell's edges so that nothing reaches a
  neighbour. It is computed with the patch, not per frame. The time to build a page with held cells was not measured.
- The mouse has one picture for all its moves: with the keyboard layout, the right stick's four halves look the same.
