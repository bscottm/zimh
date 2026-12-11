// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Unit tests for the wallclock event queue (src/simevents/wallclock.c).
 *
 * It exercises the real queue: scheduling, cancelling, the poll UNIT,
 * shutdown migration and SHOW output.
 *
 * Host time is scripted through the sim_time hooks and the execution rate is
 * fixed at 10000 instructions/second by a calibrated 100Hz clock, so every
 * expected delay below can be computed by hand. Expected instruction counts
 * are compared with a small tolerance because the delays pass through
 * floating point.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_cmocka.h"

#include "scp.h"
#include "sim_defs.h"
#include "sim_tempfile.h"
#include "sim_time.h"
#include "sim_timer.h"
#include "sim_timer_internal.h"
#include "simevents/sim_wallclock.h"
#include "test_scp_fixture.h"
#include "test_simh_personality.h"
#include "test_support.h"

#if defined(CMOCKA_VERSION_MAJOR) && CMOCKA_VERSION_MAJOR >= 2
#    define sim_assert_int_in_range(val, min, max) assert_int_in_range((val), (min), (max))
#    define sim_assert_uint_in_range(val, min, max) assert_uint_in_range((val), (min), (max))
#else
#    define sim_assert_int_in_range(val, min, max) assert_in_range((val), (min), (max))
#    define sim_assert_uint_in_range(val, min, max) assert_in_range((val), (min), (max))
#endif

#define NUM_TARGET_UNITS 40
#define BASE_MSEC 1024000u /* 1024.0 s: exactly representable as a double */
#define BASE_SECS 1024.0
#define INST_PER_SEC 10000.0

struct wallclock_fixture {
    DEVICE clock_device;
    DEVICE target_device;
    DEVICE solo_device; /* a one-unit device, which SHOW names without a unit */
    DEVICE *devices[4];
    UNIT clock_unit;
    UNIT solo_unit;
    UNIT target_units[NUM_TARGET_UNITS];
};

static struct wallclock_fixture *fixture;
static uint64_t host_msec;
static uint32_t host_step_msec;
static int service_calls;
static size_t service_order[NUM_TARGET_UNITS];

/* Scripted host clock: advances by host_step_msec on every read. */
static int host_clock_stub(int clock_id, struct timespec *tp)
{
    (void)clock_id;

    host_msec += host_step_msec;
    tp->tv_sec = (time_t)(host_msec / 1000u);
    tp->tv_nsec = (long)((host_msec % 1000u) * 1000000u);
    return 0;
}

/* Scripted host sleep: returns immediately. */
static int host_sleep_stub(const struct timespec *req, struct timespec *rem)
{
    (void)req;

    if (rem != NULL) {
        rem->tv_sec = 0;
        rem->tv_nsec = 0;
    }
    return 0;
}

/* Record which target unit was serviced, and in what order. */
static t_stat recording_svc(UNIT *uptr)
{
    if (service_calls < NUM_TARGET_UNITS)
        service_order[service_calls] = (size_t)(uptr - fixture->target_units);
    ++service_calls;
    return SCPE_OK;
}

/* A do-nothing service routine for the clock unit. */
static t_stat clock_svc(UNIT *uptr)
{
    (void)uptr;
    return SCPE_OK;
}

/* Move scripted host time forward, with the instructions a simulator running
 * at INST_PER_SEC would execute meanwhile. The countdown is then left expired
 * (as a CPU leaves it when it forces an event check), so the next
 * sim_process_event() runs the earliest event even when it is not yet due. */
static void advance_host_msec(uint64_t msec)
{
    host_msec += msec;
    sim_interval = sim_interval - (int32_t)(msec * (uint64_t)(INST_PER_SEC / 1000.0));
    if (sim_interval > 0)
        sim_interval = 0;
}

/* Give the poll timing a measured rate of INST_PER_SEC: arm the poll, run
 * 1ms of host time and 10 instructions, and arm it again. Everything is then
 * cancelled and host time is back at BASE_MSEC. */
