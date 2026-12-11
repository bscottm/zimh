// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Unit tests for the asynchronous event queue (src/runtime/sim_aio.c).
 *
 * Other threads (network readers, disk threads) post UNIT activations with
 * sim_aio_activate(); the simulator's main thread carries them out with
 * sim_aio_update_queue(). Posts wait, oldest first, in a small queue of by-value
 * records guarded by a mutex; a UNIT has at most one post waiting, and a UNIT
 * stays visibly pending until its post is carried out.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "test_cmocka.h"

#include "scp.h"
#include "sim_defs.h"
#include "sim_threads.h"
#include "simevents/sim_event_queue.h"
#include "test_simh_personality.h"

#if defined(SIM_ASYNCH_IO)

#    define NUM_UNITS 4
#    define MANY_UNITS 40
#    define STRESS_POSTS 200000

static UNIT units[NUM_UNITS];
static UNIT many_units[MANY_UNITS];
static int callback_count;
static int callback_interval;
static int callback_order[MANY_UNITS];
static int completion_count;
static int nested_calls;

/* Activation callback: counts the call and records the unit and delay. */
static t_stat counting_activate(UNIT *uptr, int32_t interval)
{
    if (callback_count < MANY_UNITS)
        callback_order[callback_count] = (int)(uptr - many_units);
    ++callback_count;
    callback_interval = interval;
    return SCPE_OK;
}

/* Callback that immediately posts the same UNIT again, as another thread
 * could the moment the drain takes it. */
static t_stat reposting_activate(UNIT *uptr, int32_t interval)
{
    (void)interval;

    ++callback_count;
    if (callback_count < 3)
        sim_aio_activate(reposting_activate, uptr, 1);
    return SCPE_OK;
}

/* Callback that drains the queue again from inside the drain, as sim_cancel
 * does when an activation cancels a UNIT. */
static t_stat nesting_activate(UNIT *uptr, int32_t interval)
{
    (void)uptr;
    (void)interval;

    ++callback_count;
    if (nested_calls++ == 0)
        (void)sim_aio_update_queue();
    return SCPE_OK;
}

static void completion_check(UNIT *uptr)
{
    (void)uptr;
    ++completion_count;
}

/* Reset the test UNITs and the counters, and drain anything left over. */
static int setup_aio_fixture(void **state)
{
    (void)state;

    (void)sim_aio_update_queue();
    sim_cancel_all_events();
    sim_equeue_reset();
    memset(units, 0, sizeof(units));
    memset(many_units, 0, sizeof(many_units));
    callback_count = 0;
    callback_interval = -1;
    memset(callback_order, 0, sizeof(callback_order));
    completion_count = 0;
    nested_calls = 0;
    sim_asynch_inst_latency = 20;
    return 0;
}

/* Draining an empty queue does nothing. */
static void test_drain_empty_queue(void **state)
{
    (void)state;

    assert_int_equal(sim_aio_update_queue(), 0);
    assert_int_equal(callback_count, 0);
}

/* A posted UNIT is activated once, and may be posted again afterwards. */
static void test_posted_unit_is_activated_once(void **state)
{
    int32_t posted_delay = 0;

    (void)state;

    assert_false(sim_aio_posted_time(&many_units[0], NULL));
    sim_aio_activate(counting_activate, &many_units[0], 100);
    assert_true(sim_aio_posted_time(&many_units[0], &posted_delay));
    assert_int_equal(posted_delay, 100);
    assert_true(unit_has_aio_pending(&many_units[0]));

    assert_int_equal(sim_aio_update_queue(), 1);
    assert_int_equal(callback_count, 1);
    assert_false(sim_aio_posted_time(&many_units[0], NULL));
    assert_false(unit_has_aio_pending(&many_units[0]));

    assert_int_equal(sim_aio_update_queue(), 0);
    assert_int_equal(callback_count, 1);
}

/* Posts are carried out in the order they were made. */
static void test_posts_are_carried_out_in_order(void **state)
{
    (void)state;

    sim_aio_activate(counting_activate, &many_units[2], 1);
    sim_aio_activate(counting_activate, &many_units[0], 1);
    sim_aio_activate(counting_activate, &many_units[3], 1);
    sim_aio_activate(counting_activate, &many_units[1], 1);

    assert_int_equal(sim_aio_update_queue(), 4);
    assert_int_equal(callback_count, 4);
    assert_int_equal(callback_order[0], 2);
    assert_int_equal(callback_order[1], 0);
    assert_int_equal(callback_order[2], 3);
    assert_int_equal(callback_order[3], 1);
}

