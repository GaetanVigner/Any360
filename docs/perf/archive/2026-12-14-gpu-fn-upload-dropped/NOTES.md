# gpu-fn-upload (dropped)

Counters for the guest memory pages walk before each batch's upload (`upload_regions_` into the batch's staging):
batches, ranges, regions, pages walked and copied, write-watch calls and their time, printed by the bench.

Dropped, not landed: the cost they were meant to split is small in every bench scene. With the upload timers of
gfx-index-timing (bench v2, 3000 frames a scene, lane A, NVIDIA, --scale 2): pages 0.007-0.024 ms a frame; staging
0 bytes in every scene except exports-stream (91997 bytes, 0.008 ms a frame). Row #9 (guest memory uploads) went to
the texture cache's session, which writes its limit proof from those timers; the finer counters were not needed.

The first commit here is the early form of gfx-index-timing's index conversion and upload timers (landed through
that branch); the second is the pages-walk counters, on top of it. Not built or tested on this base.
