// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Wallclock event queue, refactored from the SIM_ASYNCH_CLOCKS code that was
 * in sim_timer.c.
 *
 * A UNIT scheduled for a long, host-time delay is not converted to an
 * instruction count right away, because the execution rate drifts while the
 * delay elapses. Instead it waits in a min-heap ordered by wall-clock due
 * time. A single internal "poll" UNIT lives in the normal instruction-count
 * event queue, timed to just before the earliest due event. When the poll UNIT
 * fires it moves every event that is due onto the normal queue, converting the
 * remaining wall-clock time to instructions at the current execution rate, and
 * then re-arms itself for the next event.
 *
 * This replaces a dedicated timer thread. Scheduling (sim_timer_activate_after)
 * and cancelling (sim_cancel) are main-thread operations, and the poll UNIT is
 * an ordinary event, so all of this code runs on the main thread and the heap
 * needs no lock.
 */

#include <math.h>
#include <stdbool.h>
#include <stdlib.h>
#include <string.h>

#include "sim_defs.h"
#include "scp_context.h"
#include "scp_unit.h"
#include "sim_timer.h"
#include "sim_timer_internal.h"
#include "simevents/sim_wallclock.h"
#include "xalloc.h"

#if defined(SIM_ASYNCH_CLOCKS)

/* Microseconds per second. Double. */
static const double USEC_PER_SEC_d = 1000000.0;

/* Initial heap capacity; the heap doubles when it fills. */
#    define WALLCLOCK_INITIAL_CAPACITY 32

/* Longest instruction delay a UNIT can be activated with. */
#    define MAX_INST_DELAY ((double)0x7FFFFFFF)

static SIM_EVENT_HEAP *wallclock_heap; /* Pending wallclock events, or NULL */

static t_stat wallclock_poll_svc(UNIT *uptr);
static bool wallclock_cancel(UNIT *uptr);
static bool wallclock_is_active(UNIT *uptr);

/* The poll UNIT and the internal device that gives it a name. */
static UNIT sim_wallclock_unit;

DEVICE sim_wallclock_dev = {"INT-WALLCLOCK", &sim_wallclock_unit, NULL, NULL, 1, 0, 0, 0, 0, 0, NULL, NULL, NULL, NULL,
                            NULL,            NULL,                NULL, DEV_NOSAVE};

/* Half the host's minimum sleep interval, in seconds. Events this close to
 * being due are activated early and the last fraction of the wait is
 * finished by counting instructions. */
static double lookahead_secs(void)
{
    return ((double)sim_idle_rate_ms) * 0.0005;
}

/* Instructions that will execute between `now` and `due_time` (both in host
 * seconds) at the current execution rate. Zero if `due_time` has passed. */
static double instructions_until(double due_time, double now)
{
    double secs = due_time - now;

    return (secs > 0.0) ? secs * sim_timer_inst_per_sec() : 0.0;
}

/* Clamp an instruction count into the range a UNIT can be activated with. */
static int32_t clamp_inst_delay(double inst_delay_d)
{
    if (inst_delay_d > MAX_INST_DELAY)
        inst_delay_d = MAX_INST_DELAY;
    return (int32_t)inst_delay_d;
}

/* The clock assist state whose calibrated-timer UNIT is `uptr`, or NULL if
 * `uptr` is not a clock assist UNIT or has no registered clock UNIT. */
static RTC *rtc_for_timer_unit(const UNIT *uptr)
{
    for (int tmr = 0; tmr <= SIM_NTIMERS; tmr++) {
        if (rtcs[tmr].timer_unit == uptr && rtcs[tmr].clock_unit != NULL)
            return &rtcs[tmr];
    }
    return NULL;
}

/* A clock UNIT is scheduled through its related clock assist UNIT. Map a
 * registered clock UNIT to that timer UNIT; any other UNIT maps to itself. */
static UNIT *timer_unit_for(UNIT *uptr)
{
    for (int tmr = 0; tmr <= SIM_NTIMERS; tmr++) {
        if (rtcs[tmr].clock_unit == uptr)
            return &sim_timer_units[tmr];
    }
    return uptr;
}

/* Route sim_cancel and sim_is_active for `uptr` (and its clock UNIT, if it is
 * a clock assist UNIT) to this queue while it has a pending event. */
static void bind_hooks(UNIT *uptr)
{
    RTC *rtc = rtc_for_timer_unit(uptr);

    uptr->cancel = &wallclock_cancel;
    uptr->a_is_active = &wallclock_is_active;
    if (rtc != NULL) {
        rtc->clock_unit->cancel = &wallclock_cancel;
        rtc->clock_unit->a_is_active = &wallclock_is_active;
    }
}