static void measure_execution_rate(void)
{
    UNIT *later = &fixture->target_units[NUM_TARGET_UNITS - 1];
    UNIT *sooner = &fixture->target_units[NUM_TARGET_UNITS - 2];
    t_stat stat;

    host_msec = BASE_MSEC - 1;
    assert_true(sim_wallclock_schedule(later, 9000000.0, &stat));
    host_msec = BASE_MSEC;
    sim_interval = sim_interval - 10;
    assert_true(sim_wallclock_schedule(sooner, 8000000.0, &stat));
    assert_int_equal(sim_cancel(sooner), SCPE_OK);
    assert_int_equal(sim_cancel(later), SCPE_OK);
}

/* Build a calibrated 100Hz clock plus a 40-unit target device, with host time
 * scripted at BASE_MSEC and the idle (minimum sleep) interval at 10ms. */
static int setup_wallclock_fixture(void **state)
{
    UNIT *units;

    (void)state;

    sim_time_reset_test_hooks();
    sim_timer_reset_test_state();
    sim_is_running = false;
    sim_set_rom_delay_factor(1);
    service_calls = 0;

    fixture = calloc(1, sizeof(*fixture));
    assert_non_null(fixture);
    units = fixture->target_units;

    simh_test_init_device_unit(&fixture->clock_device, &fixture->clock_unit, "CLK", "CLK0", 0, 0, 8, 1);
    simh_test_init_device_unit(&fixture->target_device, units, "TMR", "TMR0", 0, 0, 8, 1);
    fixture->target_device.numunits = NUM_TARGET_UNITS;
    for (size_t i = 1; i < NUM_TARGET_UNITS; i++)
        units[i] = units[0];
    for (size_t i = 0; i < NUM_TARGET_UNITS; i++)
        units[i].action = recording_svc;
    simh_test_init_device_unit(&fixture->solo_device, &fixture->solo_unit, "SOLO", "SOLO0", 0, 0, 8, 1);
    fixture->clock_unit.action = clock_svc;
    fixture->solo_unit.action = clock_svc;
    fixture->devices[0] = &fixture->clock_device;
    fixture->devices[1] = &fixture->target_device;
    fixture->devices[2] = &fixture->solo_device;
    fixture->devices[3] = NULL;

    assert_int_equal(simh_test_install_devices("zimh-unit-sim-wallclock", fixture->devices), 0);

    host_msec = 0;
    host_step_msec = 1;
    sim_time_set_test_hooks(host_clock_stub, host_sleep_stub);
    assert_false(sim_timer_init());
    host_step_msec = 0;
    host_msec = BASE_MSEC;

    assert_int_equal(sim_rtcn_init_unit_ticks(&fixture->clock_unit, 100, 0, 100), 100);
    sim_is_running = true;
    sim_idle_rate_ms = 10;
    sim_wallclock_min_usec = SIM_WALLCLOCK_MIN_USEC_DEFAULT;
    assert_float_equal(sim_timer_inst_per_sec(), INST_PER_SEC, 0.001);
    measure_execution_rate();
    return 0;
}

/* Drain all queues and restore global state touched by the fixture. */
static int teardown_wallclock_fixture(void **state)
{
    (void)state;

    sim_wallclock_shutdown();
    sim_cancel_all_events();
    sim_register_clock_unit_tmr(NULL, 0);
    sim_is_running = false;
    sim_time_reset_test_hooks();
    simh_test_reset_simulator_state();
    free(fixture);
    fixture = NULL;
    return 0;
}

/* The wallclock poll UNIT, owned by the INT-WALLCLOCK device. */
static UNIT *poll_unit(void)
{
    return sim_wallclock_dev.units;
}

/* Schedule a unit on the wallclock queue, asserting that it was accepted. */
static void schedule_ok(UNIT *uptr, double usec_delay)
{
    t_stat stat = SCPE_IERR;

    assert_true(sim_wallclock_schedule(uptr, usec_delay, &stat));
    assert_int_equal(stat, SCPE_OK);
}

/* Read all text written to a stream. */
static char *read_stream_text(FILE *stream)
{
    char *text = NULL;
    size_t size = 0;

    assert_int_equal(fflush(stream), 0);
    rewind(stream);
    assert_int_equal(simh_test_read_stream(stream, &text, &size), 0);
    assert_non_null(text);
    return text;
}

/* Run SHOW QUEUE's wallclock section and return what it printed. */
static char *show_wallclock_queue(void)
{
    FILE *stream = sim_tmpfile();
    char *text;

    assert_non_null(stream);
    sim_show_wallclock_queue(stream, NULL, NULL);
    text = read_stream_text(stream);
    fclose(stream);
    return text;
}

