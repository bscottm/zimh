# Replace `sim_clock_queue` with a min-heap

Status: steps 1-3 done (see Staging). It is the prerequisite for
step 2 of `projects/sim_burst_api.md` (move unit-event-queue head tracking
behind an API), and it is the natural place to unify the instruction-count
queue, the wallclock queue (`src/simevents/`) and the asynchronous I/O queue.

Naming: the queue this replaces was `sim_clock_queue`, which is now the
*unit event queue* (`sim_unit_eventq_head`, `sim_unit_eventq_units`, in
`src/simevents/sim_events.h`): it holds UNIT events keyed by instruction time.
"Clock" now means only the wallclock queue and the timers. The old name
appears below where it describes the old list.

## Problem

`sim_clock_queue` is a singly linked list threaded through `UNIT::next` and
ended by the `QUEUE_LIST_END` sentinel (a non-NULL pointer value, not NULL).
Each entry's `time` is the delta from the previous entry, and `sim_interval`
counts down the head's delta. That has costs:

1. **Every operation is a list walk.** `_sim_activate` (scp.c ~10168),
   `sim_cancel` (~10316), `sim_activate_time` (~10384/~10428), the
   queue display (~5470) and `sim_process_event` all scan from the head.
2. **Relative keys are fragile.** Insertion and cancellation must fix up the
   successor's delta, and `update_sim_time()` (~10463) rewrites
   `sim_clock_queue->time` from `sim_interval`. Lowering `sim_interval` from
   outside corrupts it (see `sim_burst_api.md`, problem 3).
3. **The sentinel leaks everywhere.** 48 references in `scp.c`, 41 in
   `sim_timer.c`, plus `sim_aio.c`, `sim_defs.h`, `scp.h`, and two
   simulators that walk the queue directly (`Ibm1130/ibm1130_cpu.c:485,563`,
   `VAX/vax_cpu.c:2693`). A forgotten comparison against `NULL` is a bug.
4. **Catch-up has a latent crash.** In `sim_process_event` (~10097-10099),
   when the queue empties during negative-`sim_interval` catch-up, the code
   still reads `sim_clock_queue->time`. This disappears once "queue empty"
   is a heap-size test.
5. **Three queues, three mechanisms.** The instruction queue is relative and
   a list, the wallclock queue is absolute and a heap, the AIO queue is a
   lock-free list through `a_next`.

## Proposal

Make the instruction-count queue an `SIM_EVENT_HEAP` (`simevents/minheap.c`)
keyed by *absolute instruction time* `due_gtime`, with the existing FIFO
tiebreak (`seq`).

- Delta-to-head is derived: `sim_interval = head.due_gtime - sim_gtime_now`.
  Nothing is stored relative, so insertion and cancellation never repair a
  neighbour's delta.
- Order is a correctness property: events with equal due time must fire in
  activation order. The heap already guarantees this through `seq`; the new
  queue's tests must pin it.
- `sim_process_event` becomes "pop while `head.due_gtime <= now`". "Queue
  empty" is `sim_event_count(h) == 0`, and `QUEUE_LIST_END` is removed from
  the public headers.
- `UNIT::next` stops being the queue link. "Is this UNIT queued" needs its own
  answer: either a small per-UNIT slot index (kept up to date by the heap on
  every swap) or a flag. The slot index also makes cancel O(log n).
- Direct walkers (`ibm1130_cpu.c`, `vax_cpu.c`, the queue display) switch to
  an iteration/peek API: `sim_event_peek()`, `sim_event_sorted()`.

### One heap, two clocks

The wallclock queue keys on host time and the instruction queue on
instruction time, so they stay two heaps with one implementation and one
element type. The poll UNIT in `wallclock.c` is the bridge until the burst
API lets `sim_wallclock_schedule` clamp the burst directly (burst step 4).

### Asynchronous I/O

The AIO queue is relative-timed today. Fold it in by converting its delays
to `due_gtime` at post time, as the wallclock queue already does. Cross-thread
posting keeps its lock-free hand-off; the main thread moves posted events into
the heap at `sim_process_event` / `aio_check_event`. That is the point where
`a_next` and the `a_is_queued` machinery can finally go.

