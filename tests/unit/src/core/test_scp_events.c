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

#include <signal.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "test_cmocka.h"
#include "simevents/sim_burst.h"

#include "scp.h"
#include "sim_defs.h"
#include "sim_tempfile.h"
#include "simevents/sim_events.h"
#include "test_scp_fixture.h"
#include "test_simh_personality.h"
#include "test_support.h"

/* The ^C and SIGTERM handler, which scp.c exports but does not declare in a header. */
void int_handler(int sig);

/* SHOW QUEUE, which scp.c exports but does not declare in a header. */
t_stat show_queue(FILE *st, DEVICE *dptr, UNIT *uptr, int32_t flag, const char *cptr);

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
    sim_cancel_all_events();
}

static int setup_events_fixture(void **state)
{
    (void)state;

    drain_queue();
    sim_eventq_reset(); /* time zero, nothing queued */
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
    sim_burst_consume(count);
    return sim_process_event();
}

/* Events fire in time order, whatever order they were activated in. */
static void test_activation_orders_events_by_time(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 30), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(2), 20), SCPE_OK);

    assert_int_equal(sim_qcount(), 3);
    assert_ptr_equal(sim_unit_eventq_head(), unit_at(1));
    assert_int_equal(sim_burst_left(), 10);
    assert_int_equal(sim_activate_time(unit_at(1)), 11); /* time + 1 */
    assert_int_equal(sim_activate_time(unit_at(2)), 21);
    assert_int_equal(sim_activate_time(unit_at(0)), 31);

    /* Reach the last event's time exactly. The check is late for the first
     * two, but time is exact, so all three are due and fire in due order in
     * one pass. (A list that kept times as deltas fired two and made the
     * third wait another 10 instructions.) */
    assert_int_equal(run_instructions(30), SCPE_OK);
    assert_int_equal(service_calls, 3);
    assert_int_equal((int)service_order[0], 1);
    assert_int_equal((int)service_order[1], 2);
    assert_int_equal((int)service_order[2], 0);
    assert_int_equal(sim_qcount(), 0);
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
    sim_burst_consume(4); /* now 6 instructions from unit 0 */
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
    assert_int_equal(sim_burst_left(), 15);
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
    assert_int_equal(sim_burst_left(), 1);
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
    sim_burst_consume(7);
    assert_float_equal(sim_gtime() - start, 7.0, 0.0);
    assert_int_equal(sim_burst_left(), 3);
    assert_float_equal(sim_gtime() - start, 7.0, 0.0);
    assert_int_equal(sim_burst_left(), 3);
    assert_int_equal(sim_activate_time(unit_at(0)), 4);
}

/* With nothing queued, time still advances against the idle burst. */
static void test_gtime_with_empty_queue(void **state)
{
    double start;

    (void)state;

    assert_int_equal(run_instructions(0), SCPE_OK);
    assert_int_equal(sim_burst_left(), NOQUEUE_WAIT);
    start = sim_gtime();
    sim_burst_consume(100);
    assert_float_equal(sim_gtime() - start, 100.0, 0.0);
    assert_int_equal(sim_burst_left(), NOQUEUE_WAIT - 100);
}

/* Processing an empty queue restarts the idle burst. */
static void test_process_event_with_empty_queue(void **state)
{
    (void)state;

    sim_event_execute_now();
    assert_int_equal(sim_process_event(), SCPE_OK);
    assert_int_equal(sim_burst_left(), NOQUEUE_WAIT);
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
    assert_ptr_equal(sim_unit_eventq_head(), unit_at(1));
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
    sim_burst_consume(4);

    assert_int_equal(sim_cancel(unit_at(0)), SCPE_OK);

    assert_ptr_equal(sim_unit_eventq_head(), unit_at(1));
    assert_int_equal(sim_burst_left(), 21); /* 25 minus the 4 already executed */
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

    assert_null(sim_unit_eventq_head());
    assert_int_equal(sim_qcount(), 0);
    assert_int_equal(sim_burst_left(), NOQUEUE_WAIT);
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
    assert_true(!sim_burst_expired());
}

