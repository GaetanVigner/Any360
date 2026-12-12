# present-mode: kept on its branch, not landed (2026-12-12)

Branch `present-mode`, commit 818a9e1a: "presents across adapters do not wait for the display without vsync". On an
adapter other than the display's (DXGI's output LUID against the Vulkan device's), presents without vsync take
IMMEDIATE or MAILBOX; on the display's own adapter FIFO stays.

## Why it was dropped

There are no numbers that show the problem it fixes. The slow FIFO present across adapters was only seen with
the displays asleep. It was never reproduced or measured with a display awake, so there is no before figure.

| Measurement | Result |
|---|---|
| Test Drive Unlimited menus, Radeon iGPU, window shown, with the change | 90-95 FPS, image right |
| The same without the change (FIFO), display awake | never measured |
| Suite (layer\sys\test.ps1) at 818a9e1a | 45 of 45 programs, 0 failing checks |

A change of present mode with no measured gain was not landed. It also departs from main's FIFO-by-default rule
(docs/GFX.md, "A black window: FIFO by default"): that rule was set because a window that D3D12 has presented to
shows nothing from a MAILBOX or IMMEDIATE Vulkan swapchain on NVIDIA. The cross-adapter case on the Radeon was
not checked against that cause.

## To take it up again

Measure TDU or Crackdown on the Radeon with the window shown and the display awake, FIFO against this change,
with average, median and 1%/10% lows. If FIFO costs frames there, the lasting fix is the one written up in the commit:
a swapchain window of our own that D3D12 never presented to. That would let MAILBOX come back on every adapter.
