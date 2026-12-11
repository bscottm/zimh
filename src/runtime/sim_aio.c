// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <string.h>

#include "sim_defs.h"

#if defined(SIM_ASYNCH_IO)
#include "sim_threads.h"
#include "sim_aio.h"
#include "xalloc.h"

/* AIO condvar lock */
sim_mutex_t sim_asynch_lock;
/* AIO condvar */
sim_cond_t sim_asynch_wake;

/* Debugging output serializer mutex. */
sim_mutex_t sim_debug_lock;

int32_t sim_tmxr_poll_count;
sim_cond_t sim_tmxr_poll_cond;
sim_mutex_t sim_tmxr_poll_lock;

sim_thread_t sim_asynch_main_threadid;

/* Atomic masquerading as a bool. */
sim_atomic_value_t sim_idle_wait;

int32_t sim_asynch_check;
int32_t sim_asynch_latency = 4000;    /* 4 usec interrupt latency */
int32_t sim_asynch_inst_latency = 20; /* assume 5 mip simulator */

bool sim_asynch_enabled = true;

/* A post: one request, from another thread, to activate a UNIT. */
typedef struct aio_post {
    UNIT *unit;
    ACTIVATE_API call;
    int32_t event_time;
} AIO_POST;

#define AIO_POST_INITIAL_CAPACITY 16

/* The waiting posts, oldest first. Every access holds post_lock, except the
 * main thread's emptiness test, which reads the atomic count instead. */
static sim_mutex_t post_lock;
static AIO_POST *posts;
static size_t post_count;
static size_t post_capacity;
static sim_atomic_value_t post_pending; /* == post_count, readable without the lock */

#else

/* AIO not enabled. */
bool sim_asynch_enabled = true;

#endif

/* AIO initialization: Initializes thread state when SIM_ASYNCH_IO is defined. Otherwise, it's a NOP. */
t_stat aio_init()
{
#if defined(SIM_ASYNCH_IO)
            sim_mutex_recursive(&sim_asynch_lock);
            sim_cond_init(&sim_asynch_wake);
            sim_mutex_init(&sim_debug_lock);
            sim_tmxr_poll_count = 0;
            sim_cond_init(&sim_tmxr_poll_cond);
            sim_mutex_init(&sim_tmxr_poll_lock);

            sim_asynch_main_threadid = sim_thread_self();

            sim_mutex_init(&post_lock);
            post_count = 0;
            sim_atomic_init(&post_pending);
            sim_atomic_init(&sim_idle_wait);

            /* Paranoia, defensive coding. */
            sim_atomic_put(&sim_idle_wait, (sim_atomic_type_t) false);
#endif

    return SCPE_OK;
}

/* AIO cleanup/shutdown: Releases thread state when SIM_ASYNCH_IO is defined. Otherwise, it's a NOP. */
t_stat aio_cleanup()
{
#if defined(SIM_ASYNCH_IO)
            sim_mutex_destroy(&sim_asynch_lock);
            sim_cond_destroy(&sim_asynch_wake);
            sim_mutex_destroy(&sim_debug_lock);
            sim_tmxr_poll_count = 0;
            sim_cond_destroy(&sim_tmxr_poll_cond);
            sim_mutex_destroy(&sim_tmxr_poll_lock);

            sim_mutex_destroy(&post_lock);
            free(posts);
            posts = NULL;
            post_count = post_capacity = 0;
            sim_atomic_destroy(&post_pending);
            sim_atomic_destroy(&sim_idle_wait);
#endif

    return SCPE_OK;
}

#if defined(SIM_ASYNCH_IO)
/* The index of the post for `uptr`, or post_count if there is none.
 * The caller holds post_lock. */
static size_t find_post(const UNIT *uptr)
{
    size_t i;

    for (i = 0; i < post_count; i++) {
        if (posts[i].unit == uptr)
            break;
    }
    return i;
}

/* Take the oldest post off the queue. Returns false if there is none. */
static bool pop_post(AIO_POST *post)
{
    bool popped = false;

    sim_mutex_lock(&post_lock);
    if (post_count > 0) {
        *post = posts[0];
        --post_count;
        memmove(&posts[0], &posts[1], post_count * sizeof(posts[0]));
        sim_atomic_put(&post_pending, (sim_atomic_type_t)post_count);
        popped = true;
    }
    sim_mutex_unlock(&post_lock);
    return popped;
}
#endif

