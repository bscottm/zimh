// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Wallclock event queue, refactored from the asynchronous clock code that
 * was in sim_timer.c. It is always in use: any delay longer than the host's
 * minimum sleep interval waits here.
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
#include "simevents/sim_events.h"
#include "simevents/sim_wallclock.h"
#include "xalloc.h"

/* Microseconds per second. Double. */
static const double USEC_PER_SEC_d = 1000000.0;

/* Nanoseconds per second. The heap is keyed by host time in nanoseconds
 * (sim_timenow_nsec), so that keys compare as exact integers. */
#    define NSEC_PER_SEC 1000000000LL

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

/* Delays up to this long are converted to an instruction count at once.
 * The wallclock queue delivers an event by host time, so the number of
 * instructions that execute before it fires varies from run to run. Device
 * clocks that tick at 10-60 Hz are instruction-counted by their guest
 * software (diagnostics measure them), so they must stay on the direct path;
 * only waits long enough to be wall-clock waits belong here. */
double sim_wallclock_min_usec = SIM_WALLCLOCK_MIN_USEC_DEFAULT;

/* Shortest delay, in microseconds, that waits in the wallclock queue: the
 * larger of sim_wallclock_min_usec and the host's minimum sleep interval. */
static double wallclock_min_usec(void)
{
    double sleep_usec = sim_timer_idle_rate_ms() * 1000.0;

    return (sleep_usec > sim_wallclock_min_usec) ? sleep_usec : sim_wallclock_min_usec;
}

/* Half the host's minimum sleep interval, in nanoseconds. Events this close
 * to being due are activated early and the last fraction of the wait is
 * finished by counting instructions. */
static int64_t lookahead_nsec(void)
{
    return (int64_t)sim_timer_idle_rate_ms() * 500000;
}

/* Convert a count to int64_t, saturating instead of overflowing. */
static int64_t to_int64_sat(double d)
{
    if (!(d > -9.0e18))
        return (d != d) ? 0 : INT64_MIN; /* NaN gives 0 */
    if (d >= 9.0e18)
        return INT64_MAX;
    return (int64_t)d;
}

/* The poll UNIT waits a number of instructions, so it needs the rate at which
 * this simulator is executing them *right now*. The calibrated rate is not
 * reliable for that: before calibration it is an estimate, and in
 * asynchronous mode calibration assumes ticks arrive on time, so a late poll
 * inflates the very rate that made it late. A rate that is too high makes the
 * poll fire late (the ROM self-test of a MicroVAX ran at 1/40th of its
 * estimated rate and took two minutes). A rate that is too low only makes it
 * fire early, find nothing due, and re-arm.
 *
 * So the rate is measured between polls from instruction time and host time,
 * and the calibrated rate is used only when it is the lower of the two. Until a
 * measurement exists the poll runs every UNMEASURED_POLL_INSTR instructions. */
#define UNMEASURED_POLL_INSTR 1000.0
#define MIN_SAMPLE_SECS 0.0005 /* shorter windows are too noisy to trust */

static int64_t sample_time;  /* Host time (ns) of the last rate sample; 0 = none */
static int64_t sample_gtime; /* Instruction time of the last rate sample */
static double measured_rate; /* Instructions/sec between samples; 0 = unknown */

/* Take a rate sample if enough host time has passed since the last one.
 * `now` is host time in nanoseconds. */
static void update_rate(int64_t now)
{
    int64_t gtime = sim_gtime64();

    if (sample_time == 0) {
        sample_time = now;
        sample_gtime = gtime;
    } else if (now - sample_time >= (int64_t)(MIN_SAMPLE_SECS * NSEC_PER_SEC)) {
        measured_rate = (double)(gtime - sample_gtime) * NSEC_PER_SEC / (double)(now - sample_time);
        sample_time = now;
        sample_gtime = gtime;
    }
}

/* Forget the measured rate: instruction time stops while the simulator is not
 * running, so an old sample would read as a rate of nearly zero. */
static void reset_rate(void)
{
    sample_time = 0;
    sample_gtime = 0;
    measured_rate = 0.0;
}

/* Instructions per second to time the poll UNIT with. */
static double poll_rate(void)
{
    double calibrated = sim_timer_inst_per_sec();

    if (measured_rate > 0.0 && (measured_rate < calibrated || calibrated <= 0.0))
        return measured_rate;
    return calibrated;
}

/* Instructions that will execute between `now` and `due_time` (both host
 * nanoseconds) at the current execution rate. Zero if `due_time` has passed. */
