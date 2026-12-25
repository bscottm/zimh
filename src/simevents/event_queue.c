// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * The instruction-count event queue. See sim_events.h.
 */

#include <stdlib.h>

#include "sim_defs.h"
#include "scp.h"
#include "simevents/sim_burst.h"
#include "simevents/sim_events.h"
#include "simevents/sim_wallclock.h"
#include "xalloc.h"

#if defined(SIM_ASYNCH_IO)
#    include "sim_aio.h"
#    include "sim_threads.h"
#endif

#define EVENTQ_INITIAL_CAPACITY 64

int32_t sim_burst_count_ = 0; /* private to the burst API in sim_burst.h */
static SIM_EVENT_HEAP *queue; /* Pending events, or NULL before the first */
static int64_t burst_end;     /* Time at which the burst count reaches zero */
static int64_t burst_start;   /* Time at which the current burst began */
static uint32_t rtime_offset; /* Added to the low 32 bits of time */
static bool popped_posted;    /* The last popped event was posted */

/* The queue is shared with threads that post events, so every access to
 * `queue`, `burst_start` and `rtime_offset` holds this lock once shared is
 * enabled. Before that (tests, a build without asynchronous I/O) there is a
 * single thread and the lock is skipped. */
#if defined(SIM_ASYNCH_IO)
static sim_mutex_t queue_lock;
static bool shared;

#    define QUEUE_LOCK()                                                       \
        do {                                                                   \
            if (shared)                                                       \
                sim_mutex_lock(&queue_lock);                                   \
        } while (0)
#    define QUEUE_UNLOCK()                                                     \
        do {                                                                   \
            if (shared)                                                       \
                sim_mutex_unlock(&queue_lock);                                 \
        } while (0)

void sim_eventq_enable_sharing(bool enable)
{
    if (enable && !shared) {
        sim_mutex_init(&queue_lock);
        shared = true;
    } else if (!enable && shared) {
        shared = false;
        sim_mutex_destroy(&queue_lock);
    }
}
#else
#    define QUEUE_LOCK()
#    define QUEUE_UNLOCK()

void sim_eventq_enable_sharing(bool enable)
{
    (void)enable;
}
#endif

#if defined(SIM_ASYNCH_IO)
/* The longest burst: a post is noticed when the burst ends, so once another
 * thread has posted (the simulator is doing asynchronous I/O) bursts are held
 * to the interrupt latency. Until then they are not: a simulator that never
 * posts keeps its long bursts, and only the first post can wait longer.
 * 0 means no limit. */
static bool posted_ever;
#endif

static int32_t burst_cap(void)
{
#if defined(SIM_ASYNCH_IO)
    return (sim_asynch_enabled && posted_ever) ? sim_asynch_inst_latency : 0;
#else
    return 0;
#endif
}

int64_t sim_eventq_time(void)
{
    return burst_end - sim_burst_count_;
}

uint32_t sim_eventq_rtime(void)
{
    return rtime_offset + (uint32_t)sim_eventq_time();
}

/* Re-arm the countdown at time `now`: it expires when the earliest event falls
 * due, one idle burst from now if there is none, or at the burst cap if that
 * is sooner (so that an event posted by another thread is seen in time).
 * The caller holds the lock. */
static void burst_arm(int64_t now)
{
    const SIM_UNIT_EVENT *head = (queue != NULL) ? sim_pending_event(queue) : NULL;
    int64_t end = (head != NULL) ? head->due_time : now + NOQUEUE_WAIT;
    int32_t cap = burst_cap();

    if (cap > 0 && end > now + cap)
        end = now + cap;
    if (end > now + INT32_MAX) /* no event is queued further ahead, but be safe */
        end = now + INT32_MAX;
    burst_start = now;
    burst_end = end;
    sim_burst_count_ = (int32_t)(end - now);
}

void sim_eventq_reset(void)
{
    QUEUE_LOCK();
    sim_dispose_event_heap(queue);
    queue = NULL;
    burst_end = 0;
    burst_start = 0;
    rtime_offset = 0;
    sim_burst_count_ = 0;
#if defined(SIM_ASYNCH_IO)
    posted_ever = false;
#endif
    QUEUE_UNLOCK();
}

void sim_eventq_set_time(int64_t now, uint32_t rtime)
{
    int64_t shift = now - sim_eventq_time();

    QUEUE_LOCK();
    burst_end += shift;
    burst_start += shift;
    for (size_t i = 0; queue != NULL && i < queue->last; i++)
        queue->events[i].due_time += shift;
    rtime_offset = rtime - (uint32_t)now;
    QUEUE_UNLOCK();
}

/* Queue `uptr` `delay` instructions after `now`. The caller holds the lock.
 * Returns true if the earliest event is now `uptr`. */
static bool insert_at(UNIT *uptr, int64_t now, int32_t delay, bool posted)
{
    SIM_UNIT_EVENT ev = {0};

    ev.unit = uptr;
    ev.due_time = now + delay;
    ev.posted = posted;
    queue = sim_event_heap_add(queue, &ev, EVENTQ_INITIAL_CAPACITY);

    uptr->event_queued = true;
    uptr->time = delay; /* how long it was queued for, for display */
    return sim_pending_event(queue)->unit == uptr;
}

/* Take `uptr` off the queue. The caller holds the lock. Returns true if it
 * was queued, and `*was_head` if it was the earliest event. */
