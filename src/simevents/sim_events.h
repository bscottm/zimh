// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#if !defined(SIM_EVENTS_H)
#    define SIM_EVENTS_H

/* The instruction-count event queue.
 *
 * Events wait in a min-heap (see sim_wallclock.h) keyed by the absolute
 * simulation time, in instructions, at which they fall due. Simulation time is
 * not stored. It is derived from the burst count, which the CPU counts down once
 * per instruction:
 *
 *     now = burst_end - the burst count
 *
 * where `burst_end` is the simulation time at which the burst count reaches zero:
 * the due time of the earliest event, a fixed idle burst ahead when the
 * queue is empty, or the asynchronous-I/O burst cap if that is sooner.
 * Executing an instruction therefore advances time by exactly one without
 * touching anything else, and time is exact however the burst count is moved
 * (see the burst API in scp.h: sim_burst_expire ends a burst without moving
 * time, sim_event_execute_now moves time to the earliest event, an idle sleep
 * counts the burst down, and a late check drives it negative). Everything
 * here runs on the simulator's main thread except the posting functions
 * below, which are the only ones another thread may call.
 *
 * The code behind this header reads UNIT fields that follow the t_addr
 * members (UNIT::cancel, event_queued, usecs_remaining and, with
 * SIM_ASYNCH_IO, a_check_completion), so its offsets depend on the width of
 * t_addr and on SIM_ASYNCH_IO. It must therefore be compiled once per
 * simulator variant, into the same library as scp.c, and not into a library
 * shared by simulators with different settings. See
 * projects/unit_layout_dependency.md.
 *
 * A queued UNIT has UNIT::event_queued set, so that sim_is_active can tell that
 * it is queued in constant time. (A position in the heap would not do: it
 * changes whenever the heap reorders. A bit of UNIT::dynflags would not do
 * either: devices keep their own state there.)
 */

/* Empty the queue and set time to zero. The caller has already cancelled the
 * queued UNITs. The burst count is left at 0. */
void sim_eventq_reset(void);

/* Set the simulation time and the relative time to `now` and `rtime`. Queued
 * events keep their distance from the present. */
void sim_eventq_set_time(int64_t now, uint32_t rtime);

/* The simulation time in instructions, and its 32-bit rolling form. Time is
 * an exact 64-bit count (it lasts some 290 years at 10^9 instructions per
 * second); it is signed so that differences and the conversion to double for
 * sim_gtime() are single instructions. */
int64_t sim_eventq_time(void);
uint32_t sim_eventq_rtime(void);

/* Queue `uptr` to fall due `delay` instructions from now. It must not already
 * be queued. A delay of zero or less means the next event check. */
void sim_eventq_insert(UNIT *uptr, int32_t delay);

/* Take `uptr` off the queue. Returns false if it was not queued. */
bool sim_eventq_remove(UNIT *uptr);

/* Remove and return the earliest event if it is due now, else NULL. The
 * countdown is re-armed for the event that follows. */
UNIT *sim_eventq_pop_due(void);

/* Start a new burst from now: it ends when the earliest event falls due, or one
 * idle burst ahead if nothing is queued. Time does not move. The check that runs
 * the due events calls this when it is done, so an expired burst never stays
 * expired while nothing is due. */
void sim_eventq_rearm(void);

/* Instructions until `uptr` falls due: negative when it is overdue. Returns
 * false if `uptr` is not queued. */
bool sim_eventq_remaining(const UNIT *uptr, int64_t *remaining);

/* Number of queued events. */
size_t sim_eventq_count(void);

/* Is `uptr` queued? Unlike reading UNIT::event_queued directly, this is
 * safe while other threads post events. */
bool sim_eventq_is_queued(const UNIT *uptr);

/* Posting events from other threads.
 *
 * A thread other than the simulator's can queue a UNIT directly, in one step.
 * It does not know the simulation time (the burst count belongs to the
 * simulator's thread), so the event is placed relative to the time the
 * current burst began, and the simulator notices it when the burst ends. To
 * bound that wait, while asynchronous I/O is enabled every burst is capped at
 * sim_asynch_inst_latency instructions.
 * Everything that touches the queue holds a mutex once sharing is enabled. */

/* Start or stop locking the queue. Enabled by aio_init when asynchronous
 * I/O is built; a no-op otherwise. */
void sim_eventq_enable_sharing(bool enable);

/* Queue `uptr` from another thread, `delay` instructions from the start of
 * the current burst (less half the burst cap, the average time before it
 * is noticed). The event is marked posted. */
void sim_eventq_post(UNIT *uptr, int32_t delay, SIM_POST_KIND kind);

