// SPDX-FileCopyrightText: 1993-2016 Robert M Supnik
// SPDX-License-Identifier: X11

/* Asynchronous I/O definitions and support */

#if !defined(SIM_AIO_H)
#    define SIM_AIO_H

#    include <stddef.h>
#    include <stdint.h>
#    include <stdbool.h>

/* Forward declarations - these are fully defined in sim_defs.h */
#ifndef SIM_DEFS_H_
typedef struct UNIT UNIT;
typedef int32_t t_stat;
typedef t_stat (*ACTIVATE_API)(UNIT *unit, int32_t interval);
#endif

#    if defined(SIM_ASYNCH_IO)
#        include "sim_atomic.h"
#        include "sim_threads.h"

extern sim_mutex_t sim_asynch_lock;
extern sim_cond_t sim_asynch_wake;
extern sim_mutex_t sim_debug_lock;
extern int32_t sim_tmxr_poll_count;
extern sim_cond_t sim_tmxr_poll_cond;
extern sim_mutex_t sim_tmxr_poll_lock;
extern sim_thread_t sim_asynch_main_threadid;
/* Atomic masquerading as a bool. */
extern sim_atomic_value_t sim_idle_wait;
extern int32_t sim_asynch_latency;
/* Instruction latency penalty between async event checks. */
extern int32_t sim_asynch_inst_latency;

/* Thread-local storage for asynchronous I/O diagnostics.

   The project baseline assumes a compiler with at least C11 support, so
   `_Thread_local` is the normal C spelling here.  MSVC is the remaining
   exception: its C11/C17 mode still documents `_Thread_local` as recognized
   but unsupported, so keep using `__declspec(thread)` there for now.

   This branch should be removable once our supported Windows C toolchain has
   portable `_Thread_local` support in C mode. */
#        if defined(_MSC_VER)
#            define AIO_TLS __declspec(thread)
#        else
#            define AIO_TLS _Thread_local
#        endif

#        if defined(SIM_ASYNCH_MUX)
#            define AIO_CANCEL(uptr)                                                                                   \
                if (((uptr)->dynflags & UNIT_TM_POLL) && !((uptr)->next) &&                                            \
                    !sim_equeue_is_queued(uptr)) {                   \
                    (uptr)->a_polling_now = false;                                                                     \
                    sim_tmxr_poll_count -= (uptr)->a_poll_waiter_count;                                                \
                    (uptr)->a_poll_waiter_count = 0;                                                                   \
                }
#        endif /* defined(SIM_ASYNCH_MUX) */

#        if !defined(AIO_CANCEL)
#            define AIO_CANCEL(uptr)
#        endif /* !defined(AIO_CANCEL) */

#        define AIO_EVENT_BEGIN(uptr)                                                                                  \
            do {                                                                                                       \
            int __was_poll = uptr->dynflags & UNIT_TM_POLL

#        define AIO_EVENT_COMPLETE(uptr, reason)                                                                       \
            if (__was_poll) {                                                                                          \
                sim_mutex_lock(&sim_tmxr_poll_lock);                                                                   \
                uptr->a_polling_now = false;                                                                           \
                if (uptr->a_poll_waiter_count) {                                                                       \
                    sim_tmxr_poll_count -= uptr->a_poll_waiter_count;                                                  \
                    uptr->a_poll_waiter_count = 0;                                                                     \
                    if (0 == sim_tmxr_poll_count)                                                                      \
                        sim_cond_broadcast(&sim_tmxr_poll_cond);                                                       \
                }                                                                                                      \
                sim_mutex_unlock(&sim_tmxr_poll_lock);                                                                 \
            }                                                                                                          \
            }                                                                                                          \
            while (0)

#            define AIO_QUEUE_MODE "Asynchronous I/O mode"

#    else /* !SIM_ASYNCH_IO */
#        define AIO_QUEUE_MODE "Direct I/O mode"
#        define AIO_EVENT_BEGIN(uptr)
#        define AIO_EVENT_COMPLETE(uptr, reason)
#        define AIO_CANCEL(uptr)
#        define AIO_TLS
#    endif /* SIM_ASYNCH_IO */

/* AIO initialization. Can be called even when SIM_ASYNCH_IO isn't defined. */
t_stat aio_init();
/* AIO cleanup. Can be called when SIM_ASYNCH_IO isn't defined */
t_stat aio_cleanup();

/* Ensure that AIO processing takes place solely within the simulator's thread context, calling `abort`
 * and terminating if not in the simulator's thread. */
void aio_in_main_thread(UNIT *unit);

/* Cross-thread activation.

 * Only the simulator\x27s main thread may touch the UNITs' service state, but
 * another thread (a network reader, a disk worker) may queue a UNIT by
 * posting it: the UNIT goes directly into the event queue (see
 * simevents/sim_events.h), marked as posted, and the simulator notices it
 * when its burst ends, at most sim_asynch_inst_latency instructions later.
 * When a posted event falls due, the UNIT's a_check_completion runs before
 * its action. If that requeued the UNIT, the action is skipped. */

/* Post an activation of `uptr` of the given kind after `event_time`
 * instructions. Callable from any thread. */
void sim_aio_post(UNIT *uptr, int32_t event_time, SIM_POST_KIND kind);

/* Simulator thread predicate. */
static inline bool aio_main_thread()
{
#    if defined(SIM_ASYNCH_IO)
    return sim_thread_equal(sim_thread_self(), sim_asynch_main_threadid);
#    else
    return true;
#    endif
}

/* The shortest instruction latency (the burst cap once another thread has
 * posted): the default for a 5 MIPS simulator. A smaller cap would run the
 * event queue after almost every instruction. */
#    define AIO_MIN_INST_LATENCY 20

/* Update the instruction latency from the simulator's instructions/sec: the
 * number of instructions that run in sim_asynch_latency nanoseconds. The
 * result is held between AIO_MIN_INST_LATENCY and INT32_MAX, so a zero rate
 * or a zero or negative latency gives the minimum, and a product too large
 * for 64 bits saturates rather than wraps. */
static inline void aio_set_interrupt_latency(uint64_t instpersec)
{
#    if defined(SIM_ASYNCH_IO)
    uint64_t lat = (sim_asynch_latency > 0) * (uint64_t)sim_asynch_latency;
    uint64_t cap;

    if (lat != 0 && instpersec > UINT64_MAX / lat)
        cap = INT32_MAX; /* the product would not fit */
    else
        cap = instpersec * lat / 1000000000u;
    if (cap < AIO_MIN_INST_LATENCY)
        cap = AIO_MIN_INST_LATENCY;
    else if (cap > INT32_MAX)
        cap = INT32_MAX;
    sim_asynch_inst_latency = (int32_t)cap;
#    else
    (void)instpersec;
#    endif
}

/* Unit has AIO pending?
 *
 * NOTE: Was the AIO_IS_ACTIVE macro.
 */
bool unit_has_aio_pending(UNIT *uptr);

/* Acquire the debug lock to serialize debugging output. */
static inline void aio_debug_lock(void)
{
#    if defined(SIM_ASYNCH_IO)
    sim_mutex_lock(&sim_debug_lock);
#    endif
}

/* Release the debug lock. */
static inline void aio_debug_unlock(void)
{
#    if defined(SIM_ASYNCH_IO)
    sim_mutex_unlock(&sim_debug_lock);
#    endif
}
#endif /* SIM_AIO_H */