/* A late check that fires the last queued event leaves an empty queue. This
 * used to read the queue head after it had been emptied. */
static void test_late_check_of_last_event_empties_queue(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);

    assert_int_equal(run_instructions(13), SCPE_OK); /* interval is now -3 */
    assert_int_equal(service_calls, 1);
    assert_null(sim_unit_eventq_head());
    assert_int_equal(sim_burst_left(), NOQUEUE_WAIT);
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
    assert_null(sim_unit_eventq_head());
    assert_int_equal(sim_burst_left(), NOQUEUE_WAIT);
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
    assert_int_equal(sim_burst_left(), 7);

    assert_int_equal(run_instructions(7), SCPE_OK);
    assert_int_equal(service_calls, 2);
    assert_int_equal(sim_qcount(), 0);
}

/* ---- Exact time (src/simevents/event_queue.c) ---- */

/* A late check does not lose the lateness: time counts every instruction. */
static void test_gtime_is_exact_after_late_check(void **state)
{
    double start = sim_gtime();

    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(run_instructions(30), SCPE_OK);
    assert_int_equal(service_calls, 1);
    assert_float_equal(sim_gtime() - start, 30.0, 0.0);
}

/* A forced check (sim_interval = 0) fires the earliest event, and time moves
 * to when it was due. */
static void test_forced_check_runs_earliest_event(void **state)
{
    double start = sim_gtime();

    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 100), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 200), SCPE_OK);
    sim_event_execute_now();
    assert_int_equal(sim_process_event(), SCPE_OK);

    assert_int_equal(service_calls, 1);
    assert_int_equal((int)service_order[0], 0);
    assert_float_equal(sim_gtime() - start, 100.0, 0.0);
    assert_int_equal(sim_burst_left(), 100); /* unit 1 is 100 further on */
}

/* An event due later than an event queued by a service routine still waits. */
static void test_events_queued_by_service_wait_their_turn(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 5), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(2), 50), SCPE_OK);
    unit_at(0)->action = chaining_svc; /* queues unit 1, 7 instructions on */
    assert_int_equal(run_instructions(5), SCPE_OK);
    assert_int_equal(sim_burst_left(), 7);
    assert_ptr_equal(sim_unit_eventq_head(), unit_at(1));
}

/* Setting the time moves it without moving the events' distance from now. */
static void test_set_time_keeps_distances(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 25), SCPE_OK);

    sim_eventq_set_time(1000, 5);

    assert_float_equal(sim_gtime(), 1000.0, 0.0);
    assert_int_equal(sim_grtime(), 5);
    assert_int_equal(sim_activate_time(unit_at(0)), 11);
    assert_int_equal(sim_activate_time(unit_at(1)), 26);
    assert_int_equal(run_instructions(10), SCPE_OK);
    assert_int_equal(service_calls, 1);
    assert_int_equal(sim_grtime(), 15);
}

/* The relative time is the low 32 bits of time and rolls over. */
static void test_rtime_rolls_over(void **state)
{
    (void)state;

    sim_eventq_set_time(((int64_t)1 << 32) + 7, 100);
    assert_int_equal(sim_grtime(), 100);
    sim_burst_consume(5);
    assert_int_equal(sim_grtime(), 105);
    sim_eventq_set_time(((int64_t)1 << 32) - 2, 0xFFFFFFFEu);
    sim_burst_consume(5);
    assert_int_equal(sim_grtime(), 3);
}

/* Past 2^53 instructions a double can no longer count by ones. Time is an
 * integer, so it still does, and events one instruction apart keep their
 * order and their distance. */
static void test_time_is_exact_past_2_53(void **state)
{
    const int64_t big = (int64_t)1 << 53;

    (void)state;

    sim_eventq_set_time(big, 0);
    assert_int_equal(sim_activate(unit_at(1), 2), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(0), 1), SCPE_OK);
    sim_burst_consume(1);
    assert_true(sim_gtime64() == big + 1);
    assert_int_equal(sim_grtime(), 1);
    assert_int_equal(sim_activate_time(unit_at(1)), 2);
    assert_ptr_equal(sim_unit_eventq_head(), unit_at(0));
    assert_int_equal(sim_process_event(), SCPE_OK);
    assert_int_equal(service_calls, 1);
    assert_ptr_equal(sim_unit_eventq_head(), unit_at(1));
    assert_int_equal(sim_burst_left(), 1);
}

