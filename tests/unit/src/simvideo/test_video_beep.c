/* test_video_beep.c: the beep state machine, sample by sample */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <stdint.h>
#include <string.h>

#include "test_cmocka.h"

#include "simvideo/video_beep.h"

/* A recognizable 5-sample "tone": 1, 2, 3, 4, 5. */
static const int16_t tone[5] = {1, 2, 3, 4, 5};

#define GAP 3

static vid_beep_t beep;

static int setup_beep(void **state)
{
    (void)state;
    vid_beep_init(&beep, tone, 5, GAP, 2);
    return 0;
}

/* Fill n samples and compare them with want. */
static void assert_fill(size_t n, const int16_t *want)
{
    int16_t out[64];

    memset(out, 0x55, sizeof(out));
    vid_beep_fill(&beep, out, n);
    assert_memory_equal(out, want, n * sizeof(*out));
    assert_int_equal(out[n], 0x5555); /* nothing written beyond n */
}

static void test_idle_is_silent(void **state)
{
    static const int16_t silence[8] = {0};

    (void)state;
    assert_true(vid_beep_is_idle(&beep));
    assert_fill(8, silence);
    assert_true(vid_beep_is_idle(&beep));
}

static void test_one_beep_plays_the_tone_once(void **state)
{
    static const int16_t want[8] = {1, 2, 3, 4, 5, 0, 0, 0};
    static const int16_t silence[4] = {0};

    (void)state;
    assert_true(vid_beep_request(&beep)); /* was idle: start audio */
    assert_false(vid_beep_is_idle(&beep));
    assert_fill(8, want);
    assert_true(vid_beep_is_idle(&beep));
    assert_fill(4, silence);
}

static void test_tone_spans_buffers(void **state)
{
    static const int16_t first[2] = {1, 2};
    static const int16_t second[2] = {3, 4};
    static const int16_t third[3] = {5, 0, 0};

    (void)state;
    vid_beep_request(&beep);
    assert_fill(2, first);
    assert_int_equal(beep.state, VID_BEEP_TONE);
    assert_fill(2, second);
    assert_fill(3, third);
    assert_true(vid_beep_is_idle(&beep));
}

static void test_tone_ending_on_a_buffer_boundary_is_done(void **state)
{
    static const int16_t want[5] = {1, 2, 3, 4, 5};
    static const int16_t silence[2] = {0};

    (void)state;
    vid_beep_request(&beep);
    assert_fill(5, want);
    assert_int_equal(beep.state, VID_BEEP_DONE);
    assert_false(vid_beep_is_idle(&beep)); /* audio keeps running */
    assert_fill(2, silence);
    assert_true(vid_beep_is_idle(&beep));
}

static void test_beeps_during_a_tone_follow_after_a_gap(void **state)
{
    static const int16_t want[18] = {1, 2, 3, 4, 5, 0, 0, 0, 1, 2, 3, 4, 5, 0, 0, 0, 1, 2};

    (void)state;
    assert_true(vid_beep_request(&beep));
    assert_false(vid_beep_request(&beep)); /* already running */
    assert_false(vid_beep_request(&beep));
    assert_int_equal(beep.pending, 2);
    assert_fill(18, want);
    assert_int_equal(beep.pending, 0);
    assert_int_equal(beep.state, VID_BEEP_TONE);
}

static void test_a_beep_during_the_gap_is_counted(void **state)
{
    static const int16_t head[6] = {1, 2, 3, 4, 5, 0};
    static const int16_t tail[18] = {0, 0, 1, 2, 3, 4, 5, 0, 0, 0, 1, 2, 3, 4, 5, 0, 0, 0};

    (void)state;
    vid_beep_request(&beep);
    vid_beep_request(&beep);
    assert_fill(6, head);
    assert_int_equal(beep.state, VID_BEEP_GAP);
    vid_beep_request(&beep);
    assert_fill(18, tail);
    assert_true(vid_beep_is_idle(&beep));
}

static void test_requests_beyond_the_limit_are_dropped(void **state)
{
    int16_t out[64];
    int i, tones = 0;

    (void)state;
    for (i = 0; i < 10; i++)
        vid_beep_request(&beep);
    assert_int_equal(beep.pending, 2);
    vid_beep_fill(&beep, out, 64);
    for (i = 0; i < 64; i++)
        tones += (out[i] == 1);
    assert_int_equal(tones, 3); /* the first beep plus two pending */
}

static void test_a_beep_while_done_restarts_without_a_gap(void **state)
{
    static const int16_t first[5] = {1, 2, 3, 4, 5};
    static const int16_t again[6] = {1, 2, 3, 4, 5, 0};

    (void)state;
    vid_beep_request(&beep);
    assert_fill(5, first);
    assert_int_equal(beep.state, VID_BEEP_DONE);
    assert_false(vid_beep_request(&beep)); /* audio is still running */
    assert_fill(6, again);
}

static void test_state_names(void **state)
{
    (void)state;
    assert_string_equal(vid_beep_state_name(VID_BEEP_IDLE), "IDLE");
    assert_string_equal(vid_beep_state_name(VID_BEEP_GAP), "GAP");
    assert_string_equal(vid_beep_state_name(VID_BEEP_DONE), "DONE");
    assert_string_equal(vid_beep_state_name((vid_beep_state_t)42), "?");
}

static void test_sample_counts(void **state)
{
    (void)state;
    assert_int_equal(vid_beep_samples(400, 11025), 4410);
    assert_int_equal(vid_beep_samples(90, 11025), 992);
    assert_int_equal(vid_beep_samples(0, 11025), 0);
    assert_int_equal(vid_beep_samples(-5, 11025), 0);
}

static void test_tone_is_a_sine_at_the_frequency(void **state)
{
    int16_t out[8];

    (void)state;
    /* A quarter of the sample rate: one cycle every 4 samples. */
    vid_beep_make_tone(out, 8, 1000, 4000, 20000);
    assert_int_equal(out[0], 0);
    assert_int_equal(out[1], 20000);
    assert_int_equal(out[2], 0);
    assert_int_equal(out[3], -20000);
    assert_int_equal(out[4], 0);
    assert_int_equal(out[5], 20000);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup(test_idle_is_silent, setup_beep),
        cmocka_unit_test_setup(test_one_beep_plays_the_tone_once, setup_beep),
        cmocka_unit_test_setup(test_tone_spans_buffers, setup_beep),
        cmocka_unit_test_setup(test_tone_ending_on_a_buffer_boundary_is_done, setup_beep),
        cmocka_unit_test_setup(test_beeps_during_a_tone_follow_after_a_gap, setup_beep),
        cmocka_unit_test_setup(test_a_beep_during_the_gap_is_counted, setup_beep),
        cmocka_unit_test_setup(test_requests_beyond_the_limit_are_dropped, setup_beep),
        cmocka_unit_test_setup(test_a_beep_while_done_restarts_without_a_gap, setup_beep),
        cmocka_unit_test(test_state_names),
        cmocka_unit_test(test_sample_counts),
        cmocka_unit_test(test_tone_is_a_sine_at_the_frequency),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
