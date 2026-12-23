// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Coschedule queue: UNITs that wait for ticks of a clock. See coschedule.h.
 */

#include <stdlib.h>

#include "simevents/coschedule.h"

#define COSCHED_INITIAL_CAPACITY 8

/* Ticks from now until an event falls due, never negative. */
static int32_t ticks_until(const SIM_COSCHED *q, const SIM_UNIT_EVENT *ev)
{
    double left = ev->due_time - (double)q->tick;

    if (left <= 0.0)
        return 0;
    return (left >= (double)INT32_MAX) ? INT32_MAX : (int32_t)left;
}

void sim_cosched_add(SIM_COSCHED *q, UNIT *uptr, int32_t ticks)
{
    SIM_UNIT_EVENT ev = {0};

    if (ticks < 0)
        ticks = 0;
    ev.unit = uptr;
    ev.due_time = (double)q->tick + (double)ticks;
    q->heap = sim_event_heap_add(q->heap, &ev, COSCHED_INITIAL_CAPACITY);
}

bool sim_cosched_remove(SIM_COSCHED *q, const UNIT *uptr)
{
    return q->heap != NULL && sim_event_cancel(q->heap, uptr, NULL);
}

bool sim_cosched_contains(const SIM_COSCHED *q, const UNIT *uptr)
{
    SIM_UNIT_EVENT ev;

    return q->heap != NULL && sim_event_count(q->heap) != 0 && sim_event_find(q->heap, uptr, &ev);
}

bool sim_cosched_ticks_left(const SIM_COSCHED *q, const UNIT *uptr, int32_t *ticks)
{
    SIM_UNIT_EVENT ev;

    if (q->heap == NULL || !sim_event_find(q->heap, uptr, &ev))
        return false;
    *ticks = ticks_until(q, &ev);
    return true;
}

size_t sim_cosched_count(const SIM_COSCHED *q)
{
    return (q->heap == NULL) ? 0 : sim_event_count(q->heap);
}

UNIT *sim_cosched_head(const SIM_COSCHED *q)
{
    const SIM_UNIT_EVENT *root = (q->heap == NULL) ? NULL : sim_pending_event(q->heap);

    return (root == NULL) ? NULL : root->unit;
}

void sim_cosched_advance(SIM_COSCHED *q)
{
    q->tick += 1;
}

bool sim_cosched_has_due(const SIM_COSCHED *q)
{
    const SIM_UNIT_EVENT *root = (q->heap == NULL) ? NULL : sim_pending_event(q->heap);

    return root != NULL && root->due_time <= (double)q->tick;
}

size_t sim_cosched_take_due(SIM_COSCHED *q, UNIT **out, size_t max)
{
    SIM_UNIT_EVENT ev;
    size_t n = 0;

    while (n < max && sim_cosched_has_due(q)) {
        (void)sim_pop_event(q->heap, &ev);
        out[n++] = ev.unit;
    }
    return n;
}

size_t sim_cosched_snapshot(const SIM_COSCHED *q, SIM_COSCHED_ENTRY *out, size_t max)
{
    SIM_UNIT_EVENT *events;
    size_t count = sim_cosched_count(q);
    size_t n;

    if (count == 0 || max == 0)
        return 0;
    events = malloc(count * sizeof(*events));
    if (events == NULL)
        return 0;
    n = sim_event_sorted(q->heap, events, (count < max) ? count : max);
    for (size_t i = 0; i < n; i++) {
        out[i].unit = events[i].unit;
        out[i].ticks_left = ticks_until(q, &events[i]);
    }
    free(events);
    return n;
}
