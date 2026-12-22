/* sim_burst.h: the instruction burst API */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#ifndef SIM_BURST_H_
#define SIM_BURST_H_ 1

#include <stdbool.h>
#include <stdint.h>

/* The instruction burst.
 *
 * A simulator runs instructions in bursts. The burst is the number of
 * instructions to execute before looking at the event queue, and it ends when
 * the earliest queued event falls due. The CPU loop counts the burst down once
 * per instruction and calls sim_process_event() when it expires:
 *
 *     if (sim_burst_expired())
 *         sim_process_event();
 *     sim_burst_consume(1);
 *
 * Simulation time is derived from the count (see simevents/sim_events.h),
 * so code must go through these functions and never keep its own copy of it.
 * The count itself is private to them; it was once the global `sim_interval`.
 *
 * The hot functions are inline over a plain integer: no call, no atomic. */
extern int32_t sim_burst_count_; /* private: use the functions below */

/* Has the burst run out? True when no instructions remain to execute before
 * the event queue must be looked at. */
static inline bool sim_burst_expired(void)
{
    return sim_burst_count_ <= 0;
}

/* The instructions left in the burst. It is negative when the check is late:
 * the events that fell due in the meantime have not been run yet. */
static inline int32_t sim_burst_left(void)
{
    return sim_burst_count_;
}

/* `n` instructions (or cycles, or ticks: the simulator's unit of time) have
 * been executed. */
static inline void sim_burst_consume(int32_t n)
{
    sim_burst_count_ -= n;
}

/* `n` instructions that were counted were not executed after all. */
static inline void sim_burst_refund(int32_t n)
{
    sim_burst_count_ += n;
}

/* Set the count directly. Time moves with it: raising it gives back
 * instructions, lowering it counts instructions that never ran. Meant for
 * restoring a value read with sim_burst_left(); prefer the other functions. */
static inline void sim_burst_set(int32_t n)
{
    sim_burst_count_ = n;
}

/* End the burst now so the next check runs the events that are due, without
 * moving simulation time. */
void sim_burst_expire(void);

/* Fast-forward to the earliest queued event and run it at the next check. For
 * a CPU that has nothing to do until a device event (a wait loop, a halt that
 * lets I/O finish). Simulation time moves forward to when that event was due,
 * as if the skipped instructions had been executed. This only requests the
 * event: it runs when the loop next calls sim_process_event(). */
void sim_event_execute_now(void);

#endif /* SIM_BURST_H_ */
