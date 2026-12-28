# Timer Services

**Copyright Notice**

ZIMH source code and documentation are made available under
open-source licenses. The precise terms are available in the
repository license file:

[LICENSE.txt](../../LICENSE.txt)

# Table of Contents

- [Overview](#overview)
- [Simulation Time](#simulation-time)
- [Instruction-Based Events](#instruction-based-events)
- [Ticks and Calibrated Clocks](#ticks-and-calibrated-clocks)
- [Tick-Based Events (Coscheduling)](#tick-based-events-coscheduling)
- [Wall-Clock Events](#wall-clock-events)
- [Asking How Long Is Left](#asking-how-long-is-left)
- [Choosing a Service](#choosing-a-service)
- [Rules](#rules)
- [API Summary](#api-summary)
- [Where the Code Lives](#where-the-code-lives)

# Overview

A simulated device does its work in a `UNIT` service routine (the
`UNIT`'s `action`), and the timer services decide when that routine
runs. There are three ways to say “when”:

| service | the delay is counted in | typical use |
|---------|-------------------------|-------------|
| instruction-based | instructions (or cycles) of the simulated CPU | device latencies that software expects in CPU time: a disk seek, a character time, a DMA transfer |
| tick-based (coscheduling) | ticks of a calibrated simulated clock | polling for host input (consoles, terminal multiplexers, network) in step with the clock interrupt |
| wall-clock | microseconds of host time | anything a person or another program sees in real time: a real-time clock, a timeout, a repeat interval |

All three end the same way: the `UNIT` goes onto the instruction event
queue and its service routine runs from `sim_process_event()` in the
CPU loop. Only the way the waiting is counted differs.

# Simulation Time

Simulation time is the number of instructions (or cycles: whatever
`sim_vm_interval_units` names) the simulated CPU has executed since the
last `RUN` or `BOOT`. It is an exact 64-bit integer count.

The CPU does not keep that count. It runs in bursts. A burst is the
number of instructions to execute before the next event falls due. The
CPU counts it down with `sim_burst_consume()` and calls
`sim_process_event()` when `sim_burst_expired()` is true:

```c
if (sim_burst_expired()) {
    reason = sim_process_event();
    if (reason != SCPE_OK)
        break;
}
sim_burst_consume(1);
```

Simulation time is derived from the burst count, so executing an
instruction advances it by exactly one. A VM must use the burst
functions in `simevents/sim_burst.h` and never keep its own copy of the
count. They are described in
[Writing a Simulator](writing_a_simulator.md#device-timing).

Three functions read simulation time:

- `int64_t sim_gtime64(void)` is the exact count.
- `double sim_gtime(void)` is the same count as a `double`, for code
  that divides it. It is exact up to 2^53 instructions, about 104 days at
  10^9 instructions per second.
- `uint32_t sim_grtime(void)` is the low 32 bits. It wraps, so compare
  two values by unsigned subtraction, never with `<`. It is the time
  scale of `sim_activate_notbefore()` and `UNIT::iostarttime`.

# Instruction-Based Events

These functions queue a `UNIT` a number of instructions from now. The
delay is an `int32_t`, so the longest delay is about 2^31 instructions;
use the wall-clock functions for anything longer.

- `sim_activate(uptr, delay)` queues the `UNIT` to run `delay`
  instructions from now. A delay of 0 means the next event check. If the
  `UNIT` is already active, nothing changes.
- `sim_activate_abs(uptr, delay)` does the same, but replaces the
  pending event if the `UNIT` is already active.
- `sim_activate_notbefore(uptr, rtime)` runs the `UNIT` at the
  `sim_grtime()` value `rtime`, or at the next check if that time has
  passed. It replaces a pending event.
- `sim_cancel(uptr)` takes the `UNIT` off whichever queue holds it:
  instruction, tick or wall-clock. It is not an error if the `UNIT` is
  not active.
- `sim_is_active(uptr)` is true while the `UNIT` waits on any queue.

The queue is a min-heap keyed by the exact time each event falls due.
Events due at the same time run in the order they were queued. When a
check comes late (the burst count is negative), every event that has
fallen due in the meantime still runs, in due order, in that one call
to `sim_process_event()`.

If the `UNIT` is a registered clock `UNIT` (see below), `sim_activate`
does not count instructions. It converts the delay to host time at the
calibrated rate and schedules the clock's tick by that.

# Ticks and Calibrated Clocks

An instruction count is only an approximation of time, because the host
runs the simulated CPU faster or slower from moment to moment. A
simulated clock that must keep real time (the line-frequency clock, an
interval timer that the operating system uses for its tick) is
therefore calibrated against the host clock.

A **simulated clock** is identified by a timer number from 0 to 7
(`SIM_NTIMERS` is 8). It consists of a `UNIT` whose service routine
does the work of one tick (sets a flag, requests an interrupt), and a
tick rate in ticks per second (`hz`).

A **tick** is one run of that `UNIT`'s service routine. The clock
measures how many instructions one tick should take (its current delay,
`currd`). Once a second, when it has delivered `hz` ticks, it compares
that with how much host time actually passed, and corrects the delay
for the next second. Between calibrations every tick is `currd`
instructions long.

The clock is driven by these calls:

- `sim_rtcn_init_unit_ticks(uptr, initial_delay, tmr, hz)`. Register
  `uptr` as the `UNIT` of clock `tmr` with a rate of `hz` ticks per
  second. Call it from the device's reset routine and whenever the
  simulated clock is started. It returns the delay to use for the first
  tick: `initial_delay`, or the last calibrated delay if there was one.
- `sim_rtcn_calb_tick(tmr)`, or `sim_rtcn_calb(hz, tmr)` when the rate
  can change. Call it once per tick from the clock's service routine. It
  returns the calibrated delay for the next tick.
- `sim_rtcn_tick_ack(delay, tmr)`. Call it when the simulated software
  has taken the tick, typically from the register access that clears
  the clock interrupt. If the clock has fallen behind host time, an extra
  catch-up tick may then follow after `delay` instructions.

A typical clock:

```c
/* reset, or the simulated clock is started */
if (!sim_is_active(&clk_unit))
    sim_activate(&clk_unit,
                 sim_rtcn_init_unit_ticks(&clk_unit, CLK_DELAY, TMR_CLK, clk_tps));

/* service routine, once per tick */
static t_stat clk_svc(UNIT *uptr)
{
    clk_csr |= CSR_DONE;              /* the tick itself */
    sim_rtcn_calb_tick(TMR_CLK);
    sim_activate_after(uptr, 1000000 / clk_tps);
    return SCPE_OK;
}

/* the guest clears the clock interrupt */
sim_rtcn_tick_ack(20, TMR_CLK);
```

One clock is the **calibrated timer**. Its measured rate is the
simulator's execution rate, `sim_timer_inst_per_sec()`, which every
wall-clock conversion uses. It is the lowest-numbered registered clock
that ticks at a steady rate no faster than the host's own clock tick.
When no clock qualifies, an internal clock runs instead (at most 100
ticks per second), so wall-clock delays are still converted at a
measured rate.

`SHOW CLOCKS` displays every clock with its rate and delay. `SHOW QUEUE`
lists the pending events of all three kinds.

# Tick-Based Events (Coscheduling)

A `UNIT` can wait for a number of ticks of a clock instead of a number
of instructions. This is called coscheduling. It is meant for polling:
a console or multiplexer that looks for host input on every clock tick
does its polling while the simulator is awake anyway, which keeps idling
efficient. Such units should also have `UNIT_IDLE` set.

- `sim_clock_coschedule_tmr(uptr, tmr, ticks)` queues `uptr` to run on
  a tick of clock `tmr`. 0 and 1 both mean the next tick, 2 the tick
  after that, and so on. If the `UNIT` is already active, nothing
  changes. A negative count is an error.
- `sim_clock_coschedule_tmr_abs(uptr, tmr, ticks)` does the same but
  replaces a pending event.
- `sim_clock_coschedule(uptr, interval)` and
  `sim_clock_coschedule_abs(uptr, interval)` take an instruction
  interval and use the calibrated timer: the interval is rounded to the
  nearest whole number of ticks.

On every tick the clock's own service routine runs first. Then every
`UNIT` that has come due is taken off the clock's queue and run in the
same event check, in the order it was queued. A `UNIT` that queues
itself again from its service routine with 0 ticks waits for the next
tick, not the current one.

If the clock is not running (no `UNIT` registered, or a rate of 0), the
`UNIT` is queued by instructions instead, `ticks` times the clock's
delay, so a device does not have to check first.

The queue counts ticks with an exact counter, so nothing drifts however
many units come and go.

# Wall-Clock Events

These functions queue a `UNIT` after a delay in microseconds of host
time:

- `sim_activate_after(uptr, usecs)` takes a `uint32_t` delay, and
  `sim_activate_after_d(uptr, usecs)` takes a `double` delay. If the
  `UNIT` is already active, nothing changes.
- `sim_activate_after_abs(uptr, usecs)` and
  `sim_activate_after_abs_d(uptr, usecs)` replace a pending event.

A negative delay is an error. A delay of 0 means the next event check,
and any other delay is at least one instruction.

The delay is converted to instructions at the calibrated rate. Some
delays are held another way:

- Before the simulator starts running there is no measured rate yet.
  The `UNIT` waits one instruction, keeping the whole delay, and is
  placed once the simulator runs.
- A long delay is not converted all at once, because the rate can
  change while it waits. When a calibrated clock is running, a delay
  that ends after the clock's next calibration, or that spans more than
  two ticks, rides on that clock's ticks. The time still owed is kept in
  `UNIT::usecs_remaining`, and when the tick comes the rest is scheduled
  again from the newly calibrated rate, until the whole delay is spent.
- A delay of at least `sim_wallclock_min_usec` (100 ms, or one host
  sleep interval if that is longer) that is not riding a clock goes on
  the wall-clock queue. That queue is ordered by host time, in
  nanoseconds. A poll `UNIT` on the instruction queue wakes up near the
  earliest due time and moves due events to the instruction queue at the
  current rate.
- Shorter delays are converted at once. A simulated device clock of
  10–60 Hz then takes a deterministic number of instructions per tick,
  which diagnostics that time a clock by counting instructions depend
  on.

The device does not need to know which way was taken.
`sim_activate_time_usecs()` reports the time left either way, and
`sim_cancel()` removes the `UNIT` from wherever it waits.

# Asking How Long Is Left

- `sim_activate_time(uptr)` returns the instructions until the `UNIT`
  runs, **plus one**, or 0 if it is not active. An overdue event returns
  1. For a `UNIT` waiting on ticks or host time, the value is converted
  to instructions at the current rate.
- `sim_activate_time_usecs(uptr)` returns the host microseconds until
  the `UNIT` runs, for any active `UNIT`, or 0.

The “plus one” keeps 0 free to mean “not active”, so subtract 1 when you
need the delay itself:

```c
int32_t left = sim_activate_time(&dev_unit) - 1;
```

A clock register that counts down while the clock runs (an interval
counter the guest can read) is usually interpolated from
`sim_activate_time_usecs()`.

# Choosing a Service

- If the hardware's delay is measured in CPU time, or the software only
  cares that it is “not immediate”, use `sim_activate`. It is
  deterministic: the same program sees the same timing on every host.
- If the device polls for something from outside the simulator, use
  coscheduling with the clock tick.
- If the delay is visible in real time, or it is long (seconds and
  more), use `sim_activate_after`. It keeps real time as the host speed
  changes, but the number of instructions it takes is not fixed.
- A simulated clock calibrates with `sim_rtcn_*` and reschedules its
  ticks with `sim_activate_after`.

A programmable interval timer whose interval the operating system keeps
changing is not a good calibrated clock: calibration needs a steady
rate. Schedule it with `sim_activate_after` and read it back with
`sim_activate_time_usecs`.

# Rules

- Call the scheduling functions from the simulator's main thread. An
  I/O worker thread may call `sim_activate`, `sim_activate_abs` and
  `sim_activate_notbefore`; the event is posted to the main thread and
  noticed within a bounded number of instructions. The other
  `sim_activate` functions and `sim_cancel` print a message and abort
  when called from another thread.
- Do not write `UNIT::time` or `UNIT::event_queued`. The event queue
  owns them.
- Do not read or write the burst count except through `sim_burst.h`.
- A `UNIT` waits on at most one queue at a time. Activating an active
  `UNIT` with a non-`_abs` function is not an error and changes nothing.

# API Summary

Instruction-based (`simevents/sim_events.h`):

| function | does |
|----------|------|
| `t_stat sim_activate(UNIT *uptr, int32_t delay)` | run after `delay` instructions; no change if active |
| `t_stat sim_activate_abs(UNIT *uptr, int32_t delay)` | the same, replacing a pending event |
| `t_stat sim_activate_notbefore(UNIT *uptr, int32_t rtime)` | run at `sim_grtime()` value `rtime` |
| `t_stat sim_cancel(UNIT *uptr)` | remove from every queue |
| `bool sim_is_active(UNIT *uptr)` | waiting on any queue? |
| `int32_t sim_activate_time(UNIT *uptr)` | instructions left + 1, or 0 |
| `double sim_activate_time_usecs(UNIT *uptr)` | host microseconds left, or 0 |
| `int64_t sim_gtime64(void)` | simulation time, exact |
| `double sim_gtime(void)` | simulation time as a `double` |
| `uint32_t sim_grtime(void)` | low 32 bits of simulation time |
| `t_stat sim_process_event(void)` | run the due events (the CPU loop calls it) |

The burst (`simevents/sim_burst.h`):

| function | does |
|----------|------|
| `bool sim_burst_expired(void)` | time to call `sim_process_event()`? |
| `void sim_burst_consume(int32_t n)` | `n` instructions executed |
| `void sim_burst_refund(int32_t n)` | `n` counted instructions did not execute |
| `int32_t sim_burst_left(void)` | instructions left in the burst; negative if late |
| `void sim_burst_expire(void)` | end the burst now, without moving time |
| `void sim_event_execute_now(void)` | skip ahead to the earliest event |

Wall-clock (`simevents/sim_events.h`):

| function | does |
|----------|------|
| `t_stat sim_activate_after(UNIT *uptr, uint32_t usecs)` | run after `usecs` of host time; no change if active |
| `t_stat sim_activate_after_d(UNIT *uptr, double usecs)` | the same, with a `double` delay |
| `t_stat sim_activate_after_abs(UNIT *uptr, uint32_t usecs)` | replacing a pending event |
| `t_stat sim_activate_after_abs_d(UNIT *uptr, double usecs)` | replacing, with a `double` delay |

Clocks and ticks (`runtime/sim_timer.h`):

| function | does |
|----------|------|
| `int32_t sim_rtcn_init_unit_ticks(UNIT *uptr, int32_t delay, int32_t tmr, int32_t hz)` | register clock `tmr`; returns the first tick's delay |
| `int32_t sim_rtcn_calb_tick(int32_t tmr)` | count a tick; returns the next tick's delay |
| `int32_t sim_rtcn_calb(uint32_t hz, int32_t tmr)` | the same, with a (possibly new) rate |
| `t_stat sim_rtcn_tick_ack(uint32_t delay, int32_t tmr)` | the guest took the tick |
| `t_stat sim_clock_coschedule_tmr(UNIT *uptr, int32_t tmr, int32_t ticks)` | run on a later tick of clock `tmr` |
| `t_stat sim_clock_coschedule_tmr_abs(UNIT *uptr, int32_t tmr, int32_t ticks)` | the same, replacing a pending event |
| `t_stat sim_clock_coschedule(UNIT *uptr, int32_t interval)` | the calibrated timer, `interval` in instructions |
| `t_stat sim_clock_coschedule_abs(UNIT *uptr, int32_t interval)` | the same, replacing a pending event |
| `double sim_timer_inst_per_sec(void)` | the calibrated execution rate, 0 if not known yet |
| `bool sim_idle(uint32_t tmr, int sin_cyc)` | sleep until the next event if the guest is idle |

Idling and throttling are described in
[Writing a Simulator](writing_a_simulator.md#idling).

# Where the Code Lives

| file | holds |
|------|-------|
| `src/simevents/sim_burst.h` | the burst functions |
| `src/simevents/sim_events.c` | the `sim_activate` family and `sim_process_event()` |
| `src/simevents/event_queue.c` | the instruction event queue |
| `src/simevents/coschedule.c` | the per-clock tick queues |
| `src/simevents/wallclock.c` | the wall-clock queue and its poll `UNIT` |
| `src/simevents/minheap.c` | the min-heap that all three queues use |
| `src/runtime/sim_timer.c` | clocks, calibration, idling, throttling, and the routing of wall-clock delays |

All three queues key their heap on one `int64_t` due time: instructions
for the instruction queue, ticks for a tick queue, and host nanoseconds
for the wall-clock queue. Events with the same due time keep the order
they were queued in.