/* Expiring the burst when the check is late keeps the time (so nothing is lost)
 * and leaves the overdue event for the next check. */
static void test_burst_expire_keeps_time_when_late(void **state)
{
    double start = sim_gtime();

    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    sim_burst_consume(15);
    assert_float_equal(sim_gtime() - start, 15.0, 0.0);

    sim_burst_expire();
    assert_int_equal(sim_burst_left(), 0);
    assert_float_equal(sim_gtime() - start, 15.0, 0.0);

    sim_burst_expire(); /* already expired: no change */
    assert_int_equal(sim_burst_left(), 0);
    assert_float_equal(sim_gtime() - start, 15.0, 0.0);
    assert_int_equal(sim_process_event(), SCPE_OK);
    assert_int_equal(service_calls, 1);
}

/* Expiring the burst early, unlike sim_event_execute_now(), does not move
 * time or run an event that is not due: the next check just re-arms. */
static void test_burst_expire_does_not_run_events_that_are_not_due(void **state)
{
    double start = sim_gtime();

    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    sim_burst_expire();
    assert_true(sim_burst_expired());

    assert_int_equal(sim_process_event(), SCPE_OK);
    assert_int_equal(service_calls, 0);
    assert_true(sim_is_active(unit_at(0)));
    assert_float_equal(sim_gtime() - start, 0.0, 0.0);
    assert_int_equal(sim_burst_left(), 10);
}

/* The ^C handler asks the running simulator to stop soon. It ends the burst,
 * and the next check returns SCPE_STOP without running any event. */
static void test_interrupt_handler_ends_burst_and_stops(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_false(sim_burst_expired());

    int_handler(SIGINT);
    assert_true(stop_cpu);
    assert_true(sim_burst_expired());

    assert_int_equal(sim_process_event(), SCPE_STOP);
    assert_false(stop_cpu);
    assert_int_equal(service_calls, 0);
    assert_true(sim_is_active(unit_at(0)));
}

/* The queued UNITs are listed in due order, up to the limit given. */
static void test_queue_units_lists_in_due_order(void **state)
{
    UNIT *units[4];

    (void)state;

    assert_int_equal((int)sim_unit_eventq_units(units, 4), 0);
    assert_null(sim_unit_eventq_head());

    assert_int_equal(sim_activate(unit_at(2), 30), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 20), SCPE_OK);

    assert_int_equal((int)sim_unit_eventq_units(units, 4), 3);
    assert_ptr_equal(units[0], unit_at(0));
    assert_ptr_equal(units[1], unit_at(1));
    assert_ptr_equal(units[2], unit_at(2));
    assert_int_equal((int)sim_unit_eventq_units(units, 2), 2);
    assert_int_equal((int)sim_unit_eventq_units(units, 0), 0);
}

/* Cancelling everything leaves an empty queue and an idle burst. */
static void test_cancel_all_events(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 20), SCPE_OK);
    sim_cancel_all_events();

    assert_null(sim_unit_eventq_head());
    assert_int_equal(sim_qcount(), 0);
    assert_int_equal(sim_burst_left(), NOQUEUE_WAIT);
}

/* Before anything has ever been queued the queue does not exist yet, and every
 * question about it has the empty answer. */
static void test_unused_queue_answers_empty(void **state)
{
    int64_t remaining = 0;

    (void)state;

    assert_false(sim_eventq_remaining(unit_at(0), &remaining));
    assert_false(sim_eventq_remove(unit_at(0)));
    assert_null(sim_eventq_pop_due());
    assert_int_equal((int)sim_eventq_count(), 0);
    assert_null(sim_unit_eventq_head());
    assert_int_equal((int)sim_qcount(), 0);
}

