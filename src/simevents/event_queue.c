// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * The instruction-count event queue. See sim_event_queue.h.
 */

#include <stdlib.h>

#include "sim_defs.h"
#include "scp.h"
#include "simevents/sim_event_queue.h"
#include "simevents/sim_wallclock.h"
#include "xalloc.h"

#define EQUEUE_INITIAL_CAPACITY 64

static SIM_EVENT_HEAP *queue; /* Pending events, or NULL before the first */
static double burst_end;      /* Time at which the burst count reaches zero */
static uint32_t rtime_offset; /* Added to the low 32 bits of time */

double sim_equeue_time(void)
{
    return burst_end - (double)sim_burst_count_;
}

uint32_t sim_equeue_rtime(void)
{
    return rtime_offset + (uint32_t)(uint64_t)sim_equeue_time();
}

/* Re-arm the countdown at time `now`: it expires when the earliest event falls
 * due, or one idle burst from now if there is none. */
static void arm(double now)
{
    const SIM_UNIT_EVENT *head = (queue != NULL) ? sim_pending_event(queue) : NULL;

    burst_end = (head != NULL) ? head->due_time : now + NOQUEUE_WAIT;
    sim_burst_count_ = (int32_t)(burst_end - now);
}

void sim_equeue_reset(void)
{
    sim_dispose_event_heap(queue);
    queue = NULL;
    burst_end = 0.0;
    rtime_offset = 0;
    sim_burst_count_ = 0;
}

void sim_equeue_set_time(double now, uint32_t rtime)
{
    double shift = now - sim_equeue_time();

    burst_end += shift;
    for (size_t i = 0; queue != NULL && i < queue->last; i++)
        queue->events[i].due_time += shift;
    rtime_offset = rtime - (uint32_t)(uint64_t)now;
}

void sim_equeue_insert(UNIT *uptr, int32_t delay)
{
    double now = sim_equeue_time();
    SIM_UNIT_EVENT ev = {0};

    ev.unit = uptr;
    ev.due_time = now + (double)delay;
    queue = sim_event_heap_add(queue, &ev, EQUEUE_INITIAL_CAPACITY);

    uptr->event_queued = true;
    uptr->time = delay; /* how long it was queued for, for display */
    if (sim_pending_event(queue)->unit == uptr)
        arm(now);
}

bool sim_equeue_remove(UNIT *uptr)
{
    double now = sim_equeue_time();
    bool was_head;

    if (queue == NULL)
        return false;
    was_head = sim_pending_event(queue) != NULL && sim_pending_event(queue)->unit == uptr;
    if (!sim_event_cancel(queue, uptr, NULL))
        return false;

    uptr->event_queued = false;
    uptr->time = 0;
    if (was_head)
        arm(now);
    return true;
}

UNIT *sim_equeue_pop_due(void)
{
    double now = sim_equeue_time();
    SIM_UNIT_EVENT ev;
    UNIT *uptr;

    if (queue == NULL || sim_pending_event(queue) == NULL || sim_pending_event(queue)->due_time > now)
        return NULL;

    (void)sim_pop_event(queue, &ev);
    uptr = ev.unit;
    uptr->event_queued = false;
    uptr->time = 0;
    arm(now);
    return uptr;
}

void sim_equeue_rearm(void)
{
    arm(sim_equeue_time());
}

bool sim_equeue_remaining(const UNIT *uptr, double *remaining)
{
    SIM_UNIT_EVENT ev;

    if (queue == NULL || !sim_event_find(queue, uptr, &ev))
        return false;
    *remaining = ev.due_time - sim_equeue_time();
    return true;
}

size_t sim_equeue_count(void)
{
    return (queue != NULL) ? sim_event_count(queue) : 0;
}

void sim_burst_expire(void)
{
    burst_end -= sim_burst_count_; /* keeps time = burst_end - count */
    sim_burst_count_ = 0;
}

void sim_event_execute_now(void)
{
    sim_burst_count_ = 0; /* time becomes burst_end: the earliest event's */
}

UNIT *sim_clock_queue_head(void)
{
    const SIM_UNIT_EVENT *head = (queue != NULL) ? sim_pending_event(queue) : NULL;

    return (head != NULL) ? head->unit : NULL;
}

size_t sim_clock_queue_units(UNIT **units, size_t max)
{
    size_t count = sim_equeue_count();
    SIM_UNIT_EVENT *events;

    if (count > max)
        count = max;
    if (count == 0)
        return 0;

    events = (SIM_UNIT_EVENT *)xcalloc(count, sizeof(*events));
    count = sim_event_sorted(queue, events, count);
    for (size_t i = 0; i < count; i++)
        units[i] = events[i].unit;
    free(events);
    return count;
}
