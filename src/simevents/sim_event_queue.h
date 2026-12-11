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
 * not stored. It is derived from sim_interval, which the CPU counts down once
 * per instruction:
 *
 *     now = burst_end - sim_interval
 *
 * where `burst_end` is the simulation time at which sim_interval reaches zero:
 * the due time of the earliest event, or a fixed idle burst ahead when the
 * queue is empty. Executing an instruction therefore advances time by exactly
 * one without touching anything else, and time is exact however sim_interval is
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
 * queued UNITs. sim_interval is left at 0. */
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

/* Start a new idle burst (nothing is queued, or nothing is due). */
void sim_equeue_idle_burst(void);

/* Instructions until `uptr` falls due: negative when it is overdue. Returns
 * false if `uptr` is not queued. */
bool sim_equeue_remaining(const UNIT *uptr, double *remaining);

/* Number of queued events. */
size_t sim_equeue_count(void);

/* Stop the countdown being negative without losing time: used when the
 * simulator stops, so that the events that were overdue are not "caught up"
 * on resumption any differently from any other overdue event. */
void sim_equeue_clamp_interval(void);

#endif
