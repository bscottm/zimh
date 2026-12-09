// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Refactored wallclock queue code originally in sim_timer.c.
 */

#if defined(SIM_ASYNCH_CLOCKS) && !defined(SIM_ASYNCH_IO)
#    undef SIM_ASYNCH_CLOCKS
#endif

#include "sim_defs.h"
#include "scp_context.h"
#include "sim_timer.h"

#if defined(SIM_ASYNCH_CLOCKS)
#    include "sim_threads.h"
#    include "simevents/sim_wallclock.h"

sim_atomic_ptr_t sim_wallclock_queue;
sim_atomic_ptr_t sim_wallclock_entry;

sim_thread_t sim_timer_thread;
sim_cond_t sim_timer_startup_cond;
bool sim_timer_thread_running = false;

static bool _sim_wallclock_cancel(UNIT *uptr);
static bool _sim_wallclock_is_active(UNIT *uptr);

/* Nanoseconds per second. */
static const long NSEC_PER_SEC = 1000000000;
/* Microseconds per second. Double. */
static const double USEC_PER_SEC_d = 1000000.0;

/* Normalize the timespec, ensure tv_nsec < 1e9 */
static inline void normalize_timespec(struct timespec *tspec)
{
    while (tspec->tv_nsec >= NSEC_PER_SEC) {
        tspec->tv_nsec -= NSEC_PER_SEC;
        ++tspec->tv_sec;
    }
}
    
/* Compare two timespec-s, a and b. This function copies the timespec stuctures
 * and normalizes them when the tv_nsec member is more than 1e9 nanoseconds.
 *
 * Returns:
 * -1: a < b
 *  0: a == b
 *  1: a > b
 */
static int sim_timespec_compare(const struct timespec *a, const struct timespec *b)
{
    struct timespec a_copy = *a;
    struct timespec b_copy = *b;

    normalize_timespec(&a_copy);
    normalize_timespec(&b_copy);

    if (a_copy.tv_sec < b_copy.tv_sec)
        return -1;

    if (a_copy.tv_sec > b_copy.tv_sec)
        return 1;

    if (a_copy.tv_nsec < b_copy.tv_nsec)
        return -1;

    if (a_copy.tv_nsec > b_copy.tv_nsec)
        return 1;

    return 0;
}

