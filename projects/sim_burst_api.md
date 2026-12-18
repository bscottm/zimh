# Replace `sim_interval` with an instruction-burst API

Status: the API and the conversion of the whole tree are **done** (see
"Implemented" below). The async cap and single-phase posting (the
"Async cap" section, staging step 3) are **done too**; see
"Asynchronous posts" in
`projects/clock_queue_heap.md`. The cap applies once a worker has posted
(not from the start), to keep simulators that never post at full speed.

## Implemented

`scp.h` has `sim_burst_consume/refund/expired/left/set` (inline over a
private count, `sim_burst_count_`) and, out of line, two replacements for
the old `sim_interval = 0`:

- `sim_event_execute_now()` fast-forwards to the earliest queued event and
  runs it at the next check; time moves to when it was due (a wait loop,
  a halt letting I/O finish).
- `sim_burst_expire()` ends the burst without moving time, so the next
  check runs what is already due (a stop request, a late check).

All ~30 `sim_interval = 0` sites were first mapped to
`sim_event_execute_now()`, which is the old behavior. The "stop soon" sites
have been reclassified, because they were never meant to move time:
`altairz80_sio.c` (a stop character) and SEL32's breakpoint exit now call
`sim_burst_expire()`, and HP2100 and HP3000 already did. `int_handler` in
`scp.c` (^C, SIGTERM, SIGHUP) now does `sim_burst_set(0)`: it runs in a
signal handler on POSIX and in the console thread on Windows, so it must not
take the queue lock that `sim_event_execute_now()` takes, and a plain store
is all it can do. Time moves to the end of the burst, which is harmless
since `sim_process_event` returns `SCPE_STOP` before it runs any event
(`test_interrupt_handler_ends_burst_and_stops`).

What is left are the wait loops and halts (I7000, VAX HALT, the Interdata
and PDP-1 I/O waits, LGP, the CIS instructions and others), where moving time
to the next event is the point. `linc_cpu.c` `cpu_do` sets the count to 1 so
a pause loop checks events each pass; that is a wait loop, so it was left
alone. The SAGE trace exit no longer exists. `sim_process_event` always
re-arms the burst when it finishes, which `sim_burst_expire()` relies on.

## Problem

`sim_interval` is a bare global `int32_t` with two jobs: it is the hot
loop's countdown, and it is the time remaining to the head of
`sim_clock_queue`. About 70 files read and write it directly (552 references),
using many idioms:

- consume: `sim_interval--`, `sim_interval = sim_interval - 1`, `-= 1`
- bulk consume: `sim_interval -= KBD_POLL_WAIT` (`m68ksim.c`)
- refund: `sim_interval = sim_interval + 1` (HP3000)
- force the event check: `sim_interval = 0` (AltairZ80, HP2100, HP3000)
- fused decrement and test: `if (sim_interval-- <= 0)` (3B2)
- read for time accounting (I7000, kx10, VAX)

Consequences:

1. **Nothing can bound the burst.** An event that must fire soon (a wallclock
   event, or an asynchronous I/O completion posted by another thread) can only
   be noticed when `sim_interval` expires. With an empty unit event queue that is
   `NOQUEUE_WAIT`, 1,000,000 instructions.
2. **Only 8 of ~60 simulators call `aio_check_event()`.** The rest rely on
   `sim_process_event` being reached, so asynchronous delivery latency is
   whatever `sim_interval` happens to be.
3. **It cannot be adjusted safely from outside.** Lowering `sim_interval`
   to bring an event forward breaks `update_sim_time()`, which derives
   elapsed instructions from `sim_interval` relative to
   `sim_clock_queue->time`.
4. **It is hard to test.** `test_sim_timer.c` has 24 direct pokes at the
   global.

## Proposal

Treat the value as a *burst*: the number of instructions to run before the
next event check. Hide it behind inline functions (no out-of-line call or
atomic in the hot path):