/* An instruction-queue event's wait in microseconds comes from how far off it
 * is and the execution rate (10000 instructions/second here). */
static void test_activate_time_usecs_uses_execution_rate(void **state)
{
    UNIT *uptr = &fixture->target_units[0];

    (void)state;

    assert_int_equal(sim_activate(uptr, 1000), SCPE_OK);
    assert_float_equal(sim_activate_time_usecs(uptr), 1.0e6 * 1000.0 / INST_PER_SEC, 1.0);

    sim_interval -= 5000; /* overdue: due now */
    assert_float_equal(sim_activate_time_usecs(uptr), 0.0, 0.0);
}

/* Delays no longer than one host sleep interval are not worth queueing. */
static void test_schedule_declines_short_delay(void **state)
{
    UNIT *uptr = &fixture->target_units[0];
    t_stat stat = SCPE_IERR;

    (void)state;

    assert_false(sim_wallclock_schedule(uptr, 10000.0, &stat));
    assert_false(sim_wallclock_schedule(uptr, 5.0, &stat));
    assert_false(sim_wallclock_schedule(uptr, SIM_WALLCLOCK_MIN_USEC_DEFAULT,
                                        &stat)); /* exactly the floor */
    assert_int_equal(stat, SCPE_IERR);
    assert_false(sim_is_active(poll_unit()));
}

/* A long delay is queued with its due times, hooks and poll UNIT in place. */
static void test_schedule_queues_long_delay(void **state)
{
    UNIT *uptr = &fixture->target_units[3];
    SIM_UNIT_EVENT ev;
    double gtime_before = sim_gtime();

    (void)state;

    uptr->usecs_remaining = 123.0;
    schedule_ok(uptr, 500000.0);

    assert_true(sim_wallclock_find(uptr, &ev));
    assert_ptr_equal(ev.unit, uptr);
    assert_float_equal(ev.due_time, BASE_SECS + 0.5, 1e-9);
    assert_float_equal(ev.due_gtime - gtime_before, 5000.0, 0.001);
    assert_float_equal(ev.usec_delay, 500000.0, 1e-9);
    assert_float_equal(ev.usecs_remaining, 123.0, 1e-9);

    assert_true(sim_is_active(uptr));
    assert_non_null(uptr->cancel);
    assert_non_null(uptr->a_is_active);

    /* The poll fires 5ms (half the idle interval) before the event is due:
       0.495s * 10000 instructions/s. */
    assert_true(sim_is_active(poll_unit()));
    sim_assert_int_in_range(sim_activate_time(poll_unit()), 4949, 4953);
}

/* Cancelling removes the event, clears the hooks and stops the poll UNIT. */
static void test_cancel_removes_only_event(void **state)
{
    UNIT *uptr = &fixture->target_units[0];
    SIM_UNIT_EVENT ev;

    (void)state;

    schedule_ok(uptr, 500000.0);
    assert_int_equal(sim_cancel(uptr), SCPE_OK);

    assert_false(sim_wallclock_find(uptr, &ev));
    assert_false(sim_is_active(uptr));
    assert_null(uptr->cancel);
    assert_null(uptr->a_is_active);
    assert_false(sim_is_active(poll_unit()));
}

/* Cancelling a unit with no wallclock event is harmless. */
static void test_cancel_without_event_is_harmless(void **state)
{
    UNIT *scheduled = &fixture->target_units[0];
    UNIT *other = &fixture->target_units[1];
    SIM_UNIT_EVENT ev;

    (void)state;

    /* Before the heap exists at all. */
    assert_int_equal(sim_cancel(other), SCPE_OK);

    schedule_ok(scheduled, 500000.0);
    assert_false(scheduled->cancel(other));      /* the hooks, asked about a */
    assert_false(scheduled->a_is_active(other)); /* unit with no event */
    assert_true(scheduled->a_is_active(scheduled));
    assert_true(sim_wallclock_find(scheduled, &ev));
    assert_true(sim_is_active(poll_unit()));
}

/* Cancelling a later event leaves the poll UNIT timed for the earliest one;
 * cancelling the earliest re-times it for the next. */
