# The draws on each title's own predicated-query bit (F134)

State: built and run on 5241bb63, 0 different; **not timed**. Nothing here allows a bind yet.

## The fault

`d3d_draw.h`'s DrawIndexed, DrawVertices and SetPredication held bit 0x02 of the tiling flags (and 0x08, 0x10, 0x20,
0x40) as numbers, behind `D3dReferenceBits`: on a title whose bit is 0x01 they declined every call (Simpsons, GTA IV,
Burnout Paradise, Mirror's Edge, Split/Second).

## The change

- The bits come from the layout: `query_mask`, `tiled_mask`, `tiled_match_mask`, `no_query_mask`, `query_options_mask`,
  `query_pending`. SetPredication uses `SetTilingQuery`, which the tiling setters already used.
  `SetTilingQuery` no longer reads the options byte when `query_options_mask` is 0: Mirror's Edge and Split/Second leave
  that byte's place unread.
- Each of the three declines when a field or bit it uses is unread. `query_options_mask` 0 and `query_pending` below 2 are
  values read in titles' code (no option, fewer pending bytes), so only the unread value declines there. SetPredication
  has no use for `recording_mask`, nor the draws for any bit but `query_mask`.
- BeginVertices, BeginIndexedVertices and every other function keep the gate they had.

## Fields read for it

The draws' query word is taken from ids at `tiling_pending[0] + 1`, and `tiling_pending[0]` was unread in all five titles:
removing the gate alone would have read outside the device. `tools/d3d_draw_fields.py` reads four fields in the draws and
SetPredication; where the layout already had one of them, both agree in every title (the map tool stops otherwise).

| title | tiling_pending[0] | bool_constants[0] | tile_bins | tiling_bins_set |
|---|---|---|---|---|
| Simpsons, GTA IV | 12113 | (had it) | (had it) | (had it) |
| Burnout Paradise | 12121 | 10112 | (had it) | (had it) |
| Mirror's Edge | 12121 | 10112 | (had it) | 10932 |
| Split/Second | 12297 | 10112 | 12884 | 10932 |
| Test Drive Unlimited | 11857 | 9984 | (had it) | unread |
| Sonic | (had it) | 9984 | (had it) | (had it) |

Also Black Ops (bool_constants[0], tile_bins, tiling_bins_set), Far Cry 3 (bool_constants[0], tiling_bins_set), SvR 2009
(tiling_bins_set) and Need for Speed (bool_constants[0]): their draws still lack other fields.

## The bit in the other five titles

The draws load the flags byte beside the pending query's byte and test the variant's bit before they put bit 8 in the
query word. `tools/d3d_draw_fields.py` reads the byte, the bit and the two pending offsets there; in the nine titles that
had them (Sonic's included) all four agree with the layout. In SvR 2009 and Fable II the linker placed the draws outside
the D3D range: they are looked for in the whole title when the range has none.

| title | query_mask | tiling_flags | tiling_pending[0], [1] | read in | then also read |
|---|---|---|---|---|---|
| Black Ops | 0x01 | 10940 (had it) | 12297, 12363 | 824A3720, 824A3CD8, 824A40C8 | no_query_mask 12, query_options_mask 0, query_pending 1, target_format_mask 8 |
| SvR 2009 | 0x01 | 10940 (had it) | 12121, 12187 | 825A3E98, 825A4340 | the same four |
| Far Cry 3 | 0x01 | 11068 | 12497, 12563 | 8366A3B8, 8366A878, 8366AC90 | the same four, and the five tiled masks |
| Need for Speed | **0x04** | 10432 (had it) | 12233, 12299 | 825930E0 and five more | - |
| Fable II | 0x01 | 10940 | 12121, 12187 | 822060A0 and five more | - |

This opens none of their draws yet: `d3d_draw_helpers.py` still refuses each for another unread field (Black Ops +12008
and +10528, Far Cry 3 +12264 and +10528; `command_end` in Black Ops, SvR 2009 and Far Cry 3's SetPredication). TDU stays
declined.

## The titles' functions

`tools/d3d_draw_helpers.py` takes a function only when all of its instructions are those of a listed shape, and gives the
helpers and the primitive table a port sets. `make_room` and the others need no hand-filled table.

| title | DrawIndexedVertices | DrawVertices | SetPredication |
|---|---|---|---|
| Crackdown | 826B9FF8 | 826B9C08 | 826BD300 |
| Forza Motorsport 2 | 827317A0 | 827313B0 | 827321E0 |
| Simpsons | 8244D360 | 8244CF78 | 82467450 |
| GTA IV | 829CCEF8 | 829CCB10 | 829CD350 |
| Burnout Paradise (default) | 825BC040 | 825BBC58 | 825C3860 |
| Burnout Paradise (update) | 8868C490 | 8868C0A8 | 88691BD0 |
| Split/Second | 888E4E08 | 888E4A18 | 888D7510, 980591F8 (skipper) |
| Mirror's Edge | **not usable** | 82805338 | 8280C280 |
| Sonic | - | - | 82558E00 |

Mirror's Edge's 82805728 never reads r5 and writes 0 to register 0x2102, where the native writes r5. The finder refuses
any DrawIndexedVertices whose first use of r5 is a write; row in docs/NATIVES_TRACKING.md.

## Tests

- `host_d3d_own_draw_tests` (a test a title): the functions above on the title's layout, the helpers replaced by one
  stand-in on both sides; 20000 calls as PM4 and 20000 as records, 2000 with the bit set, the controls. `--bench`.
- `host_d3d_layout_tests`, TestQueryBit: the bit at 1 and at 2, set, 0 and unread; the Begin draws still decline.
- `tools/test_d3d_draw_helpers.py`.

## Results

On this change (`own_draw.txt`): 25 functions in eight titles, 20,000 calls as PM4 and 20,000 as records each, all taken,
0 different; with the variant's bit set every draw declines and writes nothing; the other bit in its place is seen.

On main 492bc261's `d3d_draw.h`, the rest of this change kept (`on_main.txt`):

- Simpsons and GTA IV: DrawVertices, DrawIndexedVertices and SetPredication decline 20,000 of 20,000 calls, PM4 and
  records. The test reports a declined call as different; none was taken.
- Crackdown and Forza Motorsport 2: DrawVertices is taken, 20,000 and 20,000 calls, 0 different. The run then stops on an
  access violation in the control that marks `tiling_flags` unread: main's gate does not check that field and reads
  outside the device. Their two other functions were not reached on main.

## FlushShaders

Simpsons 8245FA00 is not Crackdown's 826C6C48: see 2026-12-26-flush-shaders-forms. The draws only call the title's own
flush, so they do not wait for it.
