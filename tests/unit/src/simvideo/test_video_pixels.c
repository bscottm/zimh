/* test_video_pixels.c: frame buffer drawing, clipping, blending */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <stdint.h>

#include "test_cmocka.h"

#include "simvideo/video_pixels.h"

static uint32_t argb(uint32_t a, uint32_t r, uint32_t g, uint32_t b)
{
    return (a << 24) | (r << 16) | (g << 8) | b;
}

static vid_rect_t rect(int x, int y, int w, int h)
{
    vid_rect_t r = {x, y, w, h};
    return r;
}

static void assert_rect(vid_rect_t r, int x, int y, int w, int h)
{
    assert_int_equal(r.x, x);
    assert_int_equal(r.y, y);
    assert_int_equal(r.w, w);
    assert_int_equal(r.h, h);
}

/* --- Blending ------------------------------------------------------------ */

static void test_blend_none_replaces(void **state)
{
    (void)state;
    assert_int_equal(vid_blend_pixel(0xffffffffu, 0x12345678u, VID_BLEND_NONE), 0x12345678u);
}

static void test_blend_opaque_source_replaces(void **state)
{
    (void)state;
    assert_int_equal(vid_blend_pixel(argb(255, 10, 20, 30), argb(255, 200, 100, 50), VID_BLEND_BLEND),
                     argb(255, 200, 100, 50));
}

static void test_blend_transparent_source_keeps_frame(void **state)
{
    (void)state;
    assert_int_equal(vid_blend_pixel(argb(255, 10, 20, 30), argb(0, 200, 100, 50), VID_BLEND_BLEND),
                     argb(255, 10, 20, 30));
}

static void test_blend_half_alpha_mixes(void **state)
{
    uint32_t p;

    (void)state;
    /* srcA = 128: 200 * 128/255 + 0 * 127/255 = 100.39, rounded down. */
    p = vid_blend_pixel(argb(255, 0, 0, 0), argb(128, 200, 100, 255), VID_BLEND_BLEND);
    assert_int_equal(p, argb(255, 100, 50, 128));
}

static void test_blend_alpha_accumulates(void **state)
{
    (void)state;
    /* dstA = srcA + dstA * (1 - srcA) = 128 + 0 = 128 over transparent. */
    assert_int_equal(vid_blend_pixel(0, argb(128, 0, 0, 0), VID_BLEND_BLEND) >> 24, 128);
}

/* The kx10 color scope fades its frame by blending translucent black over
   it again and again; it must reach black, not stall short of it. */
static void test_repeated_fade_reaches_black(void **state)
{
    uint32_t p = argb(255, 255, 255, 255);
    int i;

    (void)state;
    for (i = 0; i < 200; i++)
        p = vid_blend_pixel(p, argb(32, 0, 0, 0), VID_BLEND_BLEND);
    assert_int_equal(p, argb(255, 0, 0, 0));
}

static void test_add_saturates_and_keeps_alpha(void **state)
{
    (void)state;
    assert_int_equal(vid_blend_pixel(argb(77, 200, 10, 0), argb(255, 100, 10, 0), VID_BLEND_ADD), argb(77, 255, 20, 0));
    /* Source alpha scales what is added. */
    assert_int_equal(vid_blend_pixel(argb(255, 0, 0, 0), argb(0, 100, 100, 100), VID_BLEND_ADD), argb(255, 0, 0, 0));
}

static void test_mod_multiplies_and_keeps_alpha(void **state)
{
    (void)state;
    assert_int_equal(vid_blend_pixel(argb(77, 255, 128, 0), argb(0, 128, 255, 255), VID_BLEND_MOD),
                     argb(77, 128, 128, 0));
}

/* For every alpha, blending white over black gives exactly that level, so
   the rounding is exact at the ends and monotonic in between. */
static void test_blend_levels_are_exact(void **state)
{
    uint32_t a, prev = 0;

    (void)state;
    for (a = 0; a <= 255; a++) {
        uint32_t p = vid_blend_pixel(argb(255, 0, 0, 0), argb(a, 255, 255, 255), VID_BLEND_BLEND);

        assert_int_equal(p & 0xff, a);
        assert_true((p & 0xff) >= prev);
        prev = p & 0xff;
    }
}

/* --- Rectangles ---------------------------------------------------------- */

static void test_union_of_empty_and_rect_is_rect(void **state)
{
    vid_rect_t acc = rect(0, 0, 0, 0);

    (void)state;
    vid_rect_union(&acc, rect(3, 4, 5, 6));
    assert_rect(acc, 3, 4, 5, 6);
    vid_rect_union(&acc, rect(100, 100, 0, 9)); /* empty: no change */
    assert_rect(acc, 3, 4, 5, 6);
}

static void test_union_covers_both(void **state)
{
    vid_rect_t acc = rect(10, 10, 5, 5);

    (void)state;
    vid_rect_union(&acc, rect(2, 12, 4, 10));
    assert_rect(acc, 2, 10, 13, 12);
    vid_rect_union(&acc, rect(5, 11, 1, 1)); /* inside: no change */
    assert_rect(acc, 2, 10, 13, 12);
}

static void test_rect_emptiness(void **state)
{
    (void)state;
    assert_true(vid_rect_is_empty(rect(0, 0, 0, 5)));
    assert_true(vid_rect_is_empty(rect(0, 0, 5, -1)));
    assert_false(vid_rect_is_empty(rect(-3, -3, 1, 1)));
}

/* --- Clipping ------------------------------------------------------------ */