## Staging

1. **Done.** Characterization tests first (see `projects/TESTING.md`):
   `tests/unit/src/core/test_scp_events.c`.
2. **Done, then removed.** A shadow heap ran beside the list and checked that
   both held the same UNITs after every operation. The full suite passed
   with it, which confirmed every path that queues or dequeues a UNIT was
   covered. It was deleted once the list was gone; it is in git history
   (`SCP: Add a shadow heap that checks the event queue`).
3. **Done.** `sim_clock_queue` is replaced by a heap keyed on absolute
   instruction time, the unit event queue (`src/simevents/event_queue.c`). Time is derived, not
   stored: `sim_gtime() = burst_end - sim_interval`, where `burst_end` is the
   time at which `sim_interval` reaches zero (the earliest event's due time,
   or an idle burst ahead when the queue is empty). `update_sim_time()`,
   `sim_vm_time`, `noqueue_time`, the sentinel and the two simulators' list
   walks are gone. See "Exact time" below for what changed for guests.
4. **Done.** `UNIT::a_next`, `a_is_queued`, `a_event_time`, `a_activate_call`,
   `sim_asynch_queue` and the lock-free two-phase stack are gone; see
   "Asynchronous posts" below.
5. Make cancel O(log n) if profiling asks for it.
6. **Planned.** Replace the coscheduled-clock delta lists with heaps; see
   "Coscheduled clock queues" below.

## Exact time

The list kept times as deltas, and its idea of "now" drifted from the count of
instructions actually executed. Both problems exist only because the head's
delta stood in for the present:

1. **A late check lost the lateness it did not recover.** When
   `sim_interval` had gone negative, `sim_process_event` rewound time to when
   the first overdue event was due and advanced it again only as far as the
   events it fired. The rest never came back into `sim_gtime()`. Events due
   exactly "now" were not fired in the same pass either: three events due at
   10/20/30, checked after 30 instructions, fired two and made the third wait
   10 more.
2. **`sim_stop_timer_services` forgot negative intervals** by setting
   `sim_interval = 0`, also losing time.

With absolute keys, time counts every instruction. A late check fires every
event that is due, in due order, in one pass; `sim_gtime()` is exact; and
`sim_activate_time` of an overdue event is "due now" (1).

What did not change: a forced check (`sim_interval = 0`, used by VAX HALT,
AltairZ80, HP2100, HP3000, 3B2 and others) still runs the earliest event even
though it is not yet due, and time then moves to when it was due. That is
inherent in using `sim_interval` as both the countdown and the signal; making
a forced check mean "run what is due" is what the burst API's
`sim_burst_expire()` should define (`projects/sim_burst_api.md`).

### Assessment

The full suite passes: 239 of 239, including the 3B2 and PDP-9 timing
diagnostics and every VAX model. These are the tests that failed when
host-time events were allowed to drive 10-60 Hz device clocks, so they are
a good detector of timing changes in guests; exact time did not disturb them.
Suite wall time was unchanged (225 s against 235 s).

A statement in an earlier version of this document, that forced checks make
the list's time drift, was wrong. A forced check claims the skipped
instructions as executed and the list stays consistent with that. Only the
late-check loss above was real.


## Asynchronous posts

A thread other than the simulator's (a network reader, a disk worker) posts a
UNIT with `sim_aio_post()`. The UNIT goes **directly into the event queue**, in
one step, under the queue's mutex. There is no second phase, no post FIFO, no
per-instruction `aio_check_event()` and no `sim_asynch_check`.

- **Locking.** `aio_init` enables locking in `event_queue.c`; every access to
  the heap then holds one mutex. Measured: `sim_process_event` with nothing
  due 19 ns unlocked, 51 ns locked; activate plus cancel 92 ns, 175 ns.
- **Time.** A worker cannot read the burst count, so it places the event
  relative to the time the current burst *began* (`burst_start`), shortened by
  half the interrupt latency as the two-phase code did. Not-before posts use
  the same base and are exact.