static void test_cancel_retimes_poll_for_new_root(void **state)
{
    UNIT *early = &fixture->target_units[0];
    UNIT *late = &fixture->target_units[1];
    int32_t early_poll;

    (void)state;

    schedule_ok(early, 500000.0);
    schedule_ok(late, 1000000.0);
    early_poll = sim_activate_time(poll_unit());
    sim_assert_int_in_range(early_poll, 4949, 4953);

    assert_int_equal(sim_cancel(late), SCPE_OK);
    assert_int_equal(sim_activate_time(poll_unit()), early_poll);

    schedule_ok(late, 1000000.0);
    assert_int_equal(sim_cancel(early), SCPE_OK);
    assert_true(sim_is_active(late));
    sim_assert_int_in_range(sim_activate_time(poll_unit()), 9949, 9953);
}

/* If the next event is already inside the lookahead window when the poll is
 * re-timed, the poll fires after one instruction rather than never. */
static void test_poll_retimed_inside_lookahead_fires_next_instruction(void **state)
{
    UNIT *first = &fixture->target_units[0];
    UNIT *second = &fixture->target_units[1];

    (void)state;

    schedule_ok(first, 500000.0);
    schedule_ok(second, 505000.0);
    advance_host_msec(502); /* second is due in 3ms: inside the 5ms window */

    assert_int_equal(sim_cancel(first), SCPE_OK);

    assert_true(sim_is_active(poll_unit()));
    sim_assert_int_in_range(sim_activate_time(poll_unit()), 1, 3);
}

/* A new event that is earlier than the root pulls the poll UNIT forward. */
static void test_schedule_earlier_event_retimes_poll(void **state)
{
    (void)state;

    schedule_ok(&fixture->target_units[0], 1000000.0);
    sim_assert_int_in_range(sim_activate_time(poll_unit()), 9949, 9953);
    schedule_ok(&fixture->target_units[1], 500000.0);
    sim_assert_int_in_range(sim_activate_time(poll_unit()), 4949, 4953);
    /* A later event does not move it. */
    schedule_ok(&fixture->target_units[2], 2000000.0);
    sim_assert_int_in_range(sim_activate_time(poll_unit()), 4949, 4953);
}

/* The poll UNIT activates events that are due and releases their hooks. */
static void test_poll_fires_due_event(void **state)
{
    UNIT *uptr = &fixture->target_units[5];
    SIM_UNIT_EVENT ev;

    (void)state;

    schedule_ok(uptr, 500000.0);
    advance_host_msec(500);

    assert_int_equal(sim_process_event(), SCPE_OK);

    assert_int_equal(service_calls, 1);
    assert_int_equal(service_order[0], 5);
    assert_false(sim_wallclock_find(uptr, &ev));
    assert_null(uptr->cancel);
    assert_null(uptr->a_is_active);
    assert_false(sim_is_active(poll_unit()));
}

/* An event inside the lookahead window is activated early, with the
 * instructions still to run before its real due time. */
static void test_poll_activates_nearly_due_event_with_remainder(void **state)
{
    UNIT *uptr = &fixture->target_units[5];

    (void)state;

    schedule_ok(uptr, 500000.0);
    advance_host_msec(498); /* 2ms early, inside the 5ms lookahead */

    assert_int_equal(sim_process_event(), SCPE_OK);

    assert_int_equal(service_calls, 0);                       /* not serviced yet... */
    assert_true(sim_is_active(uptr));                         /* ...but on the normal queue */
    sim_assert_int_in_range(sim_activate_time(uptr), 19, 23); /* 0.002s * 10000 */
    assert_false(sim_is_active(poll_unit()));
}

/* An event that is not yet due stays queued and the poll UNIT re-arms. */
static void test_poll_rearms_when_nothing_due(void **state)
{
    UNIT *uptr = &fixture->target_units[5];
    SIM_UNIT_EVENT ev;

    (void)state;

    schedule_ok(uptr, 500000.0);
    advance_host_msec(400); /* 0.1s remaining */

    assert_int_equal(sim_process_event(), SCPE_OK);

    assert_int_equal(service_calls, 0);
    assert_true(sim_wallclock_find(uptr, &ev));
    assert_true(sim_is_active(poll_unit()));
    sim_assert_int_in_range(sim_activate_time(poll_unit()), 949, 953); /* 0.095s */
}

