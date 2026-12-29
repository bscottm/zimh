/* test_video_frame.c: frame pacing and step clocks */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <stdint.h>

#include "test_cmocka.h"

#include "simvideo/video_frame.h"

static void test_deadline_reached_at_and_after(void **state)
{
    (void)state;
    assert_false(vid_ms_reached(100, 99));
    assert_true(vid_ms_reached(100, 100));
    assert_true(vid_ms_reached(100, 101));
    assert_int_equal(vid_ms_until(100, 90), 10);
    assert_int_equal(vid_ms_until(100, 100), 0);
    assert_int_equal(vid_ms_until(100, 150), 0);
}

static void test_deadline_survives_tick_wraparound(void **state)
{
    (void)state;
    /* SDL_GetTicks() wraps after 49.7 days. */
    assert_false(vid_ms_reached(5, 0xfffffff0u));
    assert_int_equal(vid_ms_until(5, 0xfffffff0u), 21);
    assert_true(vid_ms_reached(0xfffffff0u, 5));
    assert_int_equal(vid_ms_until(0xfffffff0u, 5), 0);
}

static void test_clock_fires_once_per_period(void **state)
{
    vid_clock_t c;
    uint32_t now;
    int fired = 0;

    (void)state;
    vid_clock_start(&c, 10, 1000);
    assert_false(vid_clock_tick(&c, 1000));
    assert_int_equal(vid_clock_wait(&c, 1000), 10);
    for (now = 1001; now <= 1100; now++)
        fired += vid_clock_tick(&c, now);
    assert_int_equal(fired, 10);
    assert_int_equal(vid_clock_wait(&c, 1100), 10);
}

static void test_late_clock_keeps_its_phase(void **state)
{
    vid_clock_t c;

    (void)state;
    vid_clock_start(&c, 10, 0);
    /* Serviced 4 ms late: the next deadline is still on the 10 ms grid,
       so lateness does not accumulate. */
    assert_true(vid_clock_tick(&c, 14));
    assert_int_equal(vid_clock_wait(&c, 14), 6);
}

static void test_stalled_clock_does_not_burst(void **state)
{
    vid_clock_t c;

    (void)state;
    vid_clock_start(&c, 10, 0);
    /* The loop was stuck for a second: fire once, then a full period. */
    assert_true(vid_clock_tick(&c, 1005));
    assert_false(vid_clock_tick(&c, 1005));
    assert_int_equal(vid_clock_wait(&c, 1005), 10);
}

static void test_sleep_keeps_the_earliest_deadline(void **state)
{
    int sleep = -1;

    (void)state;
    vid_sleep_until(&sleep, 40);
    assert_int_equal(sleep, 40);
    vid_sleep_until(&sleep, 50);
    assert_int_equal(sleep, 40);
    vid_sleep_until(&sleep, 3);
    assert_int_equal(sleep, 3);
    vid_sleep_until(&sleep, 0);
    assert_int_equal(sleep, 0);
}

static void test_sleep_clamps_long_waits(void **state)
{
    int sleep = -1;

    (void)state;
    vid_sleep_until(&sleep, 0xffffffffu);
    assert_true(sleep > 0);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        // clang-format off
        cmocka_unit_test(test_deadline_reached_at_and_after),
        cmocka_unit_test(test_deadline_survives_tick_wraparound),
        cmocka_unit_test(test_clock_fires_once_per_period),
        cmocka_unit_test(test_late_clock_keeps_its_phase),
        cmocka_unit_test(test_stalled_clock_does_not_burst),
        cmocka_unit_test(test_sleep_keeps_the_earliest_deadline),
        cmocka_unit_test(test_sleep_clamps_long_waits),
        // clang-format on
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