- **Noticing it.** A worker cannot shorten the burst either. Instead, once a
  worker has posted (and while `sim_asynch_enabled`), every burst is capped at
  `sim_asynch_inst_latency` (4 usec of instructions), so a post waits at most
  one capped burst. Before the first post bursts are not capped, so a
  simulator that never uses asynchronous I/O pays nothing; only the first post
  can wait longer. Capped cost: about 51 ns per 4 usec, 1.3 percent.
- **Idle.** If the simulator is sleeping in `sim_idle`, the post signals it;
  on waking it ends its burst (`sim_burst_expire`) so the queue is looked at
  at once.
- **Completion checks.** The disk and tape layers need their completion
  callback (`UNIT::a_check_completion`) run on the simulator's thread. A posted
  event is marked (`SIM_UNIT_EVENT::posted`); when it falls due the check runs
  before the action, and if the check queued the UNIT again (as the disk
  callbacks do, with `sim_activate_notbefore`) the action is skipped. This runs
  the callback when the event falls due, `asynch_io_latency` later than the
  two-phase code did.
- **Plain posts** are ignored if the UNIT is already queued; absolute and
  not-before posts replace the queued event.

## Coscheduled clock queues

Status: planned, not started.

`sim_clock_coschedule_tmr(uptr, tmr, ticks)` (`src/runtime/sim_timer.c`)
lets a device ask for "N ticks of clock `tmr` from now" instead of an
instruction or microsecond delay. A coscheduled UNIT is just another UNIT
event, but it is kept in the old representation this plan removed from the
unit event queue:

- a per-clock singly linked delta list, `rtc->clock_cosched_queue`, linked
  through `UNIT::next` and ended by `QUEUE_LIST_END` (the last user of the
  sentinel: `sim_defs.h`, 27 uses in `sim_timer.c`, 4 in `test_sim_timer.c`);
- `UNIT::time` reused as the delta to the previous entry, and
  `rtc->cosched_interval` as a running countdown of the head's delta, resynced
  by hand (`clock_cosched_queue->time = rtc->cosched_interval`);
- `UNIT::cancel = &_sim_coschedule_cancel`, a trampoline so that
  `sim_cancel` can find and unlink the entry;
- readers (`sim_activate_time`, `sim_activate_time_usecs`) that walk the list
  and sum deltas, and four migration paths (clock stop, recalibration,
  `sim_timer_activate_after`) that splice the list back into the main queue.

It has the same defects as the old instruction queue: every operation is a
walk, deltas must be repaired on insert and cancel, and "N ticks" has no fixed
reference. `ticks = 1` called from inside a tick means the next tick, but
called from a guest `MTPR` (as `vax_icr.c` `tmr_sched` does) it means the
second tick, so the first firing can be up to a tick late.

### Proposal

- Each clock owns a `SIM_EVENT_HEAP` of UNITs keyed by absolute tick number
  (`due_tick`, a `double` like the other keys) with the usual `seq` FIFO
  tiebreak. Equal-tick units fire in coschedule order, as they do today.
- Define "N ticks" against the tick edge that most recently happened:
  `due_tick = ticks_elapsed + 1 + N`, where `N = 0` is the next edge. The
  meaning no longer depends on when in the tick interval the call is made.
  This is a deliberate, documented behavior change for out-of-tick callers; the
  callers that use `0` or call from tick service see none.
- `sim_timer_tick_svc` pops every entry with `due_tick <= now` and activates
  it, instead of decrementing `cosched_interval` and walking deltas. Units
  with `usecs_remaining` still go back through `sim_timer_activate_after`.
- Cancel and the "is it coscheduled" test use the heap, so
  `_sim_coschedule_cancel`, `UNIT::cancel` as a coschedule marker,
  `cosched_interval`, `clock_cosched_queue`, the sentinel, and the use of
  `UNIT::next` and `UNIT::time` as list state all go. The heap needs a
  membership test (a linear find is fine for the handful of coscheduled units;
  an `event_queued`-style marker is the alternative, see "Queued marker").
- `sim_activate_time*` become a lookup: `(due_tick - now)` ticks plus the time
  to the next edge. The migration paths become "drain the heap into the main
  queue", one loop instead of four splices.
- With the last user gone, `QUEUE_LIST_END` is deleted from `sim_defs.h`, and
  `UNIT::next` can be removed once nothing else links through it (check the
  simulators: `grep -w next` over UNIT users, not just `sim_timer.c`).

