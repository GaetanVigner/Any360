# Deferred guest writes in order (2026-12-17)

What the GPU writes into guest memory after a batch (fences, MEM_WRITE, interrupts: WhenDone actions) ran on whichever
thread made it due: the completion thread for a finished batch, the submission or completion thread for a batch
released early (fences_when_captured: it reads no guest memory once staged), and the recording thread at once when
the last batch was done or released. Each took its list under the lock and ran it outside. A fence of a released batch
still running on the completion thread was overtaken by the next fence, run at once on the recording thread: the older
value landed last. A title polling that word for the newer value waited for ever.

Seen in a title: Split/Second froze 45-127 s into its race replay, every series (also 0.1.808: since c104b795,
2026-11-03). At the freeze, the word the title waited on held 0x7F117A00 though the command processor had executed
0x7F118000 last; a trace of each write's sequence showed older writes landing after newer ones, on the submission
thread. With released fences off the title ran (0 of 5 frozen).

Fix: every action that becomes due is queued under the lock as it is taken; one thread at a time runs the queue, in
order, outside the lock (the others return, or the completion thread waits for its own before the batch is done).
Also: a batch handed to the submission thread was still seen done from its last use until listed, so whether it was
released depended on timing; it is reset before the hand-off. RendererStats::batches_released counts releases.

Proof (gfx_render_tests, 3 runs each; `proof.ps1`): a batch held in flight 300 ms ahead of a released one; the
released batch's action blocks on the completion thread while the test asks for a second. Old ordering code: order 2
then 1, 1 failing check in 3 of 3; fix: 1 then 2, 0 in 3 of 3. Fast suite NVIDIA + Radeon green (1367 lines).
Title replays: `replays.txt`.

Follow-up: a graphics interrupt (RaiseInterrupt) may run the title's handler on the thread that runs the queue, as it
ran on these threads before; a handler that blocked would now also hold back the writes queued after it.