/* Was the event most recently returned by sim_eventq_pop_due posted by
 * another thread? Then its UNIT's completion check runs before its action. */
bool sim_eventq_popped_posted(void);

/* Simulator event management (sim_events.c).
 *
 * Delays are in instructions (or whatever sim_vm_interval_units names)
 * unless a name or a comment says microseconds of host time. The functions
 * whose names start with sim_activate or sim_cancel run on the simulator's
 * main thread; called from another thread, sim_activate, sim_activate_abs and
 * sim_activate_notbefore post the UNIT instead (see sim_aio_post), and the
 * others print a message and abort (aio_in_main_thread). */

/* Run the events that are now due, in due order, however late the check
 * is, then start the next burst. Returns the first non-SCPE_OK status an
 * action returned, or SCPE_STOP if a stop was requested. Does nothing while
 * the burst has not expired. A posted UNIT's completion check runs first. */
t_stat sim_process_event(void);

/* Queue `uptr` to run its action `interval` instructions from now. Does
 * nothing if it is already queued. _sim_activate does the same without
 * routing clock-timer UNITs through the timer. */
t_stat sim_activate (UNIT *uptr, int32_t interval);
t_stat _sim_activate (UNIT *uptr, int32_t interval);

/* As sim_activate, but replaces the event if `uptr` is already queued. */
t_stat sim_activate_abs (UNIT *uptr, int32_t interval);

/* As sim_activate_abs, but `rtime` is a target on the sim_grtime() scale, not
 * a delay: the event runs at that time, or at once if it has passed. */
t_stat sim_activate_notbefore (UNIT *uptr, int32_t rtime);

/* Queue `uptr` to run after a delay of host (wall-clock) microseconds,
 * converted to instructions at the calibrated rate and, if long, split
 * across the coscheduled clock. Does nothing if already active. The _abs
 * forms replace an active event, and a negative delay is passed to the timer
 * unchanged. Main thread only. */
t_stat sim_activate_after (UNIT *uptr, uint32_t usecs_walltime);
t_stat sim_activate_after_d (UNIT *uptr, double usecs_walltime);
t_stat _sim_activate_after (UNIT *uptr, double usecs_walltime);
t_stat sim_activate_after_abs (UNIT *uptr, uint32_t usecs_walltime);
t_stat sim_activate_after_abs_d (UNIT *uptr, double usecs_walltime);
t_stat _sim_activate_after_abs (UNIT *uptr, double usecs_walltime);

/* Take `uptr` off every queue that holds it (instruction queue, clock timer,
 * asynchronous I/O) and clear its microsecond balance. The UNIT's own cancel
 * hook runs first and may handle it. Returns SCPE_OK unless the timer
 * reports an error. */
t_stat sim_cancel (UNIT *uptr);

/* Is `uptr` waiting for an event on any queue: the instruction queue, a
 * coscheduled clock list, the timer or an asynchronous I/O in flight? */
bool sim_is_active (UNIT *uptr);

/* Instructions until `uptr` runs, plus one, or 0 if it is not active. An
 * overdue event counts as due now (1). _sim_activate_queue_time counts the
 * instruction queue only; _sim_activate_time adds the microsecond balance
 * converted to instructions. */
int32_t sim_activate_time (UNIT *uptr);
int32_t _sim_activate_queue_time (UNIT *uptr);
int32_t _sim_activate_time (UNIT *uptr);

/* Host microseconds until `uptr` runs, for any active UNIT, or 0.0. */
double sim_activate_time_usecs (UNIT *uptr);

/* Reset for a run or boot (defined in scp.c, not part of the queue). */
t_stat sim_run_boot_prep (int32_t flag);

/* The simulation time in instructions (sim_vm_interval_units) since the start.
 * sim_gtime64 is the exact count. sim_gtime is the same as a double, for the
 * many callers that divide it; it is exact up to 2^53 instructions (about 104
 * days at 10^9 per second) and rounds after that. sim_grtime is its low 32
 * bits plus the restored offset, a value that wraps (compare with unsigned
 * subtraction). Equal to sim_eventq_time and sim_eventq_rtime. */
int64_t sim_gtime64 (void);
double sim_gtime (void);
uint32_t sim_grtime (void);

/* Number of events on the instruction queue. */
int32_t sim_qcount (void);

/* The earliest queued UNIT, or NULL if the queue is empty. */
UNIT *sim_unit_eventq_head (void);

/* Copy up to `max` queued UNITs in due order into `units`; returns how many.
 * A snapshot: the queue can change as soon as the call returns. */
size_t sim_unit_eventq_units (UNIT **units, size_t max);

/* Cancel every queued UNIT, as sim_cancel does for each. */
void sim_cancel_all_events (void);

#endif
