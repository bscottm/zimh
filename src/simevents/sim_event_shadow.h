// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#if !defined(SIMEVENTS_SIM_EVENT_SHADOW_H)
#    define SIMEVENTS_SIM_EVENT_SHADOW_H

#    include <stdbool.h>
#    include <stdint.h>

#    include "sim_defs.h"

/* Shadow heap for the instruction-count event queue (sim_clock_queue).
 *
 * This is step 2 of projects/clock_queue_heap.md. It is a checking aid, not
 * a second queue: scp.c keeps a min-heap, ordered by absolute instruction
 * time, in step with the linked list, and after each change confirms that
 * both hold the same UNITs. Enable it for a whole test run by setting
 * ZIMH_EVENT_SHADOW in the environment; a UNIT missing from one queue is
 * reported on stderr and, unless sim_event_shadow_abort is cleared, aborts.
 *
 * It costs one flag test per queue operation when off. Order is counted but
 * is not an error: the list's time drifts from absolute time (a forced check
 * fires the head early, a late check does not recover all its lateness; see
 * clock_queue_heap.md), so events a few instructions apart can swap.
 */

/* True while the shadow heap is being maintained. scp.c tests this inline. */
extern bool sim_event_shadow_on;

/* When true (the default) a mismatch aborts after being reported. */
extern bool sim_event_shadow_abort;

/* Number of membership mismatches (a UNIT in only one of the two queues)
 * reported since sim_event_shadow_set last enabled it. */
extern int sim_event_shadow_mismatches;

/* Number of checks, since the same point, at which the two queues held the
 * same UNITs in a different order. Not an error; see sim_event_shadow_check.
 * The first one is described on stderr. */
extern int sim_event_shadow_reorders;

/* Called once at simulator startup: enable the shadow heap if ZIMH_EVENT_SHADOW
 * is set in the environment. */
void sim_event_shadow_init(void);

/* Turn the shadow heap on or off, discarding its contents and the mismatch
 * count. Meant for tests. When turned on, the heap starts empty, so call it
 * with the list empty. */
void sim_event_shadow_set(bool on);

/* `uptr` was queued at simulation time `now`, to fire `delay` instructions
 * later. `now` is passed in (it is sim_vm_time) because sim_gtime() has side
 * effects on the list that must not happen mid-operation. */
void sim_event_shadow_activate(UNIT *uptr, double now, int32_t delay);

/* Simulation time was moved by `delta` instructions other than by executing
 * them. A late check does this while it catches up: it rewinds sim_vm_time to
 * when the first overdue event was due and only partly advances it again, so
 * the list permanently loses the lateness it does not recover. Events already
 * queued keep their distance from "now", so the shadow keys shift with it. */
void sim_event_shadow_shift(double delta);

/* `uptr` left the queue, because it fired or was cancelled. */
void sim_event_shadow_remove(const UNIT *uptr);

/* Compare the shadow heap with sim_clock_queue. `where` names the operation
 * that has just finished, for the report. Returns true if they agree. */
bool sim_event_shadow_check(const char *where);

#endif