int sim_aio_update_queue(void)
{
    int migrated = 0;

#if defined(SIM_ASYNCH_IO)
    /* Carry out the posts that are waiting now. A UNIT posted again by one of
     * their activations goes to the back of the queue, behind these, and waits
     * for the next call. */
    size_t waiting = (size_t)sim_atomic_get(&post_pending);

    for (size_t i = 0; i < waiting; i++) {
        AIO_POST post;
        int32_t a_event_time;

        if (!pop_post(&post)) /* a nested call took the rest */
            break;
        sim_debug(SIM_DBG_AIO_QUEUE, &sim_scp_dev, "Migrating Asynch event for %s after %d %s\n",
                  sim_uname(post.unit), post.event_time, sim_vm_interval_units);
        ++migrated;
        if (post.call != &sim_activate_notbefore) {
            a_event_time = post.event_time - ((sim_asynch_inst_latency + 1) / 2);
            if (a_event_time < 0)
                a_event_time = 0;
        } else
            a_event_time = post.event_time;

        post.call(post.unit, a_event_time);
        if (post.unit->a_check_completion != NULL) {
            sim_debug(SIM_DBG_AIO_QUEUE, &sim_scp_dev, "Calling Completion Check for asynch event on %s\n",
                      sim_uname(post.unit));
            post.unit->a_check_completion(post.unit);
        }
    }
#endif

    return migrated;
}

void sim_aio_activate (ACTIVATE_API caller, UNIT *uptr, int32_t event_time)
{
#if defined(SIM_ASYNCH_IO)
    size_t at;

    sim_debug(SIM_DBG_AIO_QUEUE, &sim_scp_dev, "Queueing Asynch event for %s after %d %s\n", sim_uname(uptr),
              event_time, sim_vm_interval_units);

    sim_mutex_lock(&post_lock);
    at = find_post(uptr);
    if (at < post_count) {
        /* Already posted: keep the first delay, but make it absolute. */
        posts[at].call = sim_activate_abs;
    } else {
        if (post_count == post_capacity) {
            post_capacity = (post_capacity == 0) ? AIO_POST_INITIAL_CAPACITY : post_capacity * 2;
            posts = (AIO_POST *)xrealloc(posts, post_capacity * sizeof(posts[0]));
        }
        posts[post_count].unit = uptr;
        posts[post_count].call = caller;
        posts[post_count].event_time = event_time;
        ++post_count;
        sim_atomic_put(&post_pending, (sim_atomic_type_t)post_count);
    }
    sim_mutex_unlock(&post_lock);

    sim_asynch_check = 0;     /* try to force check */
    if ((bool) sim_atomic_get(&sim_idle_wait)) {
        sim_debug(TIMER_DBG_IDLE, &sim_timer_dev, "waking due to event on %s after %d %s\n", sim_uname(uptr),
                  event_time, sim_vm_interval_units);

        sim_mutex_lock(&sim_asynch_lock);
        sim_cond_signal(&sim_asynch_wake);
        sim_mutex_unlock(&sim_asynch_lock);
    }
#else
    (void)caller;
    (void)uptr;
    (void)event_time;
#endif
}

bool sim_aio_posted_time(const UNIT *uptr, int32_t *event_time)
{
#if defined(SIM_ASYNCH_IO)
    bool posted = false;

    if (sim_atomic_get(&post_pending) == 0) /* usual case: no lock */
        return false;

    sim_mutex_lock(&post_lock);
    {
        size_t at = find_post(uptr);

        if (at < post_count) {
            posted = true;
            if (event_time != NULL)
                *event_time = posts[at].event_time;
        }
    }
    sim_mutex_unlock(&post_lock);
    return posted;
#else
    (void)uptr;
    (void)event_time;
    return false;
#endif
}

size_t sim_aio_pending_events(UNIT **units, int32_t *event_times, size_t max)
{
    size_t count = 0;

#if defined(SIM_ASYNCH_IO)
    sim_mutex_lock(&post_lock);
    for (; count < post_count && count < max; count++) {
        units[count] = posts[count].unit;
        event_times[count] = posts[count].event_time;
    }
    sim_mutex_unlock(&post_lock);
#else
    (void)units;
    (void)event_times;
    (void)max;
#endif

    return count;
}

void aio_in_main_thread(UNIT *unit)
{
#if defined(SIM_ASYNCH_IO)
    if (!aio_main_thread()) {
        sim_printf("Improper thread context for operation on %s in %s line %d\n", sim_uname(unit), __FILE__, __LINE__);
        abort();
    }
#else
    (void)unit;
#endif
}

/* Unit has AIO pending?
 *
 * NOTE: Was the AIO_IS_ACTIVE macro, converted to inline, now a regular function.
 */
bool unit_has_aio_pending(UNIT *uptr)
{
    /* a_is_active is also how the wallclock queue reports a pending event,
     * so it is consulted even when asynchronous I/O is not built. */
    if (uptr->a_is_active != NULL && uptr->a_is_active(uptr))
        return true;
    return sim_aio_posted_time(uptr, NULL);
}
