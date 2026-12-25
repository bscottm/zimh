// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include "sim_defs.h"
#include "simevents/sim_burst.h"

/* Event queue package

        sim_activate            add entry to event queue
        sim_activate_abs        add entry to event queue even if event already scheduled
        sim_activate_notbefore  add entry to event queue even if event already scheduled
                                but not before the specified time
        sim_activate_after      add entry to event queue after a specified amount of wall time
        sim_cancel              remove entry from event queue
        sim_process_event       process entries on event queue
        sim_is_active           see if entry is on event queue
        sim_activate_time       return time until activation
        sim_gtime               return global time
        sim_grtime              return global time, 32-bit with rollover
        sim_qcount              return event queue entry count

   Events are set up by queueing a unit data structure to the event
   queue with a timeout (in simulator units, relative to the current
   time).  Each simulator 'times' these events by counting down its
   burst count (sim_burst_consume and friends in scp.h) once per
   instruction.  When the burst expires the simulator calls
   sim_process_event, which runs every event that is now due and starts
   the next burst, one that ends when the earliest event falls due.

   The queue is a min-heap keyed on ABSOLUTE instruction time, in
   event_queue.c; sim_events.h describes how time is derived from the
   burst.  Events with equal due times run in activation order.

   This file reads UNIT fields that follow the t_addr members, so it
   must be built once per simulator variant (see sim_events.h and
   projects/unit_layout_dependency.md).

   sim_process_event - process event

   Inputs:
        none
   Outputs:
        reason  =       reason code returned by any event processor,
                        or 0 (SCPE_OK) if no exceptions
*/

t_stat sim_process_event(void)
{
    UNIT *uptr;
    t_stat reason = SCPE_OK;
    t_stat bare_reason;

    if (stop_cpu) { /* stop CPU? */
        stop_cpu = false;
        return SCPE_STOP;
    }
    if (!sim_burst_expired()) {
        sim_debug(SIM_DBG_EVENT, &sim_scp_dev, "Interval not yet expired: %d\n", sim_burst_left());
        return SCPE_OK;
    }
    if (sim_unit_eventq_head() == NULL) { /* queue empty? */
        sim_eventq_rearm();               /* start a new idle burst */
        sim_debug(SIM_DBG_EVENT, &sim_scp_dev, "Queue Empty New Interval = %d\n", sim_burst_left());
        return SCPE_OK;
    }
    sim_processing_event = true;
    /* The countdown has expired, possibly some time ago (the burst count is   */
    /* negative when a check was late). Time is exact either way, so every     */
    /* event that is now due fires, in due order, however late the check was.  */
    /* An event queued by one of these services that is already due fires too. */
    while ((uptr = sim_eventq_pop_due()) != NULL) { /* next due event? */
#if defined(SIM_ASYNCH_IO)
        if (sim_eventq_popped_posted() && uptr->a_check_completion != NULL) {
            /* A worker thread finished: run the completion on this thread. If
               that queued the UNIT again, this was only the wake-up call and the
               action waits for the time the completion chose. */
            sim_debug(SIM_DBG_EVENT, &sim_scp_dev, "Completion check for %s\n", sim_uname(uptr));
            uptr->a_check_completion(uptr);
            if (sim_eventq_is_queued(uptr))
                continue;
        }
#endif
        AIO_EVENT_BEGIN(uptr);
        if (uptr->usecs_remaining) {
            sim_debug(SIM_DBG_EVENT, &sim_scp_dev, "Requeueing %s after %.0f usecs\n", sim_uname(uptr),
                      uptr->usecs_remaining);
            reason = sim_timer_activate_after(uptr, uptr->usecs_remaining);
        } else {
            sim_debug(SIM_DBG_EVENT, &sim_scp_dev, "Processing Event for %s\n", sim_uname(uptr));
            if (uptr->action != NULL)
                reason = uptr->action(uptr);
            else
                reason = SCPE_OK;
        }
        AIO_EVENT_COMPLETE(uptr, reason);
        bare_reason = SCPE_BARE_STATUS(reason);
        if ((bare_reason != SCPE_OK) && /* Provide context for unexpected errors */
            (bare_reason >= SCPE_BASE) && (bare_reason != SCPE_EXPECT) && (bare_reason != SCPE_REMOTE) &&
            (bare_reason != SCPE_MTRLNT) && (bare_reason != SCPE_STOP) && (bare_reason != SCPE_STEP) &&
            (bare_reason != SCPE_RUNTIME) && (bare_reason != SCPE_EXIT)) {
            if (bare_reason == SCPE_UNATT)
                sim_messagef(reason, "\nUnexpected I/O error while processing event for %s - %s\n", sim_uname(uptr),
                             sim_error_text(reason));
            else
                sim_messagef(reason,
                             "\nUnexpected internal error while processing event for %s which returned %d - %s\n",
                             sim_uname(uptr), reason, sim_error_text(reason));
        }
        if ((reason != SCPE_OK) || stop_cpu) /* stop processing events? */
            break;
    }
    sim_eventq_rearm();                      /* nothing due (or stopped): start the next burst */

    if (sim_unit_eventq_head() == NULL) {    /* queue empty? */
        sim_debug(SIM_DBG_EVENT, &sim_scp_dev, "Processing Queue Complete New Interval = %d\n", sim_burst_left());
    } else
        sim_debug(SIM_DBG_EVENT, &sim_scp_dev, "Processing Queue Complete New Interval = %d(%s)\n", sim_burst_left(),
                  sim_uname(sim_unit_eventq_head()));

    if ((reason == SCPE_OK) && stop_cpu) {
        stop_cpu = false;
        reason = SCPE_STOP;
    }
    sim_processing_event = false;
    return reason;
}