static THREAD_FUNC_DEFN(_timer_thread)
{
    /* Generic thread start signature.
       This implementation does not use every parameter. */
    (void)arg;

    sim_set_io_thread_affinity();
    sim_set_thread_name("Wallclock thread");

    sim_debug(TIMER_DBG_TIM, &sim_timer_dev, "_timer_thread() - starting\n");

    sim_mutex_lock(&sim_timer_lock);
    sim_timer_thread_running = true;
    sim_cond_signal(&sim_timer_startup_cond); /* Signal we're ready to go */

    while (sim_asynch_timer && sim_is_running) {
        struct timespec start_time, stop_time;
        struct timespec due_time;
        double wait_usec;
        int32_t inst_delay;
        double inst_per_sec;
        UNIT *uptr;
        SIM_UNIT_EVENT *tptr, *cptr, *prvptr;

        if ((tptr = (SIM_UNIT_EVENT *) sim_atomic_ptr_get(&sim_wallclock_entry)) != NULL) { /* something to insert in queue? */
            sim_debug(TIMER_DBG_TIM, &sim_timer_dev, "_timer_thread() - timing %s for %s\n",
                      sim_uname(tptr->unit),
                      sim_fmt_secs(tptr->usec_delay / USEC_PER_SEC_d));

            sim_atomic_ptr_put(&sim_wallclock_entry, NULL);

            prvptr = NULL;
            for (cptr = (SIM_UNIT_EVENT *) sim_atomic_ptr_get(&sim_wallclock_queue); cptr != NULL; cptr = cptr->next) {
                if (tptr->due_time < cptr->due_time)
                    break;
                prvptr = cptr;
            }
            if (prvptr == NULL) { /* insert at head */
                tptr->next = sim_wallclock_queue;
                sim_wallclock_queue = tptr;
            } else {
                tptr->next = prvptr->next; /* insert at prvptr */
                prvptr->next = tptr;
            }
        }

        /* determine wait time */
        if (sim_wallclock_queue != NULL) {
            /* due time adjusted by 1/2 a minimal sleep interval */
            /* the goal being to let the last fractional part of the due time */
            /* be done by counting instructions */
            sim_double_to_timespec(&due_time, sim_wallclock_queue->due_time - (((double)sim_idle_rate_ms) * 0.0005));
        } else {
            due_time.tv_sec = 0x7FFFFFFF; /* Sometime when 32 bit time_t wraps */
            due_time.tv_nsec = 0;
        }
        (void)sim_clock_gettime(CLOCK_REALTIME, &start_time);
        wait_usec = floor(USEC_PER_SEC_d * (sim_timespec_to_double(&due_time) - sim_timespec_to_double(&start_time)));
        if (sim_wallclock_queue == NULL)
            sim_debug(TIMER_DBG_TIM, &sim_timer_dev, "_timer_thread() - waiting forever\n");
        else
            sim_debug(TIMER_DBG_TIM, &sim_timer_dev, "_timer_thread() - waiting for %.0f usecs until %.6f for %s\n",
                      wait_usec, sim_wallclock_queue->due_time, sim_uname(sim_wallclock_queue->unit));
        if ((wait_usec <= 0.0) || (0 != sim_cond_timedwait(&sim_timer_wake, &sim_timer_lock, &due_time))) {

            if (sim_wallclock_queue == NULL) /* queue empty? */
                continue;                    /* wait again */
            inst_per_sec = sim_timer_inst_per_sec();

            tptr = sim_wallclock_queue;
            sim_wallclock_queue = tptr->next;
            uptr = tptr->unit;
            free(tptr); /* Free the timer event */

            (void)sim_clock_gettime(CLOCK_REALTIME, &stop_time);
            if (1 != sim_timespec_compare(&due_time, &stop_time))
                inst_delay = 0;
            else
                inst_delay =
                    (int32_t)(inst_per_sec * (sim_timespec_to_double(&due_time) - sim_timespec_to_double(&stop_time)));
            sim_debug(TIMER_DBG_TIM, &sim_timer_dev, "_timer_thread() - slept %.0fms - activating(%s,%d)\n",
                      1000.0 * (sim_timespec_to_double(&stop_time) - sim_timespec_to_double(&start_time)), sim_uname(uptr),
                      inst_delay);
            sim_activate(uptr, inst_delay);
        } else { /* Something wants to adjust the queue since the wait condition was signaled */
        }
    }
    sim_timer_thread_running = false;
    sim_mutex_unlock(&sim_timer_lock);

    sim_debug(TIMER_DBG_TIM, &sim_timer_dev, "_timer_thread() - exiting\n");

    return THREAD_FUNC_RETURN(0);
}
#endif


void sim_wallclock_init()
{
#if defined(SIM_ASYNCH_CLOCKS)
    sim_atomic_ptr_init(&sim_wallclock_queue);
    sim_atomic_ptr_init(&sim_wallclock_entry);
#endif
}

void sim_wallclock_shutdown()
{
#if defined(SIM_ASYNCH_CLOCKS)

    if (sim_timer_thread_running) {
        sim_debug(DBG_TRC, &sim_timer_dev, "sim_stop_timer_services() - stopping\n");

        sim_mutex_lock(&sim_timer_lock);
        sim_cond_signal(&sim_timer_wake);
        sim_mutex_unlock(&sim_timer_lock);
        sim_thread_join(sim_timer_thread, NULL);

        /* Any wallclock queued events are now migrated to the normal event queue */
        while (sim_wallclock_queue != NULL) {
            SIM_UNIT_EVENT *tptr = sim_wallclock_queue;
            UNIT *uptr = tptr->unit;
            double inst_delay_d = tptr->due_gtime - sim_gtime();
            int32_t inst_delay;

            sim_wallclock_queue = tptr->next;
            free(tptr);

            uptr->cancel(uptr);
            if (inst_delay_d < 0.0)
                inst_delay_d = 0.0;
            /* Bound delay to avoid overflow.  */
            /* Long delays are usually canceled before they expire */
            if (inst_delay_d > (double)0x7FFFFFFF)
                inst_delay_d = (double)0x7FFFFFFF;
            inst_delay = (int32_t)inst_delay_d;
            if ((inst_delay == 0) && (inst_delay_d != 0.0))
                inst_delay = 1;              /* Minimum non-zero delay is 1 instruction */
            _sim_activate(uptr, inst_delay); /* queue it now */
        }
    }
#endif
}

