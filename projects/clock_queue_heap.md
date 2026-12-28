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
6. **Done.** The coscheduled-clock delta lists are heaps; see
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

Status: done (`src/simevents/coschedule.{c,h}`).

`sim_clock_coschedule_tmr(uptr, tmr, ticks)` lets a device wait for a number of
ticks of clock `tmr` instead of instructions or host microseconds. A
coscheduled UNIT is just another UNIT event, but it was kept in the
representation this plan removed from the instruction queue: a per-clock delta
list (`rtc->clock_cosched_queue`) linked through `UNIT::next` and ended by
`QUEUE_LIST_END`, with `UNIT::time` reused as the delta, `cosched_interval` as
a hand-resynced countdown, and `UNIT::cancel` bound to a trampoline so that
`sim_cancel` could find the entry.

Each clock now owns a `SIM_COSCHED` (`coschedule.h`): a min-heap keyed by the
absolute tick at which each UNIT falls due, with the usual first-in-first-out
tiebreak. The queue counts ticks itself. `sim_timer_tick_svc` runs the clock's
action, calls `sim_cosched_advance`, and takes everything now due with
`sim_cosched_take_due`. The module touches no UNIT field, so `UNIT::next`,
`UNIT::time` and `UNIT::cancel` are no longer used for coscheduling, and the
sentinel, `cosched_interval` and the trampoline are gone. `QUEUE_LIST_END` is
deleted from `sim_defs.h`.

- **Same behavior.** A UNIT queued for `ticks` of 0 or 1 falls due on the next
  tick, for 2 on the tick after, and so on, exactly as before. (The old
  comment said "1 means the second tick"; the countdown actually reached zero
  on the first. Tests now pin it.) A UNIT queued from inside the clock's own
  action, before the advance, counts that tick as its first.
- **Batch dispatch.** The due UNITs are all taken before any runs, because
  running one may coschedule it again with no delay, and it must then wait for
  the next tick. If a dispatched UNIT fails, the ones not yet run go back on
  the queue, due next tick. The old code left them half-linked.
- **Lookup.** `sim_is_active` and `sim_cancel` ask `sim_timer_is_coscheduled`
  and `sim_timer_coschedule_cancel`, which look at each clock's heap (a null
  check apiece when it is empty) instead of reading `UNIT::next`. A UNIT that
  has its own `cancel` hook (disk, tape) is no longer clobbered by being
  coscheduled.
- **Migration.** Clock stop, clock change and clock deregistration share one
  helper, `cosched_migrate`.
- **`UNIT::next` removed.** Nothing in the event system linked through it any
  more, and no simulator used it (every `->next` and `.next` in the tree
  belongs to some other struct). It was the first field, so `UDATA` lost its
  leading `NULL`; every UNIT in the tree is initialized through `UDATA` or by
  name, so no initializer needed changing. The layout of every field moved by
  one pointer, which is harmless because each simulator compiles its own
  core library (`projects/unit_layout_dependency.md`).

Two old defects came out of the rewrite and are listed here because they
changed:

- `sim_show_clock_queues` printed each entry's predecessor's wait, so the head
  always read "on next tick". It now prints the entry's own ticks left.
- `sim_stop_timer_services` started its running total at the head's countdown
  and then added the head's delta (which is the same number), so every UNIT
  migrated at a stop got its remaining time counted twice. It now uses each
  UNIT's own ticks left.

Fixed after the rewrite: `sim_activate_time` and `sim_activate_time_usecs`
reported a UNIT with N > 0 ticks left as firing one tick later than it does,
because they counted the coming tick twice. Both now use
`cosched_activate_time`. The guest could see it: VAX `icr_rd` interpolates
its 10 ms period (coscheduled for 1 tick) from the time left, and an
over-reported time left made ICR read as already at overflow. The same
misreading put `sim_timer_activate_after`'s long delays one tick before the
calibration they were meant to follow (`ticks_til_calib - 1`), so they fired
one tick early. They now wait `ticks_til_calib` ticks.

## 64-bit time base

Status: done.

The unit event queue kept time in `double`: `burst_end`, `burst_start`, each
`SIM_UNIT_EVENT::due_time`, and `sim_gtime()` itself. A double holds whole
numbers exactly only up to 2^53 instructions. That is about 104 days of
simulated time at 1 GIPS, or under three years at 100 MIPS. Past that point
`sim_gtime()` stopped counting by ones, two events one instruction apart could
get the same key (their order then fell to the first-in-first-out tiebreak),
and `sim_eventq_set_time` rounded again when it shifted the keys.

### What changed

- **One integer key.** `SIM_UNIT_EVENT::due_time` and `due_gtime` are
  `int64_t`. All three heaps that use the struct now compare exact integers:
  the instruction queue counts instructions, the coschedule queues count
  ticks, and the wallclock queue counts host nanoseconds
  (`sim_timenow_nsec()`, CLOCK_REALTIME, good until 2262). The heap code
  itself did not change.
- **The base clock** (`burst_end`, `burst_start`, `sim_eventq_time()`) is an
  `int64_t` instruction count. It is signed, not unsigned, on purpose: 2^63
  instructions is some 290 years at 1 GIPS, differences need no casts, and
  converting a signed 64-bit integer to double is one instruction on x86-64
  (the unsigned conversion is a branchy sequence without AVX-512).
  `burst_arm` also clamps a countdown to `INT32_MAX`, which no queued event
  can exceed, rather than relying on it.