/* sim_activate - activate (queue) event

   Inputs:
        uptr    =       pointer to unit
        event_time =    relative timeout
   Outputs:
        reason  =       result (SCPE_OK if ok)
*/

t_stat sim_activate(UNIT *uptr, int32_t event_time)
{
    if (uptr->dynflags & UNIT_TMR_UNIT)
        return sim_timer_activate(uptr, event_time);
    return _sim_activate(uptr, event_time);
}

t_stat _sim_activate(UNIT *uptr, int32_t event_time)
{
    if (aio_main_thread()) {
        if (sim_is_active(uptr)) /* already active? */
            return SCPE_OK;

        sim_debug(SIM_DBG_ACTIVATE, &sim_scp_dev, "Activating %s delay=%d\n", sim_uname(uptr), event_time);

        sim_eventq_insert(uptr, event_time);
    } else
        sim_aio_post(uptr, event_time, SIM_POST_ACTIVATE);

    return SCPE_OK;
}

/* sim_activate_abs - activate (queue) event even if event already scheduled

   Inputs:
        uptr    =       pointer to unit
        event_time =    relative timeout
   Outputs:
        reason  =       result (SCPE_OK if ok)
*/

t_stat sim_activate_abs(UNIT *uptr, int32_t event_time)
{
    t_stat retval = SCPE_OK;

    if (aio_main_thread()) {
        sim_cancel(uptr);
        retval = _sim_activate(uptr, event_time);
    } else
        sim_aio_post(uptr, event_time, SIM_POST_ABS);

    return retval;
}

/* sim_activate_notbefore - activate (queue) event even if event already scheduled
                            but not before the specified time

   Inputs:
        uptr    =       pointer to unit
        rtime   =       relative timeout
   Outputs:
        reason  =       result (SCPE_OK if ok)
*/

t_stat sim_activate_notbefore(UNIT *uptr, int32_t rtime)
{
    uint32_t rtimenow, urtime = (uint32_t)rtime;
    t_stat retval = SCPE_OK;

    if (aio_main_thread()) {
        sim_cancel(uptr);
        rtimenow = sim_grtime();
        sim_cancel(uptr);
        if (0x80000000 <= urtime - rtimenow)
            retval = _sim_activate(uptr, 0);
        else
            retval = sim_activate(uptr, urtime - rtimenow);
    } else
        sim_aio_post(uptr, rtime, SIM_POST_NOTBEFORE);

    return retval;
}

/* sim_activate_after - activate (queue) event

   Inputs:
        uptr    =       pointer to unit
        usec_delay =    relative timeout (in microseconds)
   Outputs:
        reason  =       result (SCPE_OK if ok)
*/

t_stat sim_activate_after_abs(UNIT *uptr, uint32_t usec_delay)
{
    return _sim_activate_after_abs(uptr, (double)usec_delay);
}

t_stat sim_activate_after_abs_d(UNIT *uptr, double usec_delay)
{
    return _sim_activate_after_abs(uptr, usec_delay);
}

t_stat _sim_activate_after_abs(UNIT *uptr, double usec_delay)
{
    aio_in_main_thread(uptr); /* Can't call asynchronously */
    if (usec_delay < 0.0)
        return sim_timer_activate_after(uptr, usec_delay);
    sim_cancel(uptr);
    return _sim_activate_after(uptr, usec_delay);
}

t_stat sim_activate_after(UNIT *uptr, uint32_t usec_delay)
{
    return _sim_activate_after(uptr, (double)usec_delay);
}