static double instructions_until(int64_t due_time, int64_t now)
{
    int64_t nsecs = due_time - now;

    return (nsecs > 0) ? (double)nsecs / NSEC_PER_SEC * poll_rate() : 0.0;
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
    wallclock_heap = sim_event_heap_add(wallclock_heap, ev, WALLCLOCK_INITIAL_CAPACITY);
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

    int64_t now = sim_timenow_nsec();

    update_rate(now);
    inst_delay_d = ceil(instructions_until(root->due_time - lookahead_nsec(), now));
    if (inst_delay_d < 1.0)
        inst_delay_d = 1.0;
    if (measured_rate <= 0.0 && inst_delay_d > UNMEASURED_POLL_INSTR)
        inst_delay_d = UNMEASURED_POLL_INSTR;
    sim_activate_abs(&sim_wallclock_unit, clamp_inst_delay(inst_delay_d));
}

/* Move one due event to the normal queue. The UNIT keeps its place in time:
 * it is activated after the instructions that will execute before its real
 * due time, not immediately. */
static void fire_event(const SIM_UNIT_EVENT *ev, int64_t now)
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
    int64_t now = sim_timenow_nsec();
    int64_t horizon = now + lookahead_nsec();
    SIM_UNIT_EVENT ev;

    (void)uptr;

    update_rate(now);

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

void sim_wallclock_init(void)
{
    sim_dispose_event_heap(wallclock_heap);
    wallclock_heap = NULL;
    reset_rate();
    memset(&sim_wallclock_unit, 0, sizeof(sim_wallclock_unit));
    sim_wallclock_unit.action = &wallclock_poll_svc;
    sim_wallclock_unit.flags = UNIT_IDLE;
}

void sim_wallclock_shutdown(void)
{
    SIM_UNIT_EVENT ev;

    sim_cancel(&sim_wallclock_unit);
    reset_rate();

    /* Any wallclock queued events are now migrated to the normal event queue */
    while (wallclock_heap != NULL && sim_pop_event(wallclock_heap, &ev) != NULL) {
        UNIT *uptr = ev.unit;
        int64_t inst_left = ev.due_gtime - sim_gtime64();
        int32_t inst_delay;

        unbind_hooks(uptr);
        /* Bound delay to avoid overflow.  */
        /* Long delays are usually canceled before they expire */
        if (inst_left < 0)
            inst_delay = 0;
        else
            inst_delay = (inst_left > INT32_MAX) ? INT32_MAX : (int32_t)inst_left;
        _sim_activate(uptr, inst_delay); /* queue it now */
    }
}

bool sim_wallclock_find(const UNIT *uptr, SIM_UNIT_EVENT *ev)
{
    return wallclock_heap != NULL && sim_event_find(wallclock_heap, uptr, ev);
}

void sim_show_wallclock_queue(FILE *st, DEVICE *dptr, UNIT *uptr)
{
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
        due.tv_sec = (time_t)(tptr->due_time / NSEC_PER_SEC);
        due.tv_nsec = (long)(tptr->due_time % NSEC_PER_SEC);
        fprintf(st, " after %s due at %s.%06d\n", sim_fmt_secs(tptr->usec_delay / USEC_PER_SEC_d),
                sim_timer_format_hms((time_t)due.tv_sec, time_buf, sizeof(time_buf)), (int)(due.tv_nsec / 1000));
    }
    free(events);
}

bool sim_wallclock_schedule(UNIT *uptr, double usec_delay, t_stat *stat)
{
    if (usec_delay > wallclock_min_usec()) {
        int64_t now = sim_timenow_nsec();
        double secs = usec_delay / USEC_PER_SEC_d;
        SIM_UNIT_EVENT ev = {0};

        ev.unit = uptr;
        ev.usec_delay = usec_delay;
        ev.due_time = now + to_int64_sat(usec_delay * 1000.0);
        /* Rounded up, so a delay of under one instruction is still one */
        ev.due_gtime = sim_gtime64() + to_int64_sat(ceil(sim_timer_inst_per_sec() * secs));
        ev.usecs_remaining = uptr->usecs_remaining;

        wallclock_insert(&ev);

        sim_debug(TIMER_DBG_TIM, &sim_timer_dev,
                  "sim_timer_activate_after(%s, %.0f usecs) - queueing wallclock addition at %.6f\n", sim_uname(uptr),
                  usec_delay, (double)ev.due_time / NSEC_PER_SEC);

        bind_hooks(uptr);
        /* Only a new earliest event changes when the poll UNIT must fire. */
        if (sim_pending_event(wallclock_heap)->unit == uptr)
            arm_poll();
        *stat = SCPE_OK;
        return true;
    }
    return false;
}