/* More posts than the queue's first allocation. */
static void test_queue_grows_for_many_posts(void **state)
{
    (void)state;

    for (size_t i = 0; i < MANY_UNITS; i++)
        sim_aio_activate(counting_activate, &many_units[i], 1);

    assert_int_equal(sim_aio_update_queue(), MANY_UNITS);
    assert_int_equal(callback_count, MANY_UNITS);
    for (int i = 0; i < MANY_UNITS; i++)
        assert_int_equal(callback_order[i], i);
}

/* Delays are shortened by half the interrupt latency, never below zero. */
static void test_delay_is_adjusted_for_latency(void **state)
{
    (void)state;

    sim_aio_activate(counting_activate, &many_units[0], 100);
    assert_int_equal(sim_aio_update_queue(), 1);
    assert_int_equal(callback_interval, 100 - (20 + 1) / 2);

    sim_aio_activate(counting_activate, &many_units[1], 5);
    assert_int_equal(sim_aio_update_queue(), 1);
    assert_int_equal(callback_interval, 0);
}

/* An activation not before a time is not shortened: the time is exact. */
static void test_notbefore_delay_is_not_adjusted(void **state)
{
    int32_t rtime = (int32_t)(sim_grtime() + 50);

    (void)state;

    sim_aio_activate(sim_activate_notbefore, &many_units[0], rtime);
    assert_int_equal(sim_aio_update_queue(), 1);
    assert_true(sim_is_active(&many_units[0]));
    assert_int_equal(sim_activate_time(&many_units[0]), 51);
    assert_int_equal(sim_cancel(&many_units[0]), SCPE_OK);
}

/* Posting a UNIT that already has a post waiting keeps the first delay and
 * turns the activation absolute (the UNIT is re-queued, not left alone). */
static void test_second_post_makes_activation_absolute(void **state)
{
    int32_t posted_delay = 0;

    (void)state;

    sim_aio_activate(counting_activate, &many_units[0], 100);
    sim_aio_activate(counting_activate, &many_units[0], 7);

    assert_true(sim_aio_posted_time(&many_units[0], &posted_delay));
    assert_int_equal(posted_delay, 100);
    assert_int_equal(sim_aio_update_queue(), 1);
    assert_int_equal(callback_count, 0); /* sim_activate_abs ran instead */
    assert_true(sim_is_active(&many_units[0]));
    assert_int_equal(sim_cancel(&many_units[0]), SCPE_OK);
}

/* The completion check runs after the activation. */
static void test_completion_check_runs_after_activation(void **state)
{
    (void)state;

    many_units[0].a_check_completion = completion_check;
    sim_aio_activate(counting_activate, &many_units[0], 1);
    sim_aio_activate(counting_activate, &many_units[1], 1); /* has no check */
    assert_int_equal(sim_aio_update_queue(), 2);
    assert_int_equal(callback_count, 2);
    assert_int_equal(completion_count, 1);
}

/* A UNIT posted again from inside its own activation is delivered by the next
 * drain, not the one that is running. */
static void test_unit_reposted_during_callback_is_not_lost(void **state)
{
    (void)state;

    sim_aio_activate(reposting_activate, &units[1], 1);

    assert_int_equal(sim_aio_update_queue(), 1);
    assert_int_equal(callback_count, 1);
    assert_true(sim_aio_posted_time(&units[1], NULL));
    assert_int_equal(sim_aio_update_queue(), 1);
    assert_int_equal(callback_count, 2);
    assert_int_equal(sim_aio_update_queue(), 1);
    assert_int_equal(callback_count, 3);
    assert_int_equal(sim_aio_update_queue(), 0);
    assert_false(sim_aio_posted_time(&units[1], NULL));
}

/* A drain started from inside an activation carries out the posts that remain,
 * and the outer drain neither repeats nor loses any. */
static void test_nested_drain_delivers_each_post_once(void **state)
{
    (void)state;

    sim_aio_activate(nesting_activate, &units[0], 1);
    sim_aio_activate(nesting_activate, &units[1], 1);
    sim_aio_activate(nesting_activate, &units[2], 1);

    assert_int_equal(sim_aio_update_queue(), 1); /* the nested call took 2 */
    assert_int_equal(callback_count, 3);
    assert_int_equal(sim_aio_update_queue(), 0);
    for (size_t i = 0; i < 3; i++)
        assert_false(sim_aio_posted_time(&units[i], NULL));
}

/* A UNIT is still pending while it waits behind others in a drain. */
static t_stat checking_pending_activate(UNIT *uptr, int32_t interval)
{
    (void)interval;

    ++callback_count;
    if (uptr == &units[0]) {
        assert_false(sim_aio_posted_time(&units[0], NULL)); /* mine is taken */
        assert_true(sim_aio_posted_time(&units[1], NULL));  /* theirs is not */
    }
    return SCPE_OK;
}