/* Before the execution rate has been measured, the poll runs often rather
 * than trusting the calibrated rate. */
static void test_unmeasured_rate_polls_every_thousand_instructions(void **state)
{
    (void)state;

    sim_wallclock_shutdown(); /* forgets the measured rate */
    schedule_ok(&fixture->target_units[5], 500000.0);

    sim_assert_int_in_range(sim_activate_time(poll_unit()), 999, 1002);
}

/* If instructions did not execute while host time passed, there is no usable
 * rate and the poll runs often. */
static void test_no_instructions_executed_leaves_rate_unmeasured(void **state)
{
    (void)state;

    host_msec += 1; /* time passes, nothing executes */
    schedule_ok(&fixture->target_units[5], 8000000.0);

    sim_assert_int_in_range(sim_activate_time(poll_unit()), 999, 1002);
}

/* A calibrated rate far above what the simulator is really achieving (as
 * before calibration) must not make the poll late: the measured rate wins,
 * and the event is activated with instructions counted at that rate too. */
static void test_measured_rate_overrides_overestimated_calibration(void **state)
{
    (void)state;

    rtcs[0].currd *= 100; /* calibration claims 1,000,000 inst/s */
    assert_float_equal(sim_timer_inst_per_sec(), 100.0 * INST_PER_SEC, 0.001);

    schedule_ok(&fixture->target_units[5], 500000.0);
    sim_assert_int_in_range(sim_activate_time(poll_unit()), 4949, 4953);

    advance_host_msec(498); /* 2ms early, inside the 5ms lookahead */
    assert_int_equal(sim_process_event(), SCPE_OK);
    sim_assert_int_in_range(sim_activate_time(&fixture->target_units[5]), 19, 23);
}

/* When calibration says the simulator is slower than measured, the lower
 * rate is used: an early poll costs little, a late one costs ticks. */
static void test_lower_calibrated_rate_is_used(void **state)
{
    (void)state;

    rtcs[0].currd /= 2; /* calibration claims 5,000 inst/s */
    schedule_ok(&fixture->target_units[5], 500000.0);

    sim_assert_int_in_range(sim_activate_time(poll_unit()), 2474, 2478);
}

/* With no calibrated rate at all, the measured rate is used. */
static void test_measured_rate_used_without_calibration(void **state)
{
    (void)state;

    rtcs[0].currd = 0;
    assert_float_equal(sim_timer_inst_per_sec(), 0.0, 0.001);
    schedule_ok(&fixture->target_units[5], 500000.0);

    sim_assert_int_in_range(sim_activate_time(poll_unit()), 4949, 4953);
}

/* Several due events fire in due-time order, whatever order they were
 * scheduled in; later ones are left queued. */
static void test_poll_fires_events_in_due_order(void **state)
{
    SIM_UNIT_EVENT ev;

    (void)state;

    schedule_ok(&fixture->target_units[0], 600000.0);
    schedule_ok(&fixture->target_units[1], 500000.0);
    schedule_ok(&fixture->target_units[2], 700000.0);
    schedule_ok(&fixture->target_units[3], 9000000.0); /* far in the future */
    advance_host_msec(700);

    assert_int_equal(sim_process_event(), SCPE_OK);

    assert_int_equal(service_calls, 3);
    assert_int_equal(service_order[0], 1);
    assert_int_equal(service_order[1], 0);
    assert_int_equal(service_order[2], 2);
    assert_true(sim_wallclock_find(&fixture->target_units[3], &ev));
    assert_true(sim_is_active(poll_unit()));
}

/* Events due at the same instant keep their scheduling order. */
static void test_equal_due_times_fire_in_schedule_order(void **state)
{
    (void)state;

    schedule_ok(&fixture->target_units[4], 500000.0);
    schedule_ok(&fixture->target_units[2], 500000.0);
    schedule_ok(&fixture->target_units[7], 500000.0);
    advance_host_msec(500);

    assert_int_equal(sim_process_event(), SCPE_OK);

    assert_int_equal(service_calls, 3);
    assert_int_equal(service_order[0], 4);
    assert_int_equal(service_order[1], 2);
    assert_int_equal(service_order[2], 7);
}

