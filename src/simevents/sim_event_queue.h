// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#if !defined(SIMEVENTS_SIM_EVENT_QUEUE_H)
#    define SIMEVENTS_SIM_EVENT_QUEUE_H

#    include <stdbool.h>
#    include <stddef.h>
#    include <stdint.h>

#    include "sim_defs.h"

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
 * the due time of the earliest event, or a fixed idle burst ahead when the
 * queue is empty. Executing an instruction therefore advances time by exactly
 * one without touching anything else, and time is exact however the burst count is
 * moved (forced to 0 for an event check, counted down by an idle sleep, or
 * driven negative by a late check). Everything here runs on the simulator's
 * main thread.
 *
 * A queued UNIT has UNIT::event_queued set, so that sim_is_active can tell that
 * it is queued in constant time. (A position in the heap would not do: it
 * changes whenever the heap reorders. A bit of UNIT::dynflags would not do
 * either: devices keep their own state there.)
 */

/* Empty the queue and set time to zero. The caller has already cancelled the
 * queued UNITs. The burst count is left at 0. */
void sim_equeue_reset(void);

/* Set the simulation time and the relative time to `now` and `rtime`. Queued
 * events keep their distance from the present. */
void sim_equeue_set_time(double now, uint32_t rtime);

/* The simulation time in instructions, and its 32-bit rolling form. */
double sim_equeue_time(void);
uint32_t sim_equeue_rtime(void);

/* Queue `uptr` to fall due `delay` instructions from now. It must not already
 * be queued. A delay of zero or less means the next event check. */
void sim_equeue_insert(UNIT *uptr, int32_t delay);

/* Take `uptr` off the queue. Returns false if it was not queued. */
bool sim_equeue_remove(UNIT *uptr);

/* Remove and return the earliest event if it is due now, else NULL. The
 * countdown is re-armed for the event that follows. */
UNIT *sim_equeue_pop_due(void);

/* Start a new burst from now: it ends when the earliest event falls due, or one
 * idle burst ahead if nothing is queued. Time does not move. The check that runs
 * the due events calls this when it is done, so an expired burst never stays
 * expired while nothing is due. */
void sim_equeue_rearm(void);

/* Instructions until `uptr` falls due: negative when it is overdue. Returns
 * false if `uptr` is not queued. */
bool sim_equeue_remaining(const UNIT *uptr, double *remaining);

/* Number of queued events. */
size_t sim_equeue_count(void);

/* Is `uptr` queued? Unlike reading UNIT::event_queued directly, this is
 * safe while other threads post events. */
bool sim_equeue_is_queued(const UNIT *uptr);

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
void sim_equeue_enable_sharing(bool enable);

/* Queue `uptr` from another thread, `delay` instructions from the start of
 * the current burst (less half the burst cap, the average time before it
 * is noticed). The event is marked posted. */
void sim_equeue_post(UNIT *uptr, int32_t delay, SIM_POST_KIND kind);

/* Was the event most recently returned by sim_equeue_pop_due posted by
 * another thread? Then its UNIT's completion check runs before its action. */
bool sim_equeue_popped_posted(void);


#endif
