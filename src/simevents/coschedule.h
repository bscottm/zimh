// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#if !defined(SIMEVENTS_COSCHEDULE_H)
#    define SIMEVENTS_COSCHEDULE_H

#    include <stdbool.h>
#    include <stddef.h>
#    include <stdint.h>

#    include "sim_defs.h"
#    include "simevents/sim_wallclock.h"

/* A coschedule queue: UNITs that wait for a number of ticks of one clock
 * instead of a number of instructions or host microseconds.
 *
 * The queue is a min-heap (see sim_wallclock.h) keyed by the absolute tick
 * count at which each UNIT falls due, so nothing is stored relative to its
 * neighbours: adding or removing a UNIT never repairs another entry. Units due
 * on the same tick run in the order they were added.
 *
 * The queue counts ticks itself. The clock calls sim_cosched_advance() once
 * per tick, after it has run its own tick action, and then collects the UNITs
 * that have come due with sim_cosched_take_due(). A UNIT added with `ticks` of 0
 * or 1 therefore falls due on the next tick; with 2, on the tick after that;
 * and so on. (A UNIT added from inside the tick action, before the advance,
 * counts that tick as the first.)
 *
 * The queue holds UNIT pointers only as identities. It never touches the UNIT,
 * and is not thread-safe: it belongs to the simulator's main thread. */
typedef struct sim_cosched {
    SIM_EVENT_HEAP *heap; /* NULL until the first UNIT is added */
    uint64_t tick;        /* ticks completed so far */
} SIM_COSCHED;

/* One queued UNIT, as reported by sim_cosched_snapshot(). */
typedef struct sim_cosched_entry {
    UNIT *unit;
    int32_t ticks_left; /* ticks until due, 0 when due on the next tick */
} SIM_COSCHED_ENTRY;

/* Queue `uptr` to fall due `ticks` (>= 0) ticks from now. `uptr` must not
 * already be in this queue. */
void sim_cosched_add(SIM_COSCHED *q, UNIT *uptr, int32_t ticks);

/* Take `uptr` off the queue. Returns false if it was not queued here. */
bool sim_cosched_remove(SIM_COSCHED *q, const UNIT *uptr);

/* Is `uptr` in this queue? */
bool sim_cosched_contains(const SIM_COSCHED *q, const UNIT *uptr);

/* Ticks until `uptr` falls due, never negative (a UNIT that is due now reports
 * 0). Returns false if `uptr` is not queued here. */
bool sim_cosched_ticks_left(const SIM_COSCHED *q, const UNIT *uptr, int32_t *ticks);

/* Number of queued UNITs. */
size_t sim_cosched_count(const SIM_COSCHED *q);

/* The UNIT that falls due first, or NULL if the queue is empty. */
UNIT *sim_cosched_head(const SIM_COSCHED *q);

/* One tick has completed. */
void sim_cosched_advance(SIM_COSCHED *q);

/* Is the earliest UNIT due now? */
bool sim_cosched_has_due(const SIM_COSCHED *q);

/* Remove the UNITs that are due now, up to `max`, and copy them to `out` in the
 * order they fall due. Returns how many. They are all taken before the caller
 * runs any of them, because running one may add it back with a delay of 0, and
 * it must then wait for the next tick. Any left over because `max` was too small
 * stay queued and are taken on the next tick. */
size_t sim_cosched_take_due(SIM_COSCHED *q, UNIT **out, size_t max);

/* Copy up to `max` queued UNITs to `out` in the order they will fall due, and
 * return how many were copied. The queue is not modified. */
size_t sim_cosched_snapshot(const SIM_COSCHED *q, SIM_COSCHED_ENTRY *out, size_t max);

#endif
