// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Characterization tests for the instruction-count event queue in scp.c
 * (sim_activate, sim_cancel, sim_process_event, sim_gtime and friends).
 *
 * These pin down the behavior that projects/clock_queue_heap.md must keep when
 * the linked list is replaced: ordering (including first-in-first-out for
 * equal times), the time/countdown accounting, catch-up after a late check,
 * and the queue-empty states.
 *
 * "Executing" n instructions is done the way a simulator does it, by counting
 * sim_interval down by n and then calling sim_process_event().
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>

#include "test_cmocka.h"

#include "scp.h"
#include "sim_defs.h"
#include "simevents/sim_event_shadow.h"
#include "test_scp_fixture.h"
#include "test_simh_personality.h"
#include "test_support.h"

#define NUM_UNITS 8
#define NO_STOP (-1)

struct events_fixture {
    DEVICE device;
    DEVICE *devices[2];
    UNIT units[NUM_UNITS];
};

static struct events_fixture *fixture;
static int service_calls;
static size_t service_order[NUM_UNITS];
static int stop_on_unit; /* unit index whose service returns SCPE_STOP */

/* Record which unit was serviced, and in what order. */
static t_stat recording_svc(UNIT *uptr)
{
    size_t index = (size_t)(uptr - fixture->units);

    if (service_calls < NUM_UNITS)
        service_order[service_calls] = index;
    ++service_calls;
    return ((int)index == stop_on_unit) ? SCPE_STOP : SCPE_OK;
}

/* Empty the queue and leave the countdown in its queue-empty state. */
static void drain_queue(void)
{
    while (sim_clock_queue != QUEUE_LIST_END)
        sim_cancel(sim_clock_queue);
}

static int setup_events_fixture(void **state)
{
    (void)state;

    drain_queue();
    sim_is_running = false;
    service_calls = 0;
    stop_on_unit = NO_STOP;

    fixture = calloc(1, sizeof(*fixture));
    assert_non_null(fixture);
    simh_test_init_device_unit(&fixture->device, fixture->units, "EVT", "EVT0", 0, 0, 8, 1);
    fixture->device.numunits = NUM_UNITS;
    for (size_t i = 1; i < NUM_UNITS; i++)
        fixture->units[i] = fixture->units[0];
    for (size_t i = 0; i < NUM_UNITS; i++)
        fixture->units[i].action = recording_svc;
    fixture->devices[0] = &fixture->device;
    fixture->devices[1] = NULL;
    assert_int_equal(simh_test_install_devices("zimh-unit-scp-events", fixture->devices), 0);
    return 0;
}

static int teardown_events_fixture(void **state)
{
    (void)state;

    drain_queue();
    sim_event_shadow_set(false);
    sim_event_shadow_abort = true;
    simh_test_reset_simulator_state();
    free(fixture);
    fixture = NULL;
    return 0;
}

static UNIT *unit_at(size_t index)
{
    return &fixture->units[index];
}

/* Execute `count` instructions, then give events their chance to fire. */
static t_stat run_instructions(int32_t count)
{
    sim_interval -= count;
    return sim_process_event();
}

/* Portable setenv/unsetenv for ZIMH_EVENT_SHADOW. */
static void set_shadow_env(const char *value)
{
#if defined(_WIN32)
    assert_int_equal(_putenv_s("ZIMH_EVENT_SHADOW", value), 0);
#else
    assert_int_equal(setenv("ZIMH_EVENT_SHADOW", value, 1), 0);
#endif
}

static void unset_shadow_env(void)
{
#if defined(_WIN32)
    assert_int_equal(_putenv_s("ZIMH_EVENT_SHADOW", ""), 0);
#else
    assert_int_equal(unsetenv("ZIMH_EVENT_SHADOW"), 0);
#endif
}

/* Events fire in time order, whatever order they were activated in. */
static void test_activation_orders_events_by_time(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 30), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(2), 20), SCPE_OK);

    assert_int_equal(sim_qcount(), 3);
    assert_ptr_equal(sim_clock_queue, unit_at(1));
    assert_int_equal(sim_interval, 10);
    assert_int_equal(sim_activate_time(unit_at(1)), 11); /* time + 1 */
    assert_int_equal(sim_activate_time(unit_at(2)), 21);
    assert_int_equal(sim_activate_time(unit_at(0)), 31);

    /* Reach the last event's time exactly. The check is late for the first
     * two, so it catches up on them. The last event, which is due exactly
     * now, is not fired in the same pass, and it is rescheduled a full delta
     * (10) after the previous event instead of being fired at once: catch-up
     * does not recover the lateness of the final event. A queue keyed on
     * absolute time would fire it immediately; see
     * projects/clock_queue_heap.md. */
    assert_int_equal(run_instructions(30), SCPE_OK);
    assert_int_equal(service_calls, 2);
    assert_int_equal((int)service_order[0], 1);
    assert_int_equal((int)service_order[1], 2);
    assert_true(sim_is_active(unit_at(0)));
    assert_int_equal(sim_interval, 10);

    assert_int_equal(run_instructions(10), SCPE_OK);
    assert_int_equal(service_calls, 3);
    assert_int_equal((int)service_order[2], 0);
}