/* Undo bind_hooks once `uptr` no longer has a pending event. */
static void unbind_hooks(UNIT *uptr)
{
    RTC *rtc = rtc_for_timer_unit(uptr);

    uptr->cancel = NULL;
    uptr->a_is_active = NULL;
    if (rtc != NULL) {
        rtc->clock_unit->cancel = NULL;
        rtc->clock_unit->a_is_active = NULL;
    }
}

/* Add an event, creating the heap on first use and doubling it when full. */
static void wallclock_insert(const SIM_UNIT_EVENT *ev)
{
    if (wallclock_heap == NULL)
        wallclock_heap = sim_event_heap(WALLCLOCK_INITIAL_CAPACITY);

    if (!sim_event_insert(wallclock_heap, ev)) {
        /* Full. Doubling always leaves room, so the retry cannot fail. */
        wallclock_heap = sim_event_heap_resize(wallclock_heap, wallclock_heap->capacity * 2);
        (void)sim_event_insert(wallclock_heap, ev);
    }
}

/* Time the poll UNIT to the earliest pending event, or stop it when the queue
 * is empty. The poll fires `lookahead_secs()` before the event is due. It is
 * always at least one instruction away, so a poll that finds nothing due
 * cannot spin: a due event would have been drained, and anything left is
 * strictly later than the lookahead horizon. */
static void arm_poll(void)
{
    const SIM_UNIT_EVENT *root = sim_pending_event(wallclock_heap);
    double inst_delay_d;

    if (root == NULL) {
        sim_cancel(&sim_wallclock_unit);
        return;
    }

    inst_delay_d = ceil(instructions_until(root->due_time - lookahead_secs(), sim_timenow_double()));
    if (inst_delay_d < 1.0)
        inst_delay_d = 1.0;
    sim_activate_abs(&sim_wallclock_unit, clamp_inst_delay(inst_delay_d));
}

/* Move one due event to the normal queue. The UNIT keeps its place in time:
 * it is activated after the instructions that will execute before its real
 * due time, not immediately. */
static void fire_event(const SIM_UNIT_EVENT *ev, double now)
{
    UNIT *uptr = ev->unit;
    int32_t inst_delay = clamp_inst_delay(instructions_until(ev->due_time, now));

    unbind_hooks(uptr);
    sim_debug(TIMER_DBG_TIM, &sim_timer_dev, "wallclock - activating(%s,%d) after %s\n", sim_uname(uptr), inst_delay,
              sim_fmt_secs(ev->usec_delay / USEC_PER_SEC_d));
    sim_activate(uptr, inst_delay);
}

/* Poll UNIT service routine: activate every event that is due, then re-arm.
 * Activating a UNIT can schedule new wallclock events, so the root is re-read
 * on every pass. */
static t_stat wallclock_poll_svc(UNIT *uptr)
{
    double now = sim_timenow_double();
    double horizon = now + lookahead_secs();
    SIM_UNIT_EVENT ev;

    (void)uptr;

    for (;;) {
        const SIM_UNIT_EVENT *root = sim_pending_event(wallclock_heap);

        if (root == NULL || root->due_time > horizon)
            break;
        sim_pop_event(wallclock_heap, &ev);
        fire_event(&ev, now);
    }

    arm_poll();
    return SCPE_OK;
}

/* UNIT::cancel hook: drop the pending wallclock event for `uptr`, or for its
 * clock assist UNIT if `uptr` is a registered clock UNIT. Returns true if an
 * event was cancelled. */
static bool wallclock_cancel(UNIT *uptr)
{
    UNIT *timer_unit = timer_unit_for(uptr);

    sim_aio_update_queue();
    if (wallclock_heap == NULL || !sim_event_cancel(wallclock_heap, timer_unit, NULL))
        return false;

    sim_debug(TIMER_DBG_QUEUE, &sim_timer_dev, "Canceled Timer Event for %s\n", sim_uname(timer_unit));
    unbind_hooks(timer_unit);
    arm_poll(); /* The earliest event may have changed, or none may remain. */
    return true;
}

/* UNIT::a_is_active hook: does `uptr`, or its clock assist UNIT if `uptr` is
 * a registered clock UNIT, have a pending wallclock event? */
static bool wallclock_is_active(UNIT *uptr)
{
    SIM_UNIT_EVENT ev;

    return wallclock_heap != NULL && sim_event_find(wallclock_heap, timer_unit_for(uptr), &ev);
}

#endif /* defined(SIM_ASYNCH_CLOCKS) */

