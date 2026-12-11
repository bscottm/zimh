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
/* Pending countdown to periodic pending event check. */
extern int32_t sim_asynch_check;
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
                    !((uptr)->event_queued) && !sim_aio_posted_time((uptr), NULL)) {                   \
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
            sim_aio_update_queue();                                                                                    \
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
 *
 * Only the simulator's main thread may touch the event queues. Another thread
 * (a network reader, a disk worker) that wants a UNIT activated posts the
 * request instead, and the main thread carries it out at its next check.
 * Posts wait, in the order they were made, in a small queue of by-value
 * records guarded by a mutex. The main thread tests a lock-free count first,
 * so checking an empty queue costs one atomic load.
 *
 * A UNIT has at most one post waiting. Posting it again keeps the first
 * delay and makes the activation absolute (as sim_activate_abs). */

/* Carry out the posts that are waiting when called: take each off the queue,
 * call its activation function, then the UNIT's completion check. A UNIT
 * posted again meanwhile waits for the next call. Returns the number carried
 * out. Safe to call re-entrantly, as an activation function may cancel. */
int sim_aio_update_queue(void);

/* Post an activation of `uptr` by `caller` after `event_time` instructions.
 * Callable from any thread. */
void sim_aio_activate (ACTIVATE_API caller, UNIT *uptr, int32_t event_time);

/* Is a post for `uptr` waiting? If so, and `event_time` is not NULL, it
 * receives the delay posted. */
bool sim_aio_posted_time(const UNIT *uptr, int32_t *event_time);

/* Copy up to `max` waiting posts, oldest first, to `units` and `event_times`
 * and return how many were copied. For SHOW QUEUE. */
size_t sim_aio_pending_events(UNIT **units, int32_t *event_times, size_t max);

/* Simulator thread predicate. */
static inline bool aio_main_thread()
{
#    if defined(SIM_ASYNCH_IO)
    return sim_thread_equal(sim_thread_self(), sim_asynch_main_threadid);
#    else
    return true;
#    endif
}

/* Check if the event check countdown has expired and process events if needed. */
static inline void aio_check_event()
{
#    if defined(SIM_ASYNCH_IO)
    if (0 > --sim_asynch_check) {
        sim_aio_update_queue();
        sim_asynch_check = sim_asynch_inst_latency;
    }
#    endif
}

/* Update the instruction latency penalty from the simulator's instructions/sec. */
static inline void aio_set_interrupt_latency(uint32_t instpersec)
{
#    if defined(SIM_ASYNCH_IO)
    uintmax_t ips = (uintmax_t)instpersec;
    uintmax_t latency = (uintmax_t)sim_asynch_latency;
    const uintmax_t nsec_to_cycles = 1000000000;
    
    sim_asynch_inst_latency = (int32_t)((ips * latency) / nsec_to_cycles);
    if (sim_asynch_inst_latency == 0)
        sim_asynch_inst_latency = 1;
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