/* Events due at the same time fire in the order they were activated. */
static void test_equal_times_fire_in_activation_order(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(3), 5), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(0), 5), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(2), 5), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 5), SCPE_OK);

    assert_int_equal(run_instructions(5), SCPE_OK);
    assert_int_equal(service_calls, 4);
    assert_int_equal((int)service_order[0], 3);
    assert_int_equal((int)service_order[1], 0);
    assert_int_equal((int)service_order[2], 2);
    assert_int_equal((int)service_order[3], 1);
}

/* An event activated later but due at the same absolute time as an earlier one
 * still fires after it. */
static void test_equal_absolute_times_fire_in_activation_order(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    sim_interval -= 4; /* now 6 instructions from unit 0 */
    assert_int_equal(sim_activate(unit_at(1), 6), SCPE_OK);

    assert_int_equal(run_instructions(6), SCPE_OK);
    assert_int_equal(service_calls, 2);
    assert_int_equal((int)service_order[0], 0);
    assert_int_equal((int)service_order[1], 1);
}

/* Only the events that are due fire; the countdown moves on to the next. */
static void test_process_event_fires_only_due_events(void **state)
{
    double start = sim_gtime();

    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 25), SCPE_OK);

    assert_int_equal(run_instructions(10), SCPE_OK);
    assert_int_equal(service_calls, 1);
    assert_int_equal((int)service_order[0], 0);
    assert_int_equal(sim_qcount(), 1);
    assert_false(sim_is_active(unit_at(0)));
    assert_true(sim_is_active(unit_at(1)));
    assert_int_equal(sim_interval, 15);
    assert_int_equal(sim_activate_time(unit_at(1)), 16);
    assert_float_equal(sim_gtime() - start, 10.0, 0.0);
}

/* sim_process_event does nothing while the countdown has not expired. */
static void test_process_event_waits_for_countdown(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(run_instructions(9), SCPE_OK);
    assert_int_equal(service_calls, 0);
    assert_int_equal(sim_interval, 1);
    assert_true(sim_is_active(unit_at(0)));

    assert_int_equal(run_instructions(1), SCPE_OK);
    assert_int_equal(service_calls, 1);
}

/* sim_gtime counts instructions executed, and reading it does not change
 * what is left on the countdown. */
static void test_gtime_counts_executed_instructions(void **state)
{
    double start = sim_gtime();

    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    sim_interval -= 7;
    assert_float_equal(sim_gtime() - start, 7.0, 0.0);
    assert_int_equal(sim_interval, 3);
    assert_float_equal(sim_gtime() - start, 7.0, 0.0);
    assert_int_equal(sim_interval, 3);
    assert_int_equal(sim_activate_time(unit_at(0)), 4);
}

/* With nothing queued, time still advances against the idle burst. */
static void test_gtime_with_empty_queue(void **state)
{
    double start;

    (void)state;

    assert_int_equal(run_instructions(0), SCPE_OK);
    assert_int_equal(sim_interval, NOQUEUE_WAIT);
    start = sim_gtime();
    sim_interval -= 100;
    assert_float_equal(sim_gtime() - start, 100.0, 0.0);
    assert_int_equal(sim_interval, NOQUEUE_WAIT - 100);
}

/* Processing an empty queue restarts the idle burst. */
static void test_process_event_with_empty_queue(void **state)
{
    (void)state;

    sim_interval = 0;
    assert_int_equal(sim_process_event(), SCPE_OK);
    assert_int_equal(sim_interval, NOQUEUE_WAIT);
    assert_int_equal(sim_qcount(), 0);
}

/* Activating a UNIT that is already queued changes nothing. */
static void test_activate_active_unit_is_ignored(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(0), 3), SCPE_OK);

    assert_int_equal(sim_qcount(), 1);
    assert_int_equal(sim_activate_time(unit_at(0)), 11);
}