/* Removing a UNIT that is not queued changes nothing, and neither does asking
 * about one, however many others are queued. */
static void test_unqueued_unit_is_not_found(void **state)
{
    int64_t remaining = 0;

    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_false(sim_eventq_remove(unit_at(1)));
    assert_false(sim_eventq_remaining(unit_at(1), &remaining));
    assert_true(sim_eventq_remaining(unit_at(0), &remaining));
    assert_true(remaining == 10);
    assert_int_equal(sim_burst_left(), 10);
}

/* The earliest event is not popped before it is due, and is popped when it is. */
static void test_pop_due_waits_for_due_time(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_null(sim_eventq_pop_due());
    sim_burst_consume(9);
    assert_null(sim_eventq_pop_due());
    sim_burst_consume(1);
    assert_ptr_equal(sim_eventq_pop_due(), unit_at(0));
    assert_false(sim_is_active(unit_at(0)));
    assert_int_equal(sim_burst_left(), NOQUEUE_WAIT);
}

/* A UNIT that is not queued has no wait. (The wait of one that is queued
 * depends on the execution rate and is tested in test_wallclock.c, which
 * calibrates a clock.) */
static void test_activate_time_usecs_of_idle_unit(void **state)
{
    (void)state;

    assert_float_equal(sim_activate_time_usecs(unit_at(0)), 0.0, 0.0);
}

/* An overdue event is "due in one": the time the next check will run it. */
static void test_activate_time_of_overdue_event(void **state)
{
    (void)state;

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    sim_burst_consume(25);
    assert_int_equal(sim_activate_time(unit_at(0)), 1);
}

/* SHOW QUEUE lists the queued UNITs and the time. */
static void test_show_queue_lists_events(void **state)
{
    char *text = NULL;
    size_t size = 0;
    FILE *stream = sim_tmpfile();

    (void)state;

    assert_non_null(stream);
    assert_int_equal(show_queue(stream, NULL, NULL, 0, NULL), SCPE_OK);
    assert_int_equal(fflush(stream), 0);
    rewind(stream);
    assert_int_equal(simh_test_read_stream(stream, &text, &size), 0);
    assert_non_null(strstr(text, "event queue empty"));
    free(text);
    fclose(stream);

    assert_int_equal(sim_activate(unit_at(0), 10), SCPE_OK);
    assert_int_equal(sim_activate(unit_at(1), 20), SCPE_OK);
    stream = sim_tmpfile();
    assert_non_null(stream);
    assert_int_equal(show_queue(stream, NULL, NULL, 0, NULL), SCPE_OK);
    assert_int_equal(fflush(stream), 0);
    rewind(stream);
    assert_int_equal(simh_test_read_stream(stream, &text, &size), 0);
    assert_non_null(strstr(text, "event queue status"));
    assert_non_null(strstr(text, "EVT"));
    free(text);
    fclose(stream);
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
        EVENT_TEST(test_gtime_is_exact_after_late_check),
        EVENT_TEST(test_forced_check_runs_earliest_event),
        EVENT_TEST(test_events_queued_by_service_wait_their_turn),
        EVENT_TEST(test_set_time_keeps_distances),
        EVENT_TEST(test_rtime_rolls_over),
        EVENT_TEST(test_time_is_exact_past_2_53),
        EVENT_TEST(test_burst_expire_keeps_time_when_late),
        EVENT_TEST(test_burst_expire_does_not_run_events_that_are_not_due),
        EVENT_TEST(test_interrupt_handler_ends_burst_and_stops),
        EVENT_TEST(test_queue_units_lists_in_due_order),
        EVENT_TEST(test_cancel_all_events),
        EVENT_TEST(test_unused_queue_answers_empty),
        EVENT_TEST(test_unqueued_unit_is_not_found),
        EVENT_TEST(test_pop_due_waits_for_due_time),
        EVENT_TEST(test_activate_time_usecs_of_idle_unit),
        EVENT_TEST(test_activate_time_of_overdue_event),
        EVENT_TEST(test_show_queue_lists_events),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
