// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <string.h>

#include "sim_defs.h"

#if defined(SIM_ASYNCH_IO)
#include "sim_threads.h"
#include "sim_aio.h"
#include "simevents/sim_event_queue.h"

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

int32_t sim_asynch_latency = 4000;    /* 4 usec interrupt latency */
int32_t sim_asynch_inst_latency = 20; /* assume 5 mip simulator */

bool sim_asynch_enabled = true;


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
            sim_equeue_enable_sharing(true);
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
            sim_equeue_enable_sharing(false);
            sim_atomic_destroy(&sim_idle_wait);
#endif

    return SCPE_OK;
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

/* Post an activation of `uptr` from a worker thread. The UNIT goes straight
 * into the event queue, and the simulator notices it when its burst ends. If
 * the simulator is idling, wake it. */
void sim_aio_post(UNIT *uptr, int32_t event_time, SIM_POST_KIND kind)
{
#if defined(SIM_ASYNCH_IO)
    sim_debug(SIM_DBG_AIO_QUEUE, &sim_scp_dev, "Posting Asynch event for %s after %d %s\n", sim_uname(uptr),
              event_time, sim_vm_interval_units);
    sim_equeue_post(uptr, event_time, kind);

    if ((bool)sim_atomic_get(&sim_idle_wait)) {
        sim_debug(TIMER_DBG_IDLE, &sim_timer_dev, "waking due to event on %s after %d %s\n", sim_uname(uptr),
                  event_time, sim_vm_interval_units);

        sim_mutex_lock(&sim_asynch_lock);
        sim_cond_signal(&sim_asynch_wake);
        sim_mutex_unlock(&sim_asynch_lock);
    }
#else
    (void)uptr;
    (void)event_time;
    (void)kind;
#endif
}

/* Unit has AIO pending? (Only a worker's own state: a posted event is an
 * ordinary queued event.) */
bool unit_has_aio_pending(UNIT *uptr)
{
    /* a_is_active is also how the wallclock queue reports a pending event,
     * so it is consulted even when asynchronous I/O is not built. */
    return uptr->a_is_active != NULL && uptr->a_is_active(uptr);
}