/* sim_activate_abs moves an already queued UNIT to the new time. */
static void test_activate_abs_requeues_active_unit(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 20), SCPE_OK);
    assert_int_equal(sim_activate_abs(unit_at(0), 30), SCPE_OK);

    assert_int_equal(sim_qcount(), 2);
    assert_ptr_equal(sim_clock_queue, unit_at(1));
    assert_int_equal(sim_activate_time(unit_at(1)), 21);
    assert_int_equal(sim_activate_time(unit_at(0)), 31);
}

/* Cancelling an event in the middle leaves the others at the same times. */
static void test_cancel_middle_event_keeps_other_times(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 20), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(2), 30), SCPE_OK);

    assert_int_equal(sim_cancel(unit_at(1)), SCPE_OK);

    assert_int_equal(sim_qcount(), 2);
    assert_false(sim_is_active(unit_at(1)));
    assert_int_equal(sim_activate_time(unit_at(0)), 11);
    assert_int_equal(sim_activate_time(unit_at(2)), 31);
}

/* Cancelling the head moves the countdown to the next event, with the time
 * already executed taken into account. */
static void test_cancel_head_event_moves_countdown(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 25), SCPE_OK);
    sim_interval -= 4;

    assert_int_equal(sim_cancel(unit_at(0)), SCPE_OK);

    assert_ptr_equal(sim_clock_queue, unit_at(1));
    assert_int_equal(sim_interval, 21); /* 25 minus the 4 already executed */
    assert_int_equal(sim_activate_time(unit_at(1)), 22);
}

/* Cancelling the last event leaves the earlier ones alone. */
static void test_cancel_tail_event(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 20), SCPE_OK);

    assert_int_equal(sim_cancel(unit_at(1)), SCPE_OK);

    assert_int_equal(sim_qcount(), 1);
    assert_int_equal(sim_activate_time(unit_at(0)), 11);
}

/* Cancelling a UNIT that is not queued is harmless, queue empty or not. */
static void test_cancel_inactive_unit(void **state)
{
    (void)state;

    assert_int_equal(sim_cancel(unit_at(0)), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 10), SCPE_OK);
    assert_int_equal(sim_cancel(unit_at(0)), SCPE_OK);
    assert_int_equal(sim_qcount(), 1);
    assert_int_equal(sim_activate_time(unit_at(1)), 11);
}

/* Cancelling the only event returns to the queue-empty state. */
static void test_cancel_last_event_empties_queue(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_cancel(unit_at(0)), SCPE_OK);

    assert_ptr_equal(sim_clock_queue, QUEUE_LIST_END);
    assert_int_equal(sim_qcount(), 0);
    assert_int_equal(sim_interval, NOQUEUE_WAIT);
    assert_int_equal(sim_activate_time(unit_at(0)), 0);
}

/* A cancelled event never fires. */
static void test_cancelled_event_does_not_fire(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 12), SCPE_OK);
    assert_int_equal(sim_cancel(unit_at(0)), SCPE_OK);

    assert_int_equal(run_instructions(12), SCPE_OK);
    assert_int_equal(service_calls, 1);
    assert_int_equal((int)service_order[0], 1);
}

/* A UNIT without a service routine is dequeued and nothing else happens. */
static void test_event_without_action_is_dequeued(void **state)
{
    (void)state;

    unit_at(0)->action = NULL;
    assert_int_equal(sim_activate(unit_at(0), 5), SCPE_OK);

    assert_int_equal(run_instructions(5), SCPE_OK);
    assert_false(sim_is_active(unit_at(0)));
    assert_int_equal(sim_qcount(), 0);
}

/* A service routine that returns a stop status ends the pass: events that
 * were also due stay queued for the next call. */
static void test_service_stop_status_ends_pass(void **state)
{
    (void)state;

    stop_on_unit = 1;
    assert_int_equal(sim_activate(unit_at(0), 5), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 5), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(2), 5), SCPE_OK);

    assert_int_equal(run_instructions(5), SCPE_STOP);
    assert_int_equal(service_calls, 2);
    assert_true(sim_is_active(unit_at(2)));
    assert_int_equal(sim_qcount(), 1);

    stop_on_unit = NO_STOP;
    assert_int_equal(run_instructions(0), SCPE_OK);
    assert_int_equal(service_calls, 3);
    assert_int_equal(sim_qcount(), 0);
}

/* When the countdown has gone negative (the check came late), every event
 * that came due in the meantime fires, in order, and later ones do not. */