static void test_unit_waiting_in_a_drain_is_still_pending(void **state)
{
    (void)state;

    sim_aio_activate(checking_pending_activate, &units[0], 1);
    sim_aio_activate(checking_pending_activate, &units[1], 1);
    assert_int_equal(sim_aio_update_queue(), 2);
    assert_int_equal(callback_count, 2);
}

/* The waiting posts can be listed, oldest first, up to a limit. */
static void test_pending_events_are_listed(void **state)
{
    UNIT *listed[4];
    int32_t times[4];

    (void)state;

    assert_int_equal((int)sim_aio_pending_events(listed, times, 4), 0);

    sim_aio_activate(counting_activate, &units[2], 30);
    sim_aio_activate(counting_activate, &units[0], 10);
    sim_aio_activate(counting_activate, &units[1], 20);

    assert_int_equal((int)sim_aio_pending_events(listed, times, 4), 3);
    assert_ptr_equal(listed[0], &units[2]);
    assert_int_equal(times[0], 30);
    assert_ptr_equal(listed[1], &units[0]);
    assert_int_equal(times[1], 10);
    assert_ptr_equal(listed[2], &units[1]);
    assert_int_equal(times[2], 20);
    assert_int_equal((int)sim_aio_pending_events(listed, times, 2), 2);
    assert_false(sim_aio_posted_time(&units[3], NULL)); /* others waiting */
    assert_int_equal(sim_aio_update_queue(), 3);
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
    int posted;
};

/* Post STRESS_POSTS activations across the UNITs, waiting for each UNIT's last
 * post to be carried out by the main thread before posting it again. */
static THREAD_FUNC_DEFN(poster_thread)
{
    struct poster *poster = arg;

    for (int i = 0; i < STRESS_POSTS; i++) {
        UNIT *uptr = &many_units[i % NUM_UNITS];

        while (sim_aio_posted_time(uptr, NULL))
            sim_thread_yield();
        sim_aio_activate(counting_activate, uptr, 1);
        ++poster->posted;
    }
    poster->done = 1;
    return THREAD_FUNC_RETURN(0);
}

/* Smoke test for the hand-off: one thread posts while the main thread drains.
 * Every post must be delivered exactly once, and the queue must stay well
 * formed. A lost or doubled post fails the counts; a corrupted queue crashes
 * or hangs this test.
 *
 * This cannot fail deterministically; it exercises the real concurrent path as
 * hard as is practical. */
static void test_concurrent_post_and_drain(void **state)
{
    struct poster poster = {0, 0};
    sim_thread_t thread;

    (void)state;

    assert_int_equal(sim_thread_create(&thread, poster_thread, &poster), 0);
    while (!poster.done)
        (void)sim_aio_update_queue();
    sim_thread_join(thread, NULL);
    while (sim_aio_update_queue() != 0)
        ;

    assert_int_equal(poster.posted, STRESS_POSTS);
    assert_int_equal(callback_count, STRESS_POSTS);
    for (size_t i = 0; i < NUM_UNITS; i++)
        assert_false(sim_aio_posted_time(&many_units[i], NULL));
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup(test_drain_empty_queue, setup_aio_fixture),
        cmocka_unit_test_setup(test_posted_unit_is_activated_once, setup_aio_fixture),
        cmocka_unit_test_setup(test_posts_are_carried_out_in_order, setup_aio_fixture),
        cmocka_unit_test_setup(test_queue_grows_for_many_posts, setup_aio_fixture),
        cmocka_unit_test_setup(test_delay_is_adjusted_for_latency, setup_aio_fixture),
        cmocka_unit_test_setup(test_notbefore_delay_is_not_adjusted, setup_aio_fixture),
        cmocka_unit_test_setup(test_second_post_makes_activation_absolute, setup_aio_fixture),
        cmocka_unit_test_setup(test_completion_check_runs_after_activation, setup_aio_fixture),
        cmocka_unit_test_setup(test_unit_reposted_during_callback_is_not_lost, setup_aio_fixture),
        cmocka_unit_test_setup(test_nested_drain_delivers_each_post_once, setup_aio_fixture),
        cmocka_unit_test_setup(test_unit_waiting_in_a_drain_is_still_pending, setup_aio_fixture),
        cmocka_unit_test_setup(test_pending_events_are_listed, setup_aio_fixture),
        cmocka_unit_test_setup(test_a_is_active_hook_counts_as_pending, setup_aio_fixture),
        cmocka_unit_test_setup(test_concurrent_post_and_drain, setup_aio_fixture),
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
