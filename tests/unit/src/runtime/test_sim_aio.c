// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Unit tests for the asynchronous event queue (src/runtime/sim_aio.c).
 *
 * Other threads (network readers, disk threads) post UNIT activations with
 * sim_aio_activate(); the simulator's main thread drains them with
 * sim_aio_update_queue(). The queue links UNITs through UNIT::a_next and
 * guards each UNIT with the atomic UNIT::a_is_queued flag, which is also the
 * hand-off point: once the main thread clears it, any other thread may claim
 * the UNIT and rewrite a_next at once. The drain must therefore be completely
 * finished with the UNIT's queue state before it clears the flag.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "test_cmocka.h"

#include "sim_defs.h"
#include "sim_threads.h"
#include "test_simh_personality.h"

#if defined(SIM_ASYNCH_IO)

#    define NUM_UNITS 4
#    define STRESS_POSTS 200000

static UNIT units[NUM_UNITS];
static int callback_count;
static int callback_state_errors;
static bool check_released_state; /* only valid with no other poster running */

/* Activation callback: counts the call and, when no other thread can be
 * posting, checks that the drain released the UNIT cleanly before calling it.
 * (With a concurrent poster the UNIT may legitimately be queued again by the
 * time the callback runs, so the check is off for the stress test.) */
static t_stat counting_activate(UNIT *uptr, int32_t interval)
{
    (void)interval;

    ++callback_count;
    if (check_released_state) {
        if (uptr->a_next != NULL)
            ++callback_state_errors;
        if ((bool)sim_atomic_get(&uptr->a_is_queued))
            ++callback_state_errors;
    }
    return SCPE_OK;
}

/* Callback that immediately posts the same UNIT again, as another thread
 * could the moment the drain releases it. */
static t_stat reposting_activate(UNIT *uptr, int32_t interval)
{
    (void)interval;

    ++callback_count;
    if (callback_count < 3)
        sim_aio_activate(reposting_activate, uptr, 1);
    return SCPE_OK;
}

/* Initialize the AIO state and the test UNITs. */
static int setup_aio_fixture(void **state)
{
    (void)state;

    memset(units, 0, sizeof(units));
    for (size_t i = 0; i < NUM_UNITS; i++)
        aio_init_unit(&units[i]);
    callback_count = 0;
    callback_state_errors = 0;
    check_released_state = true;
    return 0;
}

/* Draining an empty queue does nothing. */
static void test_drain_empty_queue(void **state)
{
    (void)state;

    assert_int_equal(sim_aio_update_queue(), 0);
    assert_int_equal(callback_count, 0);
}

/* A posted UNIT is activated once, and is claimable again afterwards. */
static void test_posted_unit_is_activated_once(void **state)
{
    (void)state;

    sim_aio_activate(counting_activate, &units[0], 5);
    assert_true((bool)sim_atomic_get(&units[0].a_is_queued));

    assert_int_equal(sim_aio_update_queue(), 1);
    assert_int_equal(callback_count, 1);
    assert_int_equal(callback_state_errors, 0);
    assert_false((bool)sim_atomic_get(&units[0].a_is_queued));
    assert_null(units[0].a_next);

    assert_int_equal(sim_aio_update_queue(), 0);
    assert_int_equal(callback_count, 1);
}

/* Every UNIT on the queue is activated, each with a clean released state. */
static void test_all_posted_units_are_activated(void **state)
{
    (void)state;

    for (size_t i = 0; i < NUM_UNITS; i++)
        sim_aio_activate(counting_activate, &units[i], 1);

    assert_int_equal(sim_aio_update_queue(), NUM_UNITS);
    assert_int_equal(callback_count, NUM_UNITS);
    assert_int_equal(callback_state_errors, 0);
    for (size_t i = 0; i < NUM_UNITS; i++) {
        assert_false((bool)sim_atomic_get(&units[i].a_is_queued));
        assert_null(units[i].a_next);
    }
}

/* A UNIT posted again from inside its own callback is queued intact and
 * delivered by the next drain. */
static void test_unit_reposted_during_callback_is_not_lost(void **state)
{
    (void)state;

    sim_aio_activate(reposting_activate, &units[1], 1);

    assert_int_equal(sim_aio_update_queue(), 1);
    assert_int_equal(callback_count, 1);
    assert_true((bool)sim_atomic_get(&units[1].a_is_queued));
    assert_int_equal(sim_aio_update_queue(), 1);
    assert_int_equal(callback_count, 2);
    assert_int_equal(sim_aio_update_queue(), 1);
    assert_int_equal(callback_count, 3);
    assert_int_equal(sim_aio_update_queue(), 0);
    assert_false((bool)sim_atomic_get(&units[1].a_is_queued));
    assert_null(units[1].a_next);
}

/* Context shared with the posting thread. */
struct poster {
    volatile int done;
    int posted;
};

/* Post STRESS_POSTS activations across the UNITs, waiting for each UNIT to be
 * released by the main thread before claiming it again. */
static THREAD_FUNC_DEFN(poster_thread)
{
    struct poster *poster = arg;

    for (int i = 0; i < STRESS_POSTS; i++) {
        UNIT *uptr = &units[i % NUM_UNITS];

        while ((bool)sim_atomic_get(&uptr->a_is_queued))
            sim_thread_yield();
        sim_aio_activate(counting_activate, uptr, 1);
        ++poster->posted;
    }
    poster->done = 1;
    return THREAD_FUNC_RETURN(0);
}

/* Smoke test for the hand-off: one thread posts while the main thread drains.
 * Every post must be delivered exactly once with a clean state, and the queue
 * must stay well formed. A corrupted link crashes or hangs this test.
 *
 * The window this guards (the drain touching a UNIT after releasing it) is a
 * few instructions wide, so this cannot fail deterministically; it exercises
 * the real concurrent path as hard as is practical. */
static void test_concurrent_post_and_drain(void **state)
{
    struct poster poster = {0, 0};
    sim_thread_t thread;

    (void)state;

    check_released_state = false;
    assert_int_equal(sim_thread_create(&thread, poster_thread, &poster), 0);
    while (!poster.done)
        (void)sim_aio_update_queue();
    sim_thread_join(thread, NULL);
    while (sim_aio_update_queue() != 0)
        ;

    assert_int_equal(poster.posted, STRESS_POSTS);
    assert_int_equal(callback_count, STRESS_POSTS);
    for (size_t i = 0; i < NUM_UNITS; i++) {
        assert_false((bool)sim_atomic_get(&units[i].a_is_queued));
        assert_null(units[i].a_next);
    }
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup(test_drain_empty_queue, setup_aio_fixture),
        cmocka_unit_test_setup(test_posted_unit_is_activated_once, setup_aio_fixture),
        cmocka_unit_test_setup(test_all_posted_units_are_activated, setup_aio_fixture),
        cmocka_unit_test_setup(test_unit_reposted_during_callback_is_not_lost, setup_aio_fixture),
        cmocka_unit_test_setup(test_concurrent_post_and_drain, setup_aio_fixture),
    };
    int failures;

    aio_init();
    failures = cmocka_run_group_tests(tests, NULL, NULL);
    aio_cleanup();
    return failures;
}

#else  /* !defined(SIM_ASYNCH_IO) */

int main(void)
{
    return 0; /* Nothing to test without asynchronous I/O. */
}

#endif /* defined(SIM_ASYNCH_IO) */
