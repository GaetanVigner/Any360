# fix-tile-crash (dropped, archived for later)

Uncommitted diagnostic from worktree any360-ring-limits (branch fix-tile-crash, base 73285784, snapshot ref
snapshot/1214-1905/fix-tile-crash): CheckTileListWalk() walks the D3D tile list where the tile ops take it
(op 0x8B, Resources without flush) and logs once when it is broken, behind any360_d3d_check_tile_lists.

Why dropped: diagnostic only, never built, run or benched; no crash reproduction attached. No bench numbers exist.
Archived under the freeze (2026-12-14) so nothing is lost.
