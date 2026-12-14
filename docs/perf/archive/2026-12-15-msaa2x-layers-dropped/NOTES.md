# msaa2x-layers: the 2x layer copy diagnostic (dropped, 2026-12-15)

Kept for reference; not on main. The work it measured landed as 0.1.814 (one-sample resolves of a 2x surface drawn as
views blit from that sample's layer; docs/perf/archive/2026-12-14-one-sample-resolves-from-layers).

## What it measures

Environment switches in the Vulkan renderer, read once:

- `ANY360_LOG_VIEW_COPIES=1`: one stderr line per CopyViews (`viewcopy load|back depth|colour fmt surf x prow`), per
  DropSamples site, and per surface drawn as rows while it has layers (`viewstale draw-as-rows`). This showed 90 of the
  193 copies back a race replay coming from one-sample resolves, and the depth reloads after the title's 1x passes.
- `ANY360_SKIP_VIEW_COPIES=all|depth|colour|loads|backs`: skips those copies (wrong frames) to get their upper-bound
  GPU cost. Results (ss_race scale 2): before the change NVIDIA 102.5 -> 84.6 ms, Radeon 989 -> 606 ms (all); after it
  NVIDIA 60.6 -> 50.0 (all), 53.0 (depth), 57.3 (colour), 51.7 (loads), 58.5 (backs); Radeon 822 -> 581, 637, 822,
  635, 784.

## Why it is not on main

Diagnostic only: the skip switch produces wrong frames and the logs cost a getenv on a hot path. The cherry-pick onto
0.1.814 drops the call-site line from the `viewcopy` log (it came from the WIP commit, superseded on main).

## Next step it points to

The remaining loads (mostly depth) are needed; each could drop from three passes (image to buffer, reorder, buffer to
image at scales above 1) to one. Parked by the 2026-12-14 freeze.
