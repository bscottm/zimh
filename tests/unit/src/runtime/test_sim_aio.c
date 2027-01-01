// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Unit tests for posting events from other threads (src/runtime/sim_aio.c and
 * the shared event queue in src/simevents/event_queue.c).
 *
 * A worker thread (network reader, disk thread) activates a UNIT by posting
 * it with sim_aio_post(): the UNIT goes straight into the event queue, marked
 * as posted. The simulator notices it when its burst ends (every burst is
 * capped while asynchronous I/O is enabled), and when it falls due the UNIT's
 * completion check runs before its action. The tests call sim_aio_post from
 * the main thread as well as from a real second thread; the queue does not
 * care which.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "test_cmocka.h"
#include "simevents/sim_burst.h"

#include "scp.h"
#include "sim_defs.h"
#include "sim_threads.h"
#include "simevents/sim_events.h"
#include "test_simh_personality.h"

#if defined(SIM_ASYNCH_IO)

#    define NUM_UNITS 4
#    define STRESS_POSTS 100000
#    define LATENCY 20

static UNIT units[NUM_UNITS];
static int action_count;
static int completion_count;
static int order[NUM_UNITS];
static int order_count;
static bool completion_requeues;

/* Service routine: counts the call and records which UNIT ran. */
static t_stat counting_action(UNIT *uptr)
{
    if (order_count < NUM_UNITS)
        order[order_count] = (int)(uptr - units);
    ++order_count;
    ++action_count;
    return SCPE_OK;
}

/* Completion check, as the disk and tape layers have. It may reschedule the
 * UNIT, as a device's I/O completion callback does. */
static void completion_check(UNIT *uptr)
{
    ++completion_count;
    if (completion_requeues)
        (void)sim_activate_abs(uptr, 500);
}

/* Reset the queue, the test UNITs and the counters. */
static int setup_aio_fixture(void **state)
{
    (void)state;

    sim_cancel_all_events();
    sim_eventq_reset();
    memset(units, 0, sizeof(units));
    for (size_t i = 0; i < NUM_UNITS; i++)
        units[i].action = counting_action;
    action_count = 0;
    completion_count = 0;
    order_count = 0;
    completion_requeues = false;
    sim_asynch_enabled = true;
    sim_asynch_inst_latency = LATENCY;
    sim_eventq_rearm();
    return 0;
}

/* Fast-forward to the earliest event and run the events that are due. */
static t_stat run_due_events(void)
{
    sim_event_execute_now();
    return sim_process_event();
}

/* A posted UNIT is an ordinary queued event: active, listed, with its delay
 * shortened by half the latency, and run once when due. */
static void test_posted_unit_is_queued_and_runs_once(void **state)
{
    UNIT *listed[NUM_UNITS];

    (void)state;

    sim_aio_post(&units[0], 100, SIM_POST_ACTIVATE);
    assert_true(sim_is_active(&units[0]));
    assert_int_equal((int)sim_unit_eventq_units(listed, NUM_UNITS), 1);
    assert_ptr_equal(listed[0], &units[0]);
    assert_int_equal(sim_activate_time(&units[0]), 100 - (LATENCY + 1) / 2 + 1);

    assert_int_equal(run_due_events(), SCPE_OK);
    assert_int_equal(action_count, 1);
    assert_false(sim_is_active(&units[0]));
    assert_int_equal(run_due_events(), SCPE_OK);
    assert_int_equal(action_count, 1);
}

/* Short delays bottom out at zero, and equal delays run in post order. */
static void test_short_delays_run_in_post_order(void **state)
{
    (void)state;

    sim_aio_post(&units[2], 5, SIM_POST_ACTIVATE);
    sim_aio_post(&units[0], 5, SIM_POST_ACTIVATE);
    sim_aio_post(&units[3], 5, SIM_POST_ACTIVATE);

    assert_int_equal(sim_activate_time(&units[2]), 1);
    assert_int_equal(run_due_events(), SCPE_OK);
    assert_int_equal(action_count, 3);
    assert_int_equal(order[0], 2);
    assert_int_equal(order[1], 0);
    assert_int_equal(order[2], 3);
}

/* Not-before posts are exact: the target time is not shortened. */
static void test_notbefore_post_is_not_shortened(void **state)
{
    uint32_t rtime = sim_grtime() + 50;

    (void)state;

    sim_aio_post(&units[0], (int32_t)rtime, SIM_POST_NOTBEFORE);
    assert_true(sim_is_active(&units[0]));
    assert_int_equal(sim_activate_time(&units[0]), 51);
    assert_int_equal(sim_cancel(&units[0]), SCPE_OK);
}

/* A plain post is ignored when the UNIT is already queued; an absolute post
 * replaces the queued event. */