static void test_clip_inside_is_unchanged(void **state)
{
    vid_rect_t r = rect(2, 3, 4, 5);
    int sx = -1, sy = -1;

    (void)state;
    assert_true(vid_clip_draw(16, 16, &r, &sx, &sy));
    assert_rect(r, 2, 3, 4, 5);
    assert_int_equal(sx, 0);
    assert_int_equal(sy, 0);
}

static void test_clip_top_left_overhang(void **state)
{
    /* kx10 draws 7x7 dots centered on the beam, which go off the edges. */
    vid_rect_t r = rect(-3, -2, 7, 7);
    int sx, sy;

    (void)state;
    assert_true(vid_clip_draw(512, 512, &r, &sx, &sy));
    assert_rect(r, 0, 0, 4, 5);
    assert_int_equal(sx, 3);
    assert_int_equal(sy, 2);
}

static void test_clip_bottom_right_overhang(void **state)
{
    vid_rect_t r = rect(509, 510, 7, 7);
    int sx, sy;

    (void)state;
    assert_true(vid_clip_draw(512, 512, &r, &sx, &sy));
    assert_rect(r, 509, 510, 3, 2);
    assert_int_equal(sx, 0);
    assert_int_equal(sy, 0);
}

static void test_clip_outside_or_empty_draws_nothing(void **state)
{
    vid_rect_t r;
    int sx, sy;

    (void)state;
    r = rect(16, 0, 4, 4);
    assert_false(vid_clip_draw(16, 16, &r, &sx, &sy));
    r = rect(-4, 0, 4, 4);
    assert_false(vid_clip_draw(16, 16, &r, &sx, &sy));
    r = rect(0, 0, 0, 4);
    assert_false(vid_clip_draw(16, 16, &r, &sx, &sy));
    r = rect(0, 0, 4, -4);
    assert_false(vid_clip_draw(16, 16, &r, &sx, &sy));
}

static void test_clip_survives_huge_values(void **state)
{
    vid_rect_t r = rect(INT32_MAX - 1, 0, INT32_MAX, 4);
    int sx, sy;

    (void)state;
    assert_false(vid_clip_draw(16, 16, &r, &sx, &sy));
    r = rect(INT32_MIN, 0, INT32_MAX, 4);
    assert_false(vid_clip_draw(16, 16, &r, &sx, &sy));
    r = rect(-10, -10, INT32_MAX, INT32_MAX);
    assert_true(vid_clip_draw(16, 16, &r, &sx, &sy));
    assert_rect(r, 0, 0, 16, 16);
    assert_int_equal(sx, 10);
    assert_int_equal(sy, 10);
}

/* --- Blitting ------------------------------------------------------------ */

static void test_blit_copies_rows_with_pitches(void **state)
{
    uint32_t frame[8 * 4];
    uint32_t src[5 * 3];
    int x, y;

    (void)state;
    vid_fill(frame, 8 * 4, VID_PIXEL_BLACK);
    for (y = 0; y < 3; y++)
        for (x = 0; x < 5; x++)
            src[y * 5 + x] = (uint32_t)(y * 16 + x);
    /* Draw the 2x2 block starting at src (1, 1) onto frame (6, 2). */
    vid_blit(frame, 8, rect(6, 2, 2, 2), &src[1 * 5 + 1], 5, VID_BLEND_NONE);
    for (y = 0; y < 4; y++)
        for (x = 0; x < 8; x++) {
            uint32_t want = VID_PIXEL_BLACK;

            if (x >= 6 && y >= 2)
                want = (uint32_t)((y - 1) * 16 + (x - 5));
            assert_int_equal(frame[y * 8 + x], want);
        }
}

static void test_blit_blends_each_pixel(void **state)
{
    uint32_t frame[2] = {argb(255, 0, 0, 0), argb(255, 255, 255, 255)};
    uint32_t src[2] = {argb(0, 9, 9, 9), argb(255, 1, 2, 3)};

    (void)state;
    vid_blit(frame, 2, rect(0, 0, 2, 1), src, 2, VID_BLEND_BLEND);
    assert_int_equal(frame[0], argb(255, 0, 0, 0));
    assert_int_equal(frame[1], argb(255, 1, 2, 3));
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_blend_none_replaces),
        cmocka_unit_test(test_blend_opaque_source_replaces),
        cmocka_unit_test(test_blend_transparent_source_keeps_frame),
        cmocka_unit_test(test_blend_half_alpha_mixes),
        cmocka_unit_test(test_blend_alpha_accumulates),
        cmocka_unit_test(test_repeated_fade_reaches_black),
        cmocka_unit_test(test_add_saturates_and_keeps_alpha),
        cmocka_unit_test(test_mod_multiplies_and_keeps_alpha),
        cmocka_unit_test(test_blend_levels_are_exact),
        cmocka_unit_test(test_union_of_empty_and_rect_is_rect),
        cmocka_unit_test(test_union_covers_both),
        cmocka_unit_test(test_rect_emptiness),
        cmocka_unit_test(test_clip_inside_is_unchanged),
        cmocka_unit_test(test_clip_top_left_overhang),
        cmocka_unit_test(test_clip_bottom_right_overhang),
        cmocka_unit_test(test_clip_outside_or_empty_draws_nothing),
        cmocka_unit_test(test_clip_survives_huge_values),
        cmocka_unit_test(test_blit_copies_rows_with_pitches),
        cmocka_unit_test(test_blit_blends_each_pixel),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