/* The heap grows past its initial capacity without losing events. */
static void test_heap_grows_beyond_initial_capacity(void **state)
{
    SIM_UNIT_EVENT ev;

    (void)state;

    for (size_t i = 0; i < NUM_TARGET_UNITS; i++)
        schedule_ok(&fixture->target_units[i], 500000.0 + (double)i * 1000.0);
    for (size_t i = 0; i < NUM_TARGET_UNITS; i++) {
        assert_true(sim_wallclock_find(&fixture->target_units[i], &ev));
        assert_true(sim_is_active(&fixture->target_units[i]));
    }

    advance_host_msec(600);
    assert_int_equal(sim_process_event(), SCPE_OK);
    assert_int_equal(service_calls, NUM_TARGET_UNITS);
    for (size_t i = 0; i < NUM_TARGET_UNITS; i++)
        assert_int_equal(service_order[i], i);
}

/* A clock UNIT is scheduled through its related timer UNIT, and answers
 * is-active and cancel on its behalf. */
static void test_clock_unit_maps_to_timer_unit(void **state)
{
    UNIT *timer_unit = &sim_timer_units[0];
    SIM_UNIT_EVENT ev;

    (void)state;

    assert_ptr_equal(rtcs[0].timer_unit, timer_unit);
    assert_ptr_equal(rtcs[0].clock_unit, &fixture->clock_unit);

    schedule_ok(timer_unit, 500000.0);
    assert_non_null(timer_unit->cancel);
    assert_non_null(fixture->clock_unit.cancel);
    assert_true(sim_is_active(&fixture->clock_unit));

    assert_int_equal(sim_cancel(&fixture->clock_unit), SCPE_OK);
    assert_false(sim_wallclock_find(timer_unit, &ev));
    assert_false(sim_is_active(&fixture->clock_unit));
    assert_null(timer_unit->cancel);
    assert_null(fixture->clock_unit.cancel);
    assert_null(fixture->clock_unit.a_is_active);
}

/* A timer UNIT that has no registered clock UNIT gets hooks on itself only. */
static void test_timer_unit_without_clock_unit(void **state)
{
    UNIT *timer_unit = &sim_timer_units[2];

    (void)state;

    assert_null(rtcs[2].clock_unit);
    schedule_ok(timer_unit, 500000.0);
    assert_non_null(timer_unit->cancel);
    assert_int_equal(sim_cancel(timer_unit), SCPE_OK);
    assert_null(timer_unit->cancel);
}

/* The timer API hands long host-time delays to the wallclock queue and the
 * activate-time queries see them. */
static void test_activate_after_uses_wallclock_queue(void **state)
{
    UNIT *uptr = &fixture->target_units[0];
    SIM_UNIT_EVENT ev;

    (void)state;

    assert_int_equal(sim_timer_activate_after(uptr, 500000.0), SCPE_OK);

    assert_true(sim_wallclock_find(uptr, &ev));
    assert_true(sim_is_active(uptr));
    sim_assert_int_in_range(sim_activate_time(uptr), 4999, 5003);
    assert_true(sim_timer_activate_time_usecs(uptr) > 499990.0);
    assert_true(sim_timer_activate_time_usecs(uptr) < 500010.0);
}

/* Shutdown moves every pending event to the normal queue, timed by its
 * due instruction count, and stops the poll UNIT. */
static void test_shutdown_migrates_events(void **state)
{
    UNIT *first = &fixture->target_units[0];
    UNIT *second = &fixture->target_units[1];
    SIM_UNIT_EVENT ev;

    (void)state;

    schedule_ok(first, 500000.0);
    schedule_ok(second, 1000000.0);
    sim_wallclock_shutdown();

    assert_false(sim_wallclock_find(first, &ev));
    assert_false(sim_wallclock_find(second, &ev));
    assert_false(sim_is_active(poll_unit()));
    assert_null(first->cancel);
    assert_null(second->a_is_active);
    assert_true(sim_is_active(first));
    assert_true(sim_is_active(second));
    sim_assert_int_in_range(sim_activate_time(first), 4999, 5003);
    sim_assert_int_in_range(sim_activate_time(second), 9999, 10003);
}

/* Shutdown bounds absurdly long delays to the largest instruction count. */
static void test_shutdown_bounds_long_delay(void **state)
{
    UNIT *uptr = &fixture->target_units[0];

    (void)state;

    schedule_ok(uptr, 1.0e12); /* 1e6 seconds: 1e10 instructions */
    sim_wallclock_shutdown();

    assert_true(sim_is_active(uptr));
    assert_int_equal(uptr->time, 0x7FFFFFFF);
}