static void test_second_post_activate_ignored_abs_replaces(void **state)
{
    const int first = 100 - (LATENCY + 1) / 2 + 1;

    (void)state;

    sim_aio_post(&units[0], 100, SIM_POST_ACTIVATE);
    sim_aio_post(&units[0], 7, SIM_POST_ACTIVATE);
    assert_int_equal(sim_activate_time(&units[0]), first);

    sim_aio_post(&units[0], 100, SIM_POST_ABS);
    sim_aio_post(&units[0], 7, SIM_POST_ABS);
    assert_int_equal(sim_activate_time(&units[0]), 1);
    assert_int_equal((int)sim_eventq_count(), 1);
}

/* The completion check runs on the simulator's thread before the action of a
 * posted event, and not for events queued in the ordinary way. */
static void test_completion_check_runs_before_posted_action(void **state)
{
    (void)state;

    units[0].a_check_completion = completion_check;
    units[1].a_check_completion = completion_check;
    sim_aio_post(&units[0], 1, SIM_POST_ACTIVATE);
    assert_int_equal(sim_activate(&units[1], 1), SCPE_OK);

    assert_int_equal(run_due_events(), SCPE_OK); /* the posted one: due now */
    assert_int_equal(run_due_events(), SCPE_OK); /* the other: due 1 later */
    assert_int_equal(completion_count, 1);
    assert_int_equal(action_count, 2);
}

/* If the completion check queues the UNIT again, the posted event was only
 * the wake-up and the action waits for the time the check chose. */
static void test_completion_that_requeues_skips_the_action(void **state)
{
    (void)state;

    units[0].a_check_completion = completion_check;
    completion_requeues = true;
    sim_aio_post(&units[0], 1, SIM_POST_ACTIVATE);

    assert_int_equal(run_due_events(), SCPE_OK);
    assert_int_equal(completion_count, 1);
    assert_int_equal(action_count, 0);
    assert_true(sim_is_active(&units[0]));
    assert_int_equal(sim_activate_time(&units[0]), 501);

    completion_requeues = false;
    assert_int_equal(run_due_events(), SCPE_OK);
    assert_int_equal(action_count, 1);
    assert_int_equal(completion_count, 1); /* not posted the second time */
}

/* While asynchronous I/O is enabled no burst outlasts the latency, so a post
 * is noticed in time; with it disabled, the idle burst is long again. */
static void test_bursts_are_capped_while_async_is_enabled(void **state)
{
    (void)state;

    /* Until something has been posted there is nothing to be late for. */
    sim_eventq_rearm();
    assert_true(sim_burst_left() > LATENCY);

    sim_aio_post(&units[1], 5000, SIM_POST_ACTIVATE);
    assert_int_equal(sim_cancel(&units[1]), SCPE_OK);
    sim_eventq_rearm();
    assert_true(sim_burst_left() <= LATENCY);

    assert_int_equal(sim_activate(&units[0], 1000), SCPE_OK);
    assert_true(sim_burst_left() <= LATENCY);
    assert_int_equal(sim_cancel(&units[0]), SCPE_OK);

    sim_asynch_enabled = false;
    sim_eventq_rearm();
    assert_true(sim_burst_left() > LATENCY);
    assert_int_equal(sim_activate(&units[0], 1000), SCPE_OK);
    assert_int_equal(sim_burst_left(), 1000);
}

/* Time keeps running through capped bursts: an event is neither early nor
 * late for being counted down in pieces. */
static void test_capped_bursts_keep_time_exact(void **state)
{
    double start = sim_gtime();

    (void)state;

    sim_aio_post(&units[1], 5000, SIM_POST_ACTIVATE); /* turns the cap on */
    assert_int_equal(sim_cancel(&units[1]), SCPE_OK);
    assert_int_equal(sim_activate(&units[0], 100), SCPE_OK);
    for (;;) {
        assert_int_equal(sim_process_event(), SCPE_OK);
        if (action_count != 0)
            break;
        assert_true(sim_burst_left() <= LATENCY);
        sim_burst_consume(sim_burst_left() > 0 ? sim_burst_left() : 1);
    }
    assert_true(sim_gtime() - start == 100.0);
}

/* A UNIT can report its own pending state through a_is_active too. */
static bool always_active(UNIT *uptr)
{
    (void)uptr;
    return true;
}

static void test_a_is_active_hook_counts_as_pending(void **state)
{
    (void)state;

    assert_false(unit_has_aio_pending(&units[0]));
    units[0].a_is_active = always_active;
    assert_true(unit_has_aio_pending(&units[0]));
}

/* Context shared with the posting thread. */
struct poster {
    volatile int done;
    volatile int posted;
};

/* Post STRESS_POSTS activations across the UNITs, waiting for each UNIT's last
 * post to run before posting it again. */
static THREAD_FUNC_DEFN(poster_thread)
{
    struct poster *poster = arg;

    for (int i = 0; i < STRESS_POSTS; i++) {
        UNIT *uptr = &units[i % NUM_UNITS];

        while (sim_eventq_is_queued(uptr))
            sim_thread_yield();
        sim_aio_post(uptr, 1, SIM_POST_ACTIVATE);
        ++poster->posted;
    }
    poster->done = 1;
    return THREAD_FUNC_RETURN(0);
}

