# A critical section passes to the thread waiting for it

State: the whole suite passes on NVIDIA and Radeon, 0 validation messages (below). The bench of a free section and of a
queue has not run. **Nothing is proven in a game**: that Fable II's main thread waits this way in its slow launches is
read in its code; the port has not named the wait yet.

## The fault

`RtlEnterCriticalSection` tried once a yield and counted no waiter; `RtlLeaveCriticalSection` handed nothing over. A
thread that leaves a section and enters it again at once could keep it from the others.

## What changed

- Enter on a held section: spin count * 256 tries, then the lock count goes up and the thread waits, not alertable, on
  the event in the section's header. Leave sets that event while waiters are counted. The lock count does not go back to
  -1 on the way, so neither an Enter nor a TryEnter takes the section from the waiter it is meant for.
- The first waiter looks for its turn for a moment before it sleeps (`SetSectionSpin`, 5 us until the bench says
  better). It is counted by then.
- A section whose header is not of type 1 is made one by the first thread that has to wait (header byte 0), and a warning
  is written once a section: `critical section <address> waited for from <return address> has a header of type <n>, not
  1: taken as 1`. The first 64 sections; none for a section nobody waits for.

## What it rests on

Documented, for Windows of that time (not for the console):

- LockCount starts at -1 and counts the Enters less one, so owner and waiters together (Windows 2000 and XP):
  [Displaying a Critical Section](https://learn.microsoft.com/en-us/windows-hardware/drivers/debugger/displaying-a-critical-section).
- LockSemaphore is an auto-reset event. The last Leave lowers LockCount and, when it is still 0 or more, signals that
  event, which makes one waiter ready:
  [Break Free of Code Deadlocks in Critical Sections Under Windows](https://learn.microsoft.com/en-us/archive/msdn-magazine/2003/december/break-free-of-code-deadlocks-in-critical-sections-under-windows)
  (MSDN Magazine, December 2003; its editor calls these internals undocumented and open to change).
- On Windows Server 2003 and XP, waiters generally get the section in the order they came. From Server 2003 SP1 they do
  not:
  [Critical Section Objects](https://learn.microsoft.com/en-us/windows/win32/sync/critical-section-objects). Later Windows
  is therefore no argument for the hand-over: which of the two the console follows is assumed below.

Documented for the console: nothing found on the order or the hand-over. Microsoft's
[Lockless Programming Considerations](https://learn.microsoft.com/en-us/windows/win32/dxtecharts/lockless-programming)
gives only the cost of a section on it (about 345 cycles to acquire or release).

Read in a game:

- Fable II, sub_82B69098 waits for another thread to give up ownership: leave section 834A5CE0, enter it, look at the
  owner, yield with the section held, again. The thread that gives it up (sub_82A15538) has to enter that section twice
  first. Such a pair needs the section to reach the other thread between two rounds. A clue that the console hands it
  over, not a proof: a title can also get by on luck and timing.

Seen in runs (reported by the ports' sessions, logs not read again here):

- Fable II on the Radeon, render scale x2 and MSAA 4x (5 FPS, held by the card): the idle back-off slept through the
  whole game in all 10 launches, 0.3 to 3.4 s in 10, and none reached the slow state; the main thread had 3 waiting
  places at most, against 8 in the slow launches. The back-off alone is then not enough to bring that state on. It fits
  a wait that goes wrong at one of the other places, the section's among them, and does not single it out. Its limit:
  another load, the card saturated.

Supposed:

- The console's section works as the older Windows one: the count from -1, one waiter let in by an event that resets, no
  other thread in between. Ours to define as long as nothing establishes the console's.
- Spin count * 256 tries: the initializer keeps the spin count divided by 256 in header byte 1.
- The behaviour of the console's kernel for a header that is not of type 1 is not known to us. The choice is the safe
  one: the section always guards. A title that does this shows in the log.
- Waiters get the section in the order they were counted.

Public documentation or a title's code that establishes the console's behaviour replaces these.

## Tests

`sys_section_tests` holds the expected values written out. The comparison with another implementation
(`sys_runtime_tests`) stays as a check beside it, not as the reason for a value.

## Limits

- A thread that ends while it holds a section leaves it held.
- A lock count left at 0 with no owner waits for ever, before and after this change. No test covers it.
- No title was searched for sections it sets up itself, nor for other waits that yield with a section held.

## First form, rejected

b73db4df counted the waiter first and listed it on the event later, after its 5 us look. A Leave in between left the
event set for whoever came first, the thread that had just left included. `sys_section_tests` failed in 4 of 20 runs
(2026-12-25): the releaser of Fable II's pair was passed over in 2 to 4 rounds of a run. ad3feb80 called the first of
these failures an error of the test; that explanation was incomplete. Now `ObjectManager::WaitForSection` counts and
lists the waiter under the dispatcher's lock, and the look watches the waiter's own record, not the event.

Its cost, to be measured: every Enter that has to wait takes that lock and lists itself (an entry in `waiters_` and one
in `thread_waits_`), where the first form's look could end without either.

A whole suite could pass in spite of this fault: that test passed in 16 runs of 20.

### Results (2026-12-25, lot C, other programs running: counts and orders of magnitude, not a timed series)

The same test program linked with three versions of `threading.cpp`:

| | main | first form | now |
|---|---|---|---|
| `sys_section_tests`, runs failed | 1 of 1 | 3 of 3 | 0 of 5 |
| the waiter stopped while it is counted and looks | not counted | passed over, 3 of 3 | served, 5 of 5 |
| Fable II's pair in one run: 2, 4 and 16 processors, 2000 each at 5 us, 500 each at 0 and 100 us | waiter never counted | failed at the first pairs | 9000 of 9000 |
| `--pair 2000`, time until ownership is given up, 2 processors: median, 99%, worst | 213, 10567, 20602 us | 111, 459, 19022 us | 110, 312, 1138 us |
| the same, 4 processors | 202, 9205, 32611 us | 112, 306, 7019 us | 117, 603, 18638 us |
| the same, 16 processors | 252, 13075, 36483 us | 110, 336, 578 us | 117, 508, 26781 us |

- main fails its scenarios by construction, as it counts no waiter. `--pair` asks nothing of the lock count: there main
  always ends too, within 37 ms, never the 2 s limit. The pair alone does not reproduce a game that stays slow.
- The worst times of the new form are rounds before the releaser is counted (it has not run yet): `--pair` does not
  tell these from the others, the strict test does and finds no waiter passed over.
- `sys_runtime_tests`, `sys_object_tests`, `sys_adapter_tests` and `sys_event_release_tests` pass.

### The suite (2026-12-25, on 0.1.1399, NVIDIA and Radeon)

Every test passes, with 0 validation messages. It ran in three parts: the tests `test.ps1` runs by name; the 209 others
through CTest, `sys_section_tests` among them; then two of those again. `tools_native_catalogue_tests` had failed on a
catalogue main carried out of date (made again in 0.1.1401), `tools_d3d_layout_build_tests` on a shell without the
compiler's environment.

### Read, not run

- Nothing enters a section while it holds the dispatcher's lock: `RtlEnterCriticalSection` is called by the title's
  export alone, and no code of the title was seen to run under that lock.
- Supposed: a title that sets a section's event itself lets the next waiter in at once, even with the section held, as
  an event that resets does. The console's behaviour for it is not known.
- The event stays set when the waiter listed is suspended by the title: another thread may then take the section.