static bool remove_unit(UNIT *uptr, bool *was_head)
{
    const SIM_UNIT_EVENT *head;

    *was_head = false;
    if (queue == NULL)
        return false;
    head = sim_pending_event(queue);
    *was_head = (head != NULL) && (head->unit == uptr);
    if (!sim_event_cancel(queue, uptr, NULL))
        return false;

    uptr->event_queued = false;
    uptr->time = 0;
    return true;
}

void sim_eventq_insert(UNIT *uptr, int32_t delay)
{
    int64_t now = sim_eventq_time();

    QUEUE_LOCK();
    if (insert_at(uptr, now, delay, false))
        burst_arm(now);
    QUEUE_UNLOCK();
}

bool sim_eventq_remove(UNIT *uptr)
{
    int64_t now = sim_eventq_time();
    bool was_head;
    bool removed;

    QUEUE_LOCK();
    removed = remove_unit(uptr, &was_head);
    if (removed && was_head)
        burst_arm(now);
    QUEUE_UNLOCK();
    return removed;
}

void sim_eventq_post(UNIT *uptr, int32_t delay, SIM_POST_KIND kind)
{
    bool was_head;

    QUEUE_LOCK();
#if defined(SIM_ASYNCH_IO)
    posted_ever = true;
#endif
    /* Another thread does not know the time. It uses the time the current
     * burst began, which is at most one burst (the cap) behind. */
    if (kind == SIM_POST_NOTBEFORE) {
        /* `delay` is a relative-time (rtime) target, as sim_activate_notbefore */
        uint32_t target = (uint32_t)delay;
        uint32_t rtime_now = rtime_offset + (uint32_t)burst_start;

        delay = (0x80000000u <= target - rtime_now) ? 0 : (int32_t)(target - rtime_now);
    } else {
        /* Deliver half a latency early on average, as the old two-phase post did */
        delay -= (burst_cap() + 1) / 2;
        if (delay < 0)
            delay = 0;
    }

    if (kind == SIM_POST_ACTIVATE && uptr->event_queued) {
        QUEUE_UNLOCK(); /* already active: nothing to do */
        return;
    }
    (void)remove_unit(uptr, &was_head);
    (void)insert_at(uptr, burst_start, delay, true);
    QUEUE_UNLOCK();
}

UNIT *sim_eventq_pop_due(void)
{
    int64_t now = sim_eventq_time();
    SIM_UNIT_EVENT ev;
    UNIT *uptr = NULL;

    QUEUE_LOCK();
    if (queue != NULL && sim_pending_event(queue) != NULL && sim_pending_event(queue)->due_time <= now) {
        (void)sim_pop_event(queue, &ev);
        uptr = ev.unit;
        uptr->event_queued = false;
        uptr->time = 0;
        popped_posted = ev.posted;
        burst_arm(now);
    }
    QUEUE_UNLOCK();
    return uptr;
}

bool sim_eventq_popped_posted(void)
{
    return popped_posted;
}

void sim_eventq_rearm(void)
{
    int64_t now = sim_eventq_time();

    QUEUE_LOCK();
    burst_arm(now);
    QUEUE_UNLOCK();
}

bool sim_eventq_is_queued(const UNIT *uptr)
{
    bool queued;

    QUEUE_LOCK();
    queued = uptr->event_queued;
    QUEUE_UNLOCK();
    return queued;
}

bool sim_eventq_remaining(const UNIT *uptr, int64_t *remaining)
{
    SIM_UNIT_EVENT ev;
    int64_t now = sim_eventq_time();
    bool found;

    QUEUE_LOCK();
    found = (queue != NULL) && sim_event_find(queue, uptr, &ev);
    QUEUE_UNLOCK();
    if (found)
        *remaining = ev.due_time - now;
    return found;
}

size_t sim_eventq_count(void)
{
    size_t count;

    QUEUE_LOCK();
    count = (queue != NULL) ? sim_event_count(queue) : 0;
    QUEUE_UNLOCK();
    return count;
}

void sim_burst_expire(void)
{
    burst_end -= sim_burst_count_; /* keeps time = burst_end - count */
    sim_burst_count_ = 0;
}

void sim_event_execute_now(void)
{
    const SIM_UNIT_EVENT *head;

    QUEUE_LOCK();
    head = (queue != NULL) ? sim_pending_event(queue) : NULL;
    if (head != NULL)
        burst_end = head->due_time; /* time becomes the earliest event's */
    else
        burst_end -= sim_burst_count_; /* nothing to wait for: time stays */
    QUEUE_UNLOCK();
    sim_burst_count_ = 0;
}

UNIT *sim_unit_eventq_head(void)
{
    UNIT *unit;

    QUEUE_LOCK();
    unit = (queue != NULL && sim_pending_event(queue) != NULL) ? sim_pending_event(queue)->unit : NULL;
    QUEUE_UNLOCK();
    return unit;
}

size_t sim_unit_eventq_units(UNIT **units, size_t max)
{
    size_t count;
    SIM_UNIT_EVENT *events;

    QUEUE_LOCK();
    count = (queue != NULL) ? sim_event_count(queue) : 0;
    if (count > max)
        count = max;
    if (count == 0) {
        QUEUE_UNLOCK();
        return 0;
    }

    events = (SIM_UNIT_EVENT *)xcalloc(count, sizeof(*events));
    count = sim_event_sorted(queue, events, count);
    QUEUE_UNLOCK();
    for (size_t i = 0; i < count; i++)
        units[i] = events[i].unit;
    free(events);
    return count;
}