t_stat sim_activate_after_d(UNIT *uptr, double usec_delay)
{
    return _sim_activate_after(uptr, usec_delay);
}

t_stat _sim_activate_after(UNIT *uptr, double usec_delay)
{
    aio_in_main_thread(uptr); /* Can't call asynchronously */
    if (sim_is_active(uptr))  /* already active? */
        return SCPE_OK;
    return sim_timer_activate_after(uptr, usec_delay);
}

/* sim_cancel - cancel (dequeue) event

   Inputs:
        uptr    =       pointer to unit
   Outputs:
        reason  =       result (SCPE_OK if ok)

*/

t_stat sim_cancel(UNIT *uptr)
{
    t_stat cancel_status;

    aio_in_main_thread(uptr);
    if (sim_timer_coschedule_cancel(uptr))
        return SCPE_OK;
    if ((uptr->cancel) && uptr->cancel(uptr))
        return SCPE_OK;
    if (uptr->dynflags & UNIT_TMR_UNIT) {
        cancel_status = sim_timer_cancel(uptr);
        if (cancel_status != SCPE_OK)
            return cancel_status;
    }
    AIO_CANCEL(uptr);
    if (sim_unit_eventq_head() == NULL)
        return SCPE_OK;
    if (!sim_is_active(uptr))
        return SCPE_OK;
    sim_debug(SIM_DBG_EVENT, &sim_scp_dev, "Canceling Event for %s\n", sim_uname(uptr));
    (void)sim_eventq_remove(uptr);
    uptr->usecs_remaining = 0;
    if (uptr->event_queued) {
        sim_printf("Cancel failed for %s\n", sim_uname(uptr));
        if (sim_deb)
            fclose(sim_deb);
        abort();
    }
    return SCPE_OK;
}

/* sim_cancel_all_events - cancel (dequeue) every queued event */

void sim_cancel_all_events(void)
{
    UNIT *uptr;

    while ((uptr = sim_unit_eventq_head()) != NULL)
        sim_cancel(uptr);
}

/* sim_is_active - test for entry in queue

   Inputs:
        uptr    =       pointer to unit
   Outputs:
        result =        true if unit is busy, false inactive
*/

bool sim_is_active(UNIT *uptr)
{
    aio_in_main_thread(uptr);
    return (sim_eventq_is_queued(uptr) || sim_timer_is_coscheduled(uptr) || unit_has_aio_pending(uptr) ||
            ((uptr->dynflags & UNIT_TMR_UNIT) && sim_timer_is_active(uptr)));
}

/* sim_activate_time - return activation time

   Inputs:
        uptr    =       pointer to unit
   Outputs:
        result =        absolute activation time + 1, 0 if inactive
*/

int32_t _sim_activate_queue_time(UNIT *uptr)
{
    int64_t remaining;

    if (!sim_eventq_remaining(uptr, &remaining))
        return 0;
    if (remaining < 0)
        remaining = 0; /* overdue counts as due now */
    else if (remaining > INT32_MAX - 1)
        remaining = INT32_MAX - 1;
    return (int32_t)remaining + 1;
}

int32_t _sim_activate_time(UNIT *uptr)
{
    int32_t accum = _sim_activate_queue_time(uptr);

    if (accum)
        return accum + (int32_t)((uptr->usecs_remaining * sim_timer_inst_per_sec()) / 1000000.0);
    return 0;
}

int32_t sim_activate_time(UNIT *uptr)
{
    int32_t accum;

    aio_in_main_thread(uptr);
    accum = _sim_timer_activate_time(uptr);
    if (accum >= 0)
        return accum;
    return _sim_activate_time(uptr);
}

double sim_activate_time_usecs(UNIT *uptr)
{
    double result;

    aio_in_main_thread(uptr);
    result = sim_timer_activate_time_usecs(uptr); /* handles every active UNIT, queued or not */
    return (result >= 0) ? result : 0.0;          /* negative: not active */
}

/* sim_gtime64 - return global time, exact
   sim_gtime - return global time as a double
   sim_grtime - return global time with rollover

   Inputs: none
   Outputs:
        time    =       global time
*/

int64_t sim_gtime64(void)
{
    return sim_eventq_time();
}

double sim_gtime(void)
{
    return (double)sim_eventq_time();
}

uint32_t sim_grtime(void)
{
    return sim_eventq_rtime();
}

/* sim_qcount - return queue entry count

   Inputs: none
   Outputs:
        count   =       number of entries on the queue
*/

int32_t sim_qcount(void)
{
    return (int32_t)sim_eventq_count();
}