### Module

The coschedule queue moves out of `sim_timer.c` into
`src/simevents/coschedule.{c,h}`, beside `event_queue.c` and `wallclock.c`.
The module owns the per-clock heap, the `due_tick` arithmetic, cancel,
membership, the time-to-fire lookup and the drain. It knows nothing about
`RTC` or host time: `sim_timer.c` passes in the tick number and receives the
due units, and keeps `sim_clock_coschedule*` as thin wrappers so the callers
do not change. That also makes the queue unit-testable on its own, with the
`sim_timer.c` tests reduced to the clock-facing behavior.

### Scope and staging

The state is private to `sim_timer.c` (64 references), `sim_timer.h` /
`sim_timer_internal.h` (7) and `test_sim_timer.c` (29). The public entry
points keep their signatures, so the ~21 simulator and `sim_tmxr` callers do
not change. `test_vax_icr.c` (3) pins the 10 ms coschedule case.

1. Extend `test_sim_timer.c` first so it pins today's observable behavior:
   ordering of equal ticks, cancel from the middle, `sim_activate_time*`
   values, a migration on clock stop and on recalibration, `usecs_remaining`
   re-entry. Add the "N ticks from a mid-interval call" case with today's
   result so the change shows up as a deliberate diff.
2. Add `src/simevents/coschedule.{c,h}` and swap the representation behind
   the same functions, with its own tests in the existing simevents harness. Tests unchanged except
   the deliberate mid-interval case.
3. Delete the sentinel, `cosched_interval`, the trampoline and the dead
   `UNIT` field uses.

The full suite and the ITS bake test are the check for the behavior change,
since the simulators that coschedule (3B2, B5500, PDP-10, PDP-11, SEL32, VAX
ICR) are the ones exposed to it.

## Risks and open items

- **Hot path.** `sim_interval` is still the only thing the CPU touches per
  instruction. Activation is O(log n) and cancellation O(n) in the number of
  queued events (a linear find, as the list had). The suite's wall time did
  not change, but no device-heavy benchmark has been run; do that before
  step 4 relies on cheap cancels.
- **Key precision.** Keys and `sim_gtime()` are `double`, which holds integer
  instruction counts exactly up to 2^53 (about 9 x 10^15; roughly three years
  of simulated time at 100 MIPS). The list's `sim_vm_time` had the same
  limit. A 64-bit integer key would remove it; the heap compares `double`
  today.
- **Delays are 32-bit.** `sim_interval` is `int32_t`, so no event is more than
  `INT_MAX` instructions ahead of "now"; `burst_arm()` relies on that when it
  converts a due time back to a countdown. The activation API still takes raw
  `int32` delays. A named non-negative delay type (the audit an earlier plan,
  `EVENT_QUEUE_DELAY_TYPES.md`, proposed; removed because the overdue deltas
  it separated no longer exist) remains an option, but is a call-site
  migration across the simulators, not a queue change.
- **Save/restore.** The saved time is `sim_gtime()`. Restoring sets time with
  `sim_eventq_set_time`, which shifts any queued events with it so they keep
  their distance from the present.
- **`UNIT::time` of a queued UNIT** is now only the delay it was queued with,
  kept for display and for tests; it is no longer the distance to the
  previous event. Nothing in the tree reads it as such.
- **Queued marker.** A UNIT on the instruction queue has `UNIT::event_queued` set. A heap slot was rejected for this: a slot changes whenever the heap reorders, so it would have to be maintained on every swap. A bit of `dynflags` was tried and rejected too: devices keep their own state there, and `sel32_mt.c` writes `MT_DENS_6250 << UNIT_S_DF_TAPE` (the *size* of the density field, 3, used as a shift where `UNIT_V_DF_TAPE`, 10, was meant), which sets bit 5 of `dynflags` and made every SEL32 tape unit look queued. `UNIT::next` is now only the link of the coscheduled-clock lists.
- **Determinism.** The heap must never make instruction-timed events depend
  on host time. Host-time events stay in the wallclock heap, and only the
  poll UNIT crosses over (see `sim_wallclock_min_usec`).