void sim_show_wallclock_queue(FILE *st, DEVICE *dptr, UNIT *uptr)
{
    if (!sim_asynch_timer)
        return;

#if defined(SIM_ASYNCH_CLOCKS)
    sim_mutex_lock(&sim_timer_lock);
    const char *tim;
    struct timespec due;
    time_t time_t_due;

    if (sim_wallclock_queue == NULL)
        fprintf(st, "%s wall clock event queue empty\n", sim_name);
    else {
        SIM_UNIT_EVENT *tptr;
        fprintf(st, "%s wall clock event queue status\n", sim_name);
        for (tptr = sim_wallclock_queue; tptr != NULL; tptr = tptr->next) {
            uptr = tptr->unit;
            if ((dptr = find_dev_from_unit(uptr)) != NULL) {
                fprintf(st, "  %s", sim_dname(dptr));
                if (dptr->numunits > 1)
                    fprintf(st, " unit %d", (int32_t)(uptr - dptr->units));
            } else
                fprintf(st, "  Unknown");
            tim = sim_fmt_secs(tptr->usec_delay / USEC_PER_SEC_d);
            sim_double_to_timespec(&due, tptr->due_time);
            time_t_due = (time_t)due.tv_sec;
            {
                char time_buf[16];

                ;
                fprintf(st, " after %s due at %s.%06d\n", tim,
                        sim_timer_format_hms(time_t_due, time_buf, sizeof(time_buf)), (int)(due.tv_nsec / 1000));
            }
        }
    }

    sim_mutex_unlock(&sim_timer_lock);
#endif /* SIM_ASYNCH_CLOCKS */
}

t_stat sim_wallclock_schedule(double usec_delay)
{
#if defined(SIM_ASYNCH_CLOCKS)
    if (sim_asynch_timer && usec_delay > sim_idle_rate_ms * 1000.0) {
        double d_now = sim_timenow_double();
        SIM_UNIT_EVENT *tptr, *cptr, *prvptr;

        /* Allocate and initialize timer event */
        tptr = (SIM_UNIT_EVENT *)calloc(1, sizeof(SIM_UNIT_EVENT));
        if (tptr == NULL)
            return SCPE_MEM;

        tptr->unit = uptr;
        tptr->usec_delay = usec_delay;
        tptr->due_time = d_now + (usec_delay / USEC_PER_SEC_d);
        tptr->due_gtime = sim_gtime() + (sim_timer_inst_per_sec() * (usec_delay / USEC_PER_SEC_d));
        tptr->usecs_remaining = uptr->usecs_remaining;

        uptr->timer_event = tptr;
        uptr->cancel = &_sim_wallclock_cancel; /* bind cleanup method */
        uptr->a_is_active = &_sim_wallclock_is_active;
        if (tmr <= SIM_NTIMERS) {              /* Timer Unit? */
            RTC *rtc = &rtcs[tmr];

            rtc->clock_unit->cancel = &_sim_wallclock_cancel;
            rtc->clock_unit->a_is_active = &_sim_wallclock_is_active;
        }

        sim_debug(DBG_TIM, &sim_timer_dev,
                  "sim_timer_activate_after(%s, %.0f usecs) - queueing wallclock addition at %.6f\n", sim_uname(uptr),
                  usec_delay, tptr->due_time);

        sim_mutex_lock(&sim_timer_lock);
        for (cptr = sim_wallclock_queue, prvptr = NULL; cptr != NULL; cptr = cptr->next) {
            if (tptr->due_time < cptr->due_time)
                break;
            prvptr = cptr;
        }
        if (prvptr == NULL) {                 /* inserting at head */
            if (sim_timer_thread_running) {
                while (sim_wallclock_entry) { /* wait for any prior entry has been digested */
                    sim_debug(DBG_TIM, &sim_timer_dev,
                              "sim_timer_activate_after(%s, %.0f usecs) - queue insert entry %s busy waiting for 1ms\n",
                              sim_uname(uptr), usec_delay, sim_uname(sim_wallclock_entry->unit));
                    sim_mutex_unlock(&sim_timer_lock);
                    sim_os_ms_sleep(1);
                    sim_mutex_lock(&sim_timer_lock);
                }
            }
            sim_wallclock_entry = tptr;
            sim_cond_signal(&sim_timer_wake); /* wake the timer thread to deal with it */
            sim_mutex_unlock(&sim_timer_lock);
            return SCPE_OK;
        } else {                              /* inserting at prvptr */
            tptr->next = prvptr->next;
            prvptr->next = tptr;
            sim_mutex_unlock(&sim_timer_lock);
            return SCPE_OK;
        }
    }
#endif
}
