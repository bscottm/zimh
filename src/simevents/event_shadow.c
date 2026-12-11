// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Shadow min-heap for the instruction-count event queue. See
 * sim_event_shadow.h and projects/clock_queue_heap.md.
 */

#include <stdio.h>
#include <stdlib.h>

#include "sim_defs.h"
#include "scp.h"
#include "simevents/sim_event_shadow.h"
#include "simevents/sim_wallclock.h"
#include "xalloc.h"

#define SHADOW_INITIAL_CAPACITY 32

bool sim_event_shadow_on;
bool sim_event_shadow_abort = true;
int sim_event_shadow_mismatches;
int sim_event_shadow_reorders;

static SIM_EVENT_HEAP *shadow_heap;

void sim_event_shadow_set(bool on)
{
    sim_dispose_event_heap(shadow_heap);
    shadow_heap = NULL;
    sim_event_shadow_mismatches = 0;
    sim_event_shadow_reorders = 0;
    sim_event_shadow_on = on;
    if (on)
        shadow_heap = sim_event_heap(SHADOW_INITIAL_CAPACITY);
}

void sim_event_shadow_init(void)
{
    const char *setting = getenv("ZIMH_EVENT_SHADOW");

    sim_event_shadow_set(setting != NULL && *setting != '\0');
}

void sim_event_shadow_shift(double delta)
{
    for (size_t i = 0; i < shadow_heap->last; i++)
        shadow_heap->events[i].due_time += delta; /* a uniform shift keeps heap order */
}

void sim_event_shadow_activate(UNIT *uptr, double now, int32_t delay)
{
    SIM_UNIT_EVENT ev = {0};

    ev.unit = uptr;
    ev.due_time = now + delay;
    ev.due_gtime = now;    /* when it was queued, for the mismatch report */
    ev.usec_delay = delay; /* and for how long */
    if (!sim_event_insert(shadow_heap, &ev)) {
        /* Full. Doubling always leaves room, so the retry cannot fail. */
        shadow_heap = sim_event_heap_resize(shadow_heap, shadow_heap->capacity * 2);
        (void)sim_event_insert(shadow_heap, &ev);
    }
}

void sim_event_shadow_remove(const UNIT *uptr)
{
    (void)sim_event_cancel(shadow_heap, uptr, NULL);
}

/* Print the first few entries of both queues: the list with its absolute
 * times derived from the deltas, the heap with its due times. */
static void dump_queues(const SIM_UNIT_EVENT *events, size_t count)
{
    const UNIT *uptr = sim_clock_queue;
    double now = sim_gtime();
    double accum = 0.0;

    fprintf(stderr, "  now=%.0f sim_interval=%d\n  list:", now, sim_interval);
    for (int n = 0; uptr != QUEUE_LIST_END && n < 8; uptr = uptr->next, n++) {
        accum += (n == 0) ? sim_interval : uptr->time;
        fprintf(stderr, " %s@%.0f", sim_uname((UNIT *)uptr), now + accum);
    }
    fprintf(stderr, "\n  heap:");
    for (size_t i = 0; i < count && i < 8; i++)
        fprintf(stderr, " %s@%.0f(queued at %.0f for %.0f)", sim_uname(events[i].unit), events[i].due_time,
                events[i].due_gtime, events[i].usec_delay);
    fprintf(stderr, "\n");
}

/* Report a disagreement, and abort unless told not to. */
static bool mismatch(const char *where, const char *what, size_t position, const SIM_UNIT_EVENT *events, size_t count)
{
    ++sim_event_shadow_mismatches;
    fprintf(stderr, "EVENT SHADOW MISMATCH after %s: %s (position %zu)\n", where, what, position);
    dump_queues(events, count);
    if (sim_event_shadow_abort)
        abort();
    return false;
}

/* Do the list and the heap hold exactly the same UNITs? */
static bool same_membership(const char *where, const SIM_UNIT_EVENT *events, size_t count)
{
    size_t listed = 0;

    for (const UNIT *uptr = sim_clock_queue; uptr != QUEUE_LIST_END; uptr = uptr->next, listed++) {
        SIM_UNIT_EVENT ev;

        if (!sim_event_find(shadow_heap, uptr, &ev))
            return mismatch(where, "UNIT is in the list but not the heap", listed, events, count);
    }
    if (listed != count)
        return mismatch(where, "the heap holds UNITs that are not in the list", listed, events, count);
    return true;
}

bool sim_event_shadow_check(const char *where)
{
    size_t count = sim_event_count(shadow_heap);
    SIM_UNIT_EVENT *events = (SIM_UNIT_EVENT *)xcalloc(count > 0 ? count : 1, sizeof(*events));
    const UNIT *uptr = sim_clock_queue;
    bool agree;

    count = sim_event_sorted(shadow_heap, events, count);
    agree = same_membership(where, events, count);

    /* The order is only reported. A forced check (sim_interval = 0) fires the
     * head early and a late check does not recover all its lateness, so the
     * list's idea of when events fall due drifts by a few instructions from
     * absolute time, and neighbours that are close together can swap. */
    for (size_t i = 0; agree && uptr != QUEUE_LIST_END; uptr = uptr->next, i++) {
        if (events[i].unit != uptr) {
            if (sim_event_shadow_reorders++ == 0) {
                fprintf(stderr, "EVENT SHADOW first order difference after %s (position %zu)\n", where, i);
                dump_queues(events, count);
            }
            break;
        }
    }

    free(events);
    return agree;
}
