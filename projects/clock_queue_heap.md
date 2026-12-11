# Replace `sim_clock_queue` with a min-heap

Status: proposed. Nothing here has been started. It is the prerequisite for
step 2 of `projects/sim_burst_api.md` (move clock-queue head tracking behind
an API), and it is the natural place to unify the instruction-count queue,
the wallclock queue (`src/simevents/`) and the asynchronous I/O queue.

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

1. **Characterization tests first** (see `projects/TESTING.md`): FIFO order
   of equal-time events, activate/cancel/`sim_activate_time` results,
   `sim_gtime()` accounting across `update_sim_time()`, `sim_process_event`
   catch-up including the empty-queue-during-catch-up case, `sim_idle()`,
   save/restore, and the queue display. Pin current behaviour.
2. **Done.** The instruction-time heap runs beside the list as a checking
   aid (`src/simevents/event_shadow.c`; set `ZIMH_EVENT_SHADOW=1` in the
   environment). Membership and count must always agree, and the full suite
   (239 tests) passes with it on, so every path that queues or dequeues a
   UNIT is hooked. Order may legitimately differ; see "What the shadow
   found" below.
3. Switch `scp.c`/`sim_timer.c` to the heap; delete the list, the sentinel
   comparisons and the two simulator walkers.
4. Add the unit-to-slot index and make cancel O(log n).
5. Fold AIO events in; remove `a_next` for timers (already) and for AIO.

## What the shadow found

The list's idea of time is not absolute time. Its `sim_vm_time` (and so
`sim_gtime()`) drifts from the count of instructions actually executed, in
two ways, and events a few instructions apart can fall in a different order
than an absolute-keyed queue would give them:

1. **Late checks lose time.** `sim_process_event` rewinds `sim_vm_time` to
   when the first overdue event was due and advances it again only as far as
   the events it fires. The lateness it does not recover is gone from
   `sim_gtime()` for good. Over a 91-million-instruction VAX run this
   amounted to about 144,000 instructions (0.16%).
2. **Forced checks skip time.** `sim_interval = 0` (AltairZ80, HP2100,
   HP3000, 3B2 and others) makes the head fire early and moves `sim_vm_time`
   forward by the time it skipped, while every other event keeps its distance
   from the head and so becomes later in absolute terms. In a 3B2 run events
   queued from the start sat about 2,000 instructions later than their
   absolute time, those queued recently about 100 later.

Both are visible to the shadow because the heap holds absolute times. The
shadow shifts its keys when a late check rewinds or advances `sim_vm_time`,
which removes (1) from the comparison, but cannot model (2) without knowing
which `sim_interval` writes were forced, so it reports reorders instead of
failing. Moving to absolute keys makes `sim_gtime()` exact and a forced check
mean "run whatever is due now", not "fire the head even if it is not due".
Decide that deliberately: it is the semantic core of the burst API's
`sim_burst_expire()`.

## Risks

- **Hot path.** `sim_interval` is read every instruction. Only the head's
  due time feeds it, and it is recomputed only when the head changes, so the
  per-instruction cost does not change. Measure activate/cancel throughput on
  a device-heavy workload (disk I/O) before step 3 lands.
- **`sim_gtime()` precision.** Absolute `double` keys lose integer precision
  above 2^53 instructions (about 10^15; days of simulated time at 100 MIPS).
  Either keep a 64-bit integer instruction count as the key, or rebase keys
  periodically. Decide before step 2.
- **Catch-up semantics differ.** Characterized in
  `tests/unit/src/core/test_scp_events.c`: when a check is late, the list
  fires the events that were due but then reschedules the next one a full
  delta after the previous event, so the remaining lateness is *not*
  recovered (events due at 10/20/30, checked after 30 instructions: two fire,
  the third waits 10 more). With absolute keys the third fires immediately.
  That is more accurate, but it is a visible change in guest timing, so
  decide deliberately (and watch the 3B2 and PDP-9 diagnostics) rather than
  inherit it.
- **Save/restore and `SHOW QUEUE`** format the relative `time` today. Output
  must stay compatible, so derive the delta when printing.
- **Determinism.** The heap must never make instruction-timed events depend
  on host time. Host-time events stay in the wallclock heap, and only the
  poll UNIT crosses over (see `sim_wallclock_min_usec`).