- `sim_burst_consume(n)`, `sim_burst_refund(n)`
- `sim_burst_expired()`: pure test, true when remaining is `<= 0`. It must be
  able to go negative: `sim_process_event` catches up on missed events.
- `sim_burst_remaining()`
- `sim_burst_expire()`: replaces `sim_interval = 0`

The burst becomes `min(time to unit-event-queue head, async cap)`. The time to
the unit-event-queue head (formerly `sim_clock_queue`, now
`sim_unit_eventq_head`) is tracked separately from the burst so that capped
sub-bursts do not corrupt `update_sim_time()`.

### Async cap

While asynchronous I/O is enabled, cap the burst at
`sim_asynch_inst_latency` (4 usec at the current instructions/second). This
replaces `aio_check_event()`, makes the 8-versus-60 inconsistency go away, and
bounds cross-thread delivery latency without atomics in the hot loop.
Measure first: at 100 MIPS the burst is about 400 instructions, so
`sim_process_event` would run that often.

### Lazy recompute

Convert wall-clock distances to instructions at each burst boundary rather
than eagerly whenever the execution rate changes. Rate recalibration is then
corrected within one burst.

## Staging

1. Add the API and convert all simulators mechanically with no behavior
   change. Defining `sim_interval()` as a function-like macro makes the
   compiler find every unconverted use. The common idioms can be scripted;
   I7000 (about 165 references) and kx10 (58) need hand review.
2. Move unit-event-queue head tracking behind the API. Do this *after*
   `projects/clock_queue_heap.md`: with absolute-keyed events the head's
   distance is derived rather than stored, which removes the `sim_interval`
   / `update_sim_time()` coupling this step would otherwise have to work
   around.
3. Add the async cap.
4. Optionally let `sim_wallclock_schedule` clamp the burst directly, which
   would make the poll UNIT in `wallclock.c` unnecessary.

Each step must be protected by tests before the change (see
`projects/TESTING.md`): characterization tests for `sim_process_event`
catch-up, `update_sim_time()` accounting, `sim_idle()`, and each idiom above.

## Risks

- Hot-path cost: the functions must be `static inline` over a plain
  `int32_t`.
- Time accounting is the real change in step 2; `sim_gtime()` correctness is
  what the tests must pin down.
- Large mechanical churn across simulators that are otherwise untouched.

## Related cleanups found while doing the wallclock work

- `sim_timer_inst_per_sec()` returns 0 before any clock is calibrated. Callers
  such as the wallclock poll then compute a zero-instruction delay and rearm
  at the minimum of one instruction. Consider a documented fallback rate.
- `sim_idle_rate_ms` was a file-static in `sim_timer.c`; it is now exported
  from `sim_timer.h` but still a bare global. It should be exposed through
  an accessor or move with the timer state.
- `aio_set_interrupt_latency()` (`src/include/sim_aio.h`) sets the async burst
  cap and its math is unsafe: a negative `sim_asynch_latency` wraps in the
  `uintmax_t` product; the result is cast to `int32_t` unchecked, so a large
  one goes negative (and a non-positive cap means "no cap" in
  `event_queue.c`); a zero rate gives a cap of one instruction, which makes
  `sim_process_event` run after every instruction once a worker has posted;
  and its callers pass signed products (`tmr_poll*clk_tps` in ten VAX files,
  `rtc->currd * ticksper` in `sim_timer.c`) that overflow `int32_t` above
  about 2.1 GIPS. Plan: compute in `double`, clamp to a floor (more than 1)
  and `INT32_MAX`, take the rate from `sim_timer_inst_per_sec()` instead of
  a parameter, and check whether the VAX calls duplicate the one in
  `sim_timer.c` (two writers of one global). Extend `test_sim_aio.c` with a
  table of typical, zero-rate, huge-rate, negative and overflowing cases.
- `sim_timer_activate_after()` mixes unit-mapping, long-delay
  coscheduling, and queue placement in one 120-line function. It would be
  easier to test split into those three steps.