/* Shutdown gives an event that is due in less than one instruction the
 * minimum non-zero delay, so it cannot be lost. */
static void test_shutdown_keeps_minimum_delay(void **state)
{
    UNIT *uptr = &fixture->target_units[0];

    (void)state;

    sim_idle_rate_ms = 0;        /* queue even very short delays */
    sim_wallclock_min_usec = 0.0;
    schedule_ok(uptr, 50.0); /* 0.5 instruction */
    sim_wallclock_shutdown();

    assert_true(sim_is_active(uptr));
    assert_int_equal(uptr->time, 1);
}

/* An event whose instruction time has already passed is activated at once. */
static void test_shutdown_activates_overdue_event_immediately(void **state)
{
    UNIT *uptr = &fixture->target_units[0];
    double before = sim_gtime();

    (void)state;

    sim_idle_rate_ms = 0;
    sim_wallclock_min_usec = 0.0;
    schedule_ok(uptr, 20000.0);         /* due 200 instructions from now */
    sim_interval = sim_interval - 2000; /* ...but 2000 have executed */
    assert_true(sim_gtime() - before >= 2000.0);

    sim_wallclock_shutdown();

    assert_true(sim_is_active(uptr));
    assert_int_equal(sim_activate_time(uptr), 1);
}

/* Shutdown with nothing queued, or before the heap exists, is harmless. */
static void test_shutdown_with_empty_queue(void **state)
{
    (void)state;

    sim_wallclock_shutdown();
    schedule_ok(&fixture->target_units[0], 500000.0);
    assert_int_equal(sim_cancel(&fixture->target_units[0]), SCPE_OK);
    sim_wallclock_shutdown();
    assert_false(sim_is_active(poll_unit()));
}

/* Init discards pending events without activating them. */
static void test_init_discards_pending_events(void **state)
{
    UNIT *uptr = &fixture->target_units[0];
    SIM_UNIT_EVENT ev;

    (void)state;

    schedule_ok(uptr, 500000.0);
    assert_int_equal(sim_cancel(poll_unit()), SCPE_OK);
    sim_wallclock_init();

    assert_false(sim_wallclock_find(uptr, &ev));
    assert_false(sim_is_active(uptr)); /* stale hooks see an empty queue */
    assert_int_equal(sim_cancel(uptr), SCPE_OK);
    assert_non_null(poll_unit()->action);
}

/* SHOW QUEUE reports an empty wallclock queue. */
static void test_show_reports_empty_queue(void **state)
{
    char *text;

    (void)state;

    text = show_wallclock_queue();
    assert_non_null(strstr(text, "wall clock event queue empty"));
    free(text);

    schedule_ok(&fixture->target_units[0], 500000.0);
    assert_int_equal(sim_cancel(&fixture->target_units[0]), SCPE_OK);
    text = show_wallclock_queue();
    assert_non_null(strstr(text, "wall clock event queue empty"));
    free(text);
}

/* SHOW QUEUE lists pending events earliest first, naming their units. */
static void test_show_lists_events_in_due_order(void **state)
{
    UNIT orphan = {0};
    char *text;
    char *first;
    char *second;
    char *third;

    (void)state;

    schedule_ok(&fixture->target_units[7], 900000.0);
    schedule_ok(&fixture->solo_unit, 700000.0);
    schedule_ok(&orphan, 800000.0);

    text = show_wallclock_queue();
    assert_non_null(strstr(text, "wall clock event queue status"));
    first = strstr(text, "SOLO after");
    second = strstr(text, "Unknown after");
    third = strstr(text, "TMR unit 7 after");
    assert_non_null(first);
    assert_non_null(second);
    assert_non_null(third);
    assert_true(first < second);
    assert_true(second < third);
    assert_non_null(strstr(text, "due at"));
    free(text);

    assert_int_equal(sim_cancel(&orphan), SCPE_OK);
    assert_int_equal(sim_cancel(&fixture->solo_unit), SCPE_OK);
    assert_int_equal(sim_cancel(&fixture->target_units[7]), SCPE_OK);
}

/* With timer debugging on, scheduling, cancelling and firing each log a line
 * naming the unit. */