void sim_wallclock_init(void)
{
#if defined(SIM_ASYNCH_CLOCKS)
    sim_dispose_event_heap(wallclock_heap);
    wallclock_heap = NULL;
    memset(&sim_wallclock_unit, 0, sizeof(sim_wallclock_unit));
    sim_wallclock_unit.action = &wallclock_poll_svc;
    sim_wallclock_unit.flags = UNIT_IDLE;
#endif
}

void sim_wallclock_shutdown(void)
{
#if defined(SIM_ASYNCH_CLOCKS)
    SIM_UNIT_EVENT ev;

    sim_cancel(&sim_wallclock_unit);

    /* Any wallclock queued events are now migrated to the normal event queue */
    while (wallclock_heap != NULL && sim_pop_event(wallclock_heap, &ev) != NULL) {
        UNIT *uptr = ev.unit;
        double inst_delay_d = ev.due_gtime - sim_gtime();
        int32_t inst_delay;

        unbind_hooks(uptr);
        if (inst_delay_d < 0.0)
            inst_delay_d = 0.0;
        /* Bound delay to avoid overflow.  */
        /* Long delays are usually canceled before they expire */
        inst_delay = clamp_inst_delay(inst_delay_d);
        if ((inst_delay == 0) && (inst_delay_d != 0.0))
            inst_delay = 1;              /* Minimum non-zero delay is 1 instruction */
        _sim_activate(uptr, inst_delay); /* queue it now */
    }
#endif
}

bool sim_wallclock_find(const UNIT *uptr, SIM_UNIT_EVENT *ev)
{
#if defined(SIM_ASYNCH_CLOCKS)
    return wallclock_heap != NULL && sim_event_find(wallclock_heap, uptr, ev);
#else
    (void)uptr;
    (void)ev;
    return false;
#endif
}

void sim_show_wallclock_queue(FILE *st, DEVICE *dptr, UNIT *uptr)
{
    if (!sim_asynch_timer)
        return;

#if defined(SIM_ASYNCH_CLOCKS)
    size_t count = (wallclock_heap != NULL) ? sim_event_count(wallclock_heap) : 0;

    if (count == 0) {
        fprintf(st, "%s wall clock event queue empty\n", sim_name);
        return;
    }

    SIM_UNIT_EVENT *events = (SIM_UNIT_EVENT *)xcalloc(count, sizeof(*events));

    count = sim_event_sorted(wallclock_heap, events, count);
    fprintf(st, "%s wall clock event queue status\n", sim_name);
    for (size_t i = 0; i < count; i++) {
        const SIM_UNIT_EVENT *tptr = &events[i];
        struct timespec due;
        char time_buf[16];

        uptr = tptr->unit;
        if ((dptr = find_dev_from_unit(uptr)) != NULL) {
            fprintf(st, "  %s", sim_dname(dptr));
            if (dptr->numunits > 1)
                fprintf(st, " unit %d", (int32_t)(uptr - dptr->units));
        } else
            fprintf(st, "  Unknown");
        sim_double_to_timespec(&due, tptr->due_time);
        fprintf(st, " after %s due at %s.%06d\n", sim_fmt_secs(tptr->usec_delay / USEC_PER_SEC_d),
                sim_timer_format_hms((time_t)due.tv_sec, time_buf, sizeof(time_buf)), (int)(due.tv_nsec / 1000));
    }
    free(events);
#else
    (void)dptr;
    (void)uptr;
#endif /* SIM_ASYNCH_CLOCKS */
}

bool sim_wallclock_schedule(UNIT *uptr, double usec_delay, t_stat *stat)
{
#if defined(SIM_ASYNCH_CLOCKS)
    if (sim_asynch_timer && usec_delay > sim_idle_rate_ms * 1000.0) {
        double d_now = sim_timenow_double();
        double secs = usec_delay / USEC_PER_SEC_d;
        SIM_UNIT_EVENT ev = {0};

        ev.unit = uptr;
        ev.usec_delay = usec_delay;
        ev.due_time = d_now + secs;
        ev.due_gtime = sim_gtime() + (sim_timer_inst_per_sec() * secs);
        ev.usecs_remaining = uptr->usecs_remaining;

        wallclock_insert(&ev);

        sim_debug(TIMER_DBG_TIM, &sim_timer_dev,
                  "sim_timer_activate_after(%s, %.0f usecs) - queueing wallclock addition at %.6f\n", sim_uname(uptr),
                  usec_delay, ev.due_time);

        bind_hooks(uptr);
        /* Only a new earliest event changes when the poll UNIT must fire. */
        if (sim_pending_event(wallclock_heap)->unit == uptr)
            arm_poll();
        *stat = SCPE_OK;
        return true;
    }
#else
    (void)uptr;
    (void)usec_delay;
    (void)stat;
#endif
    return false;
}