static void test_late_check_catches_up_due_events(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 15), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(2), 40), SCPE_OK);

    assert_int_equal(run_instructions(20), SCPE_OK); /* interval is now -10 */
    assert_int_equal(service_calls, 2);
    assert_int_equal((int)service_order[0], 0);
    assert_int_equal((int)service_order[1], 1);
    assert_int_equal(sim_qcount(), 1);
    assert_true(sim_is_active(unit_at(2)));
    assert_true(sim_interval > 0);
}

/* A late check that fires the last queued event leaves an empty queue. This
 * used to read the queue head after it had been emptied. */
static void test_late_check_of_last_event_empties_queue(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);

    assert_int_equal(run_instructions(13), SCPE_OK); /* interval is now -3 */
    assert_int_equal(service_calls, 1);
    assert_ptr_equal(sim_clock_queue, QUEUE_LIST_END);
    assert_int_equal(sim_interval, NOQUEUE_WAIT);
}

/* The same, with several late events and the last one ending the queue. */
static void test_late_check_of_all_events_empties_queue(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 12), SCPE_OK);

    assert_int_equal(run_instructions(30), SCPE_OK);
    assert_int_equal(service_calls, 2);
    assert_int_equal((int)service_order[0], 0);
    assert_int_equal((int)service_order[1], 1);
    assert_ptr_equal(sim_clock_queue, QUEUE_LIST_END);
    assert_int_equal(sim_interval, NOQUEUE_WAIT);
}

/* A service routine may queue another event, which waits its own turn. */
static t_stat chaining_svc(UNIT *uptr)
{
    ++service_calls;
    if (uptr == unit_at(0))
        return sim_activate(unit_at(1), 7);
    return SCPE_OK;
}

static void test_service_can_activate_another_unit(void **state)
{
    (void)state;

    unit_at(0)->action = chaining_svc;
    unit_at(1)->action = chaining_svc;
    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);

    assert_int_equal(run_instructions(10), SCPE_OK);
    assert_int_equal(service_calls, 1);
    assert_true(sim_is_active(unit_at(1)));
    assert_int_equal(sim_interval, 7);

    assert_int_equal(run_instructions(7), SCPE_OK);
    assert_int_equal(service_calls, 2);
    assert_int_equal(sim_qcount(), 0);
}

/* ---- The shadow heap (src/simevents/event_shadow.c) ---- */

/* With the shadow heap on, ordinary queue traffic leaves both queues in
 * agreement, including a pass that catches up on late events. */
static void test_shadow_follows_queue_operations(void **state)
{
    (void)state;

    sim_event_shadow_set(true);
    assert_int_equal(sim_activate(unit_at(0), 30), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(2), 20), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(3), 25), SCPE_OK);
    assert_int_equal(sim_cancel(unit_at(3)), SCPE_OK);
    assert_int_equal(sim_cancel(unit_at(3)), SCPE_OK); /* not queued */
    assert_true(sim_event_shadow_check("test"));

    assert_int_equal(run_instructions(12), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(4), 5), SCPE_OK);
    assert_int_equal(run_instructions(40), SCPE_OK); /* late: catches up */
    assert_int_equal(sim_activate(unit_at(5), 3), SCPE_OK);
    assert_int_equal(run_instructions(3), SCPE_OK);

    assert_int_equal(sim_qcount(), 0);
    assert_true(sim_event_shadow_check("test"));
    assert_int_equal(sim_event_shadow_mismatches, 0);
}

/* A late check of the final event, which shifts shadow time back. */
static void test_shadow_follows_late_check_of_last_event(void **state)
{
    (void)state;

    sim_event_shadow_set(true);
    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 12), SCPE_OK);
    assert_int_equal(run_instructions(30), SCPE_OK);
    assert_int_equal(sim_event_shadow_mismatches, 0);
    assert_true(sim_event_shadow_check("test"));
}

/* A UNIT that is in the list but not the heap is reported. */
static void test_shadow_detects_unit_missing_from_heap(void **state)
{
    (void)state;

    sim_event_shadow_set(true);
    sim_event_shadow_abort = false;
    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 20), SCPE_OK);

    sim_event_shadow_remove(unit_at(1));
    assert_false(sim_event_shadow_check("test"));
    assert_int_equal(sim_event_shadow_mismatches, 1);
}

/* A UNIT that is in the heap but not the list is reported. */
static void test_shadow_detects_unit_missing_from_list(void **state)
{
    (void)state;

    sim_event_shadow_set(true);
    sim_event_shadow_abort = false;
    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);

    sim_event_shadow_activate(unit_at(1), 0.0, 5);
    assert_false(sim_event_shadow_check("test"));
    assert_int_equal(sim_event_shadow_mismatches, 1);
}