/* Smoke test: one thread posts while the main thread runs events, each time
 * fast-forwarding to the earliest. Every post must run exactly once and the
 * queue must stay well formed. A lost or doubled post fails the counts; a
 * corrupted queue crashes or hangs this test.
 *
 * This cannot fail deterministically; it exercises the real concurrent path as
 * hard as is practical. */
static void test_concurrent_post_and_run(void **state)
{
    struct poster poster = {0, 0};
    sim_thread_t thread;

    (void)state;

    assert_int_equal(sim_thread_create(&thread, poster_thread, &poster), 0);
    while (!poster.done)
        (void)run_due_events();
    sim_thread_join(thread, NULL);
    while (sim_eventq_count() != 0)
        (void)run_due_events();

    assert_int_equal(poster.posted, STRESS_POSTS);
    assert_int_equal(action_count, STRESS_POSTS);
    assert_int_equal((int)sim_eventq_count(), 0);
}

/* The idle-wait flag must have boolean type and representation. */
static void test_idle_wait_is_atomic_bool(void **state)
{
    sim_atomic_bool_t *idle_wait = &sim_idle_wait;

    (void)state;

    assert_int_equal(sizeof(sim_idle_wait), sizeof(sim_atomic_bool_t));
    sim_atomic_bool_put(idle_wait, true);
    assert_true(sim_atomic_bool_get(idle_wait));
    sim_atomic_bool_put(idle_wait, false);
    assert_false(sim_atomic_bool_get(idle_wait));
}

/* The latency in instructions is the rate times the latency in ns, held
 * between the minimum and INT32_MAX. Zero, negative and overflowing inputs
 * must neither wrap nor drop the cap below the minimum. */
static void test_interrupt_latency_is_clamped(void **state)
{
    static const struct {
        uint64_t ips;
        int32_t latency_ns;
        int32_t expected;
    } cases[] = {
        { 5000000, 4000, 20 },                /* typical 5 MIPS: 20 */
        { 100000000, 4000, 400 },             /* a faster host */
        { 3000000000u, 4000, 12000 },         /* beyond a 32-bit rate */
        { 0, 4000, AIO_MIN_INST_LATENCY },    /* no rate known */
        { 1000000, 4000, AIO_MIN_INST_LATENCY }, /* below the minimum */
        { 5000000, 0, AIO_MIN_INST_LATENCY },    /* no latency */
        { 5000000, -4000, AIO_MIN_INST_LATENCY }, /* negative latency */
        { 1000000000000000000u, 4000, INT32_MAX }, /* overflows int32_t */
        { UINT64_MAX / 4000, 4000, INT32_MAX },   /* largest exact product */
        { UINT64_MAX / 4000 + 1, 4000, INT32_MAX }, /* product overflows */
        { UINT64_MAX, INT32_MAX, INT32_MAX },     /* both at their limits */
    };
    const int32_t saved = sim_asynch_latency;

    (void)state;
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        sim_asynch_latency = cases[i].latency_ns;
        aio_set_interrupt_latency(cases[i].ips);
        assert_int_equal(sim_asynch_inst_latency, cases[i].expected);
    }
    sim_asynch_latency = saved;
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup(test_idle_wait_is_atomic_bool, setup_aio_fixture),
        cmocka_unit_test_setup(test_interrupt_latency_is_clamped, setup_aio_fixture),
        cmocka_unit_test_setup(test_posted_unit_is_queued_and_runs_once, setup_aio_fixture),
        cmocka_unit_test_setup(test_short_delays_run_in_post_order, setup_aio_fixture),
        cmocka_unit_test_setup(test_notbefore_post_is_not_shortened, setup_aio_fixture),
        cmocka_unit_test_setup(test_second_post_activate_ignored_abs_replaces, setup_aio_fixture),
        cmocka_unit_test_setup(test_completion_check_runs_before_posted_action, setup_aio_fixture),
        cmocka_unit_test_setup(test_completion_that_requeues_skips_the_action, setup_aio_fixture),
        cmocka_unit_test_setup(test_bursts_are_capped_while_async_is_enabled, setup_aio_fixture),
        cmocka_unit_test_setup(test_capped_bursts_keep_time_exact, setup_aio_fixture),
        cmocka_unit_test_setup(test_a_is_active_hook_counts_as_pending, setup_aio_fixture),
        cmocka_unit_test_setup(test_concurrent_post_and_run, setup_aio_fixture),
    };
    int failures;

    aio_init();
    failures = cmocka_run_group_tests(tests, NULL, NULL);
    aio_cleanup();
    return failures;
}

#else /* !defined(SIM_ASYNCH_IO) */

int main(void)
{
    return 0; /* Nothing to test without asynchronous I/O. */
}

#endif /* defined(SIM_ASYNCH_IO) */