- **Readers.** `sim_gtime64()` returns the exact count. `sim_gtime()` stays,
  as `(double)sim_gtime64()`, for its roughly 40 callers (the
  `fmod(sim_gtime() / x, ...)` rotational-position macros, the throttle, idle,
  expect and the debug prefix). `sim_grtime()` stays 32 bits: the low half of
  the count plus `rtime_offset`, so its callers and the not-before
  comparisons are unchanged. `sim_eventq_remaining` reports an `int64_t`.
- **Save/restore.** The time line is written as an exact integer
  (`PRId64`). Old files wrote `"%.0f"`, which is the same text for any time a
  double held exactly, so old files still load; `parse_saved_time` reads an
  integer and falls back to a double for anything else. The rtime stays 32
  bits. Very old (pre-V3.2) files store a binary double, which is converted.

Tests: `test_scp_events.c` (time counts by ones past 2^53 and events one
apart keep their order), `test_minheap.c` (keys one apart past 2^53 pop in
order), `test_wallclock.c` (due times in nanoseconds), and the save/restore
round trip in `test_sim_disk.c` (a time past 2^53 survives exactly).

### The timer's own instruction times

`src/runtime/sim_timer.c` kept four instruction times as doubles:
`rtc->gtime`, `sim_idle_end_time`, `sim_throt_inst_start` and
`sim_timer_stop_time`, and `vax_icr.c` kept `tmr_sched_gtime`. They are now
`int64_t` and read `sim_gtime64()`. Differences are taken as integers and
only then converted where a rate is computed.

Two things came out of it:

- `sim_idle_cyc_sleep` divided by `delta_rtime / sim_idle_rate_ms`, which is
  0 when less than one host sleep interval passed between calibrations. As a
  double that gave infinity, converted to `uint32_t` (undefined); as an
  integer it would trap, so the division is now skipped then.
- `SET CLOCK STOP=n` queued the stop unit for `(int32_t)(stop - now)`, which
  is undefined once the stop time is more than 2^31 instructions away. The
  stop unit now waits at most `INT32_MAX` instructions at a time and queues
  itself again until the time comes. The value was also read with
  `get_uint`, whose `t_value` is 32 bits in most simulators and whose digit
  loop (`strtotv`) wraps on overflow, so a large stop time silently became a
  different one. It is now parsed as an `int64_t` and an overflow is an
  error. `strtotv` still wraps for every other caller; see "Risks and open
  items".

The many other consumers of `sim_gtime()` (the terminal multiplexer and
console pacing times, expect, breakpoints and the debug prefix in `src/`, and
the simulators) still store doubles. Some of those are saved as registers, so
changing them changes save files; they belong with the `sim_gtime()` rename.

### Related fixes

Two earlier items touched the same functions and are done: the
`sim_activate_time*` off-by-one for coscheduled UNITs, and splitting
`sim_timer_activate_after` (`projects/sim_burst_api.md`). `sim_rtcn_calb`
formed its delay products (`currd * ticksper`, `based * ticksper`,
`10 * currd`) in `int32_t`, which overflows once the calibrated rate passes
about 2 GIPS. They are now formed in 64 bits and saturated by `calb_delay`.

## Risks and open items

- **Hot path.** `sim_interval` is still the only thing the CPU touches per
  instruction. Activation is O(log n) and cancellation O(n) in the number of
  queued events (a linear find, as the list had). The suite's wall time did
  not change, but no device-heavy benchmark has been run; do that before
  step 4 relies on cheap cancels.
- **Key precision.** Keys and the base clock are exact `int64_t` counts (see
  "64-bit time base" above). `sim_gtime()` is a double view of them, exact up
  to 2^53 instructions.
- **Delays are 32-bit.** `sim_interval` is `int32_t`, so no event is more than
  `INT_MAX` instructions ahead of "now"; `burst_arm()` relies on that when it
  converts a due time back to a countdown. The activation API still takes raw
  `int32` delays. A named non-negative delay type (the audit an earlier plan,
  `EVENT_QUEUE_DELAY_TYPES.md`, proposed; removed because the overdue deltas
  it separated no longer exist) remains an option, but is a call-site
  migration across the simulators, not a queue change.
- **Save/restore.** The saved time is `sim_gtime64()`, an exact integer. Restoring sets time with
  `sim_eventq_set_time`, which shifts any queued events with it so they keep
  their distance from the present.
- **`UNIT::time` of a queued UNIT** is now only the delay it was queued with,
  kept for display and for tests; it is no longer the distance to the
  previous event. Nothing in the tree reads it as such.
- **Queued marker.** A UNIT on the instruction queue has `UNIT::event_queued` set. A heap slot was rejected for this: a slot changes whenever the heap reorders, so it would have to be maintained on every swap. A bit of `dynflags` was tried and rejected too: devices keep their own state there, and `sel32_mt.c` writes `MT_DENS_6250 << UNIT_S_DF_TAPE` (the *size* of the density field, 3, used as a shift where `UNIT_V_DF_TAPE`, 10, was meant), which sets bit 5 of `dynflags` and made every SEL32 tape unit look queued. `UNIT::next` is gone.
- **`strtotv` wraps.** `strtotv` (`scp.c`) accumulates digits in a `t_value`
  without an overflow check, so `get_uint` and every command that takes a
  number accept a value too large for the word and use what is left after
  it wraps. It should report the overflow (and `get_uint` reject it). Not a
  timer problem, but found here.
- **Determinism.** The heap must never make instruction-timed events depend
  on host time. Host-time events stay in the wallclock heap, and only the
  poll UNIT crosses over (see `sim_wallclock_min_usec`).