static void test_debug_logging_describes_queue_activity(void **state)
{
    FILE *saved_deb = sim_deb;
    int32_t saved_switches = sim_deb_switches;
    uint32_t saved_dctrl = sim_timer_dev.dctrl;
    FILE *stream = sim_tmpfile();
    UNIT *cancelled = &fixture->target_units[1];
    UNIT *fired = &fixture->target_units[2];
    char *text;

    (void)state;

    assert_non_null(stream);
    sim_deb = stream;
    sim_deb_switches |= SWMASK('F'); /* no duplicate-line buffering */
    sim_timer_dev.dctrl = TIMER_DBG_TIM | TIMER_DBG_QUEUE;

    schedule_ok(cancelled, 500000.0);
    assert_int_equal(sim_cancel(cancelled), SCPE_OK);
    schedule_ok(fired, 500000.0);
    advance_host_msec(500);
    assert_int_equal(sim_process_event(), SCPE_OK);

    sim_deb = saved_deb;
    sim_deb_switches = saved_switches;
    sim_timer_dev.dctrl = saved_dctrl;
    text = read_stream_text(stream);
    fclose(stream);

    assert_non_null(strstr(text, "queueing wallclock addition"));
    assert_non_null(strstr(text, "Canceled Timer Event for"));
    assert_non_null(strstr(text, "wallclock - activating("));
    free(text);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
#    define WALLCLOCK_TEST(name)                                                                                       \
        cmocka_unit_test_setup_teardown(name, setup_wallclock_fixture, teardown_wallclock_fixture)
        WALLCLOCK_TEST(test_schedule_declines_short_delay),
        WALLCLOCK_TEST(test_activate_time_usecs_uses_execution_rate),
        WALLCLOCK_TEST(test_schedule_queues_long_delay),
        WALLCLOCK_TEST(test_cancel_removes_only_event),
        WALLCLOCK_TEST(test_cancel_without_event_is_harmless),
        WALLCLOCK_TEST(test_cancel_retimes_poll_for_new_root),
        WALLCLOCK_TEST(test_poll_retimed_inside_lookahead_fires_next_instruction),
        WALLCLOCK_TEST(test_schedule_earlier_event_retimes_poll),
        WALLCLOCK_TEST(test_poll_fires_due_event),
        WALLCLOCK_TEST(test_poll_activates_nearly_due_event_with_remainder),
        WALLCLOCK_TEST(test_poll_rearms_when_nothing_due),
        WALLCLOCK_TEST(test_unmeasured_rate_polls_every_thousand_instructions),
        WALLCLOCK_TEST(test_no_instructions_executed_leaves_rate_unmeasured),
        WALLCLOCK_TEST(test_measured_rate_overrides_overestimated_calibration),
        WALLCLOCK_TEST(test_lower_calibrated_rate_is_used),
        WALLCLOCK_TEST(test_measured_rate_used_without_calibration),
        WALLCLOCK_TEST(test_poll_fires_events_in_due_order),
        WALLCLOCK_TEST(test_equal_due_times_fire_in_schedule_order),
        WALLCLOCK_TEST(test_heap_grows_beyond_initial_capacity),
        WALLCLOCK_TEST(test_clock_unit_maps_to_timer_unit),
        WALLCLOCK_TEST(test_timer_unit_without_clock_unit),
        WALLCLOCK_TEST(test_activate_after_uses_wallclock_queue),
        WALLCLOCK_TEST(test_shutdown_migrates_events),
        WALLCLOCK_TEST(test_shutdown_bounds_long_delay),
        WALLCLOCK_TEST(test_shutdown_keeps_minimum_delay),
        WALLCLOCK_TEST(test_shutdown_activates_overdue_event_immediately),
        WALLCLOCK_TEST(test_shutdown_with_empty_queue),
        WALLCLOCK_TEST(test_init_discards_pending_events),
        WALLCLOCK_TEST(test_show_reports_empty_queue),
        WALLCLOCK_TEST(test_show_lists_events_in_due_order),
        WALLCLOCK_TEST(test_debug_logging_describes_queue_activity),
#    undef WALLCLOCK_TEST
    };
    int failures;

    aio_init();
    failures = cmocka_run_group_tests(tests, NULL, NULL);
    aio_cleanup();
    return failures;
}