/* The same UNITs in a different order are counted, but are not an error. */
static void test_shadow_counts_reordered_units(void **state)
{
    (void)state;

    sim_event_shadow_set(true);
    sim_event_shadow_abort = false;
    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 20), SCPE_OK);
    assert_int_equal(sim_event_shadow_reorders, 0);

    sim_event_shadow_remove(unit_at(0));
    sim_event_shadow_activate(unit_at(0), sim_gtime(), 50);
    assert_true(sim_event_shadow_check("test"));
    assert_true(sim_event_shadow_check("test"));
    assert_int_equal(sim_event_shadow_reorders, 2);
    assert_int_equal(sim_event_shadow_mismatches, 0);
}

/* Shifting time moves every key and so cannot reorder them. */
static void test_shadow_shift_keeps_order(void **state)
{
    (void)state;

    sim_event_shadow_set(true);
    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 20), SCPE_OK);

    sim_event_shadow_shift(-7.0);
    assert_true(sim_event_shadow_check("test"));
    assert_int_equal(sim_event_shadow_reorders, 0);
}

/* More events than the shadow heap's first allocation. */
static void test_shadow_heap_grows(void **state)
{
    UNIT many[40];

    (void)state;

    sim_event_shadow_set(true);
    for (int i = 0; i < 40; i++) {
        many[i] = *unit_at(0);
        assert_int_equal(sim_activate(&many[i], 100 + i), SCPE_OK);
    }
    assert_true(sim_event_shadow_check("test"));
    for (int i = 0; i < 40; i++)
        assert_int_equal(sim_cancel(&many[i]), SCPE_OK);
    assert_true(sim_event_shadow_check("test"));
    assert_int_equal(sim_event_shadow_mismatches, 0);
}

/* The environment variable turns the shadow heap on at startup. */
static void test_shadow_init_reads_environment(void **state)
{
    (void)state;

    set_shadow_env("1");
    sim_event_shadow_init();
    assert_true(sim_event_shadow_on);

    set_shadow_env("");
    sim_event_shadow_init();
    assert_false(sim_event_shadow_on);

    unset_shadow_env();
    sim_event_shadow_init();
    assert_false(sim_event_shadow_on);
}

#define EVENT_TEST(name) cmocka_unit_test_setup_teardown(name, setup_events_fixture, teardown_events_fixture)

int main(void)
{
    const struct CMUnitTest tests[] = {
        EVENT_TEST(test_activation_orders_events_by_time),
        EVENT_TEST(test_equal_times_fire_in_activation_order),
        EVENT_TEST(test_equal_absolute_times_fire_in_activation_order),
        EVENT_TEST(test_process_event_fires_only_due_events),
        EVENT_TEST(test_process_event_waits_for_countdown),
        EVENT_TEST(test_gtime_counts_executed_instructions),
        EVENT_TEST(test_gtime_with_empty_queue),
        EVENT_TEST(test_process_event_with_empty_queue),
        EVENT_TEST(test_activate_active_unit_is_ignored),
        EVENT_TEST(test_activate_abs_requeues_active_unit),
        EVENT_TEST(test_cancel_middle_event_keeps_other_times),
        EVENT_TEST(test_cancel_head_event_moves_countdown),
        EVENT_TEST(test_cancel_tail_event),
        EVENT_TEST(test_cancel_inactive_unit),
        EVENT_TEST(test_cancel_last_event_empties_queue),
        EVENT_TEST(test_cancelled_event_does_not_fire),
        EVENT_TEST(test_event_without_action_is_dequeued),
        EVENT_TEST(test_service_stop_status_ends_pass),
        EVENT_TEST(test_late_check_catches_up_due_events),
        EVENT_TEST(test_late_check_of_last_event_empties_queue),
        EVENT_TEST(test_late_check_of_all_events_empties_queue),
        EVENT_TEST(test_service_can_activate_another_unit),
        EVENT_TEST(test_shadow_follows_queue_operations),
        EVENT_TEST(test_shadow_follows_late_check_of_last_event),
        EVENT_TEST(test_shadow_detects_unit_missing_from_heap),
        EVENT_TEST(test_shadow_detects_unit_missing_from_list),
        EVENT_TEST(test_shadow_counts_reordered_units),
        EVENT_TEST(test_shadow_shift_keeps_order),
        EVENT_TEST(test_shadow_heap_grows),
        EVENT_TEST(test_shadow_init_reads_environment),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
