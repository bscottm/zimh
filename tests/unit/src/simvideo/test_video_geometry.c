/* test_video_geometry.c: window fitting, letterboxing and mouse mapping */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <stdint.h>
#include <stdlib.h>

#include "test_cmocka.h"

#include "simvideo/video_geometry.h"

static const vid_borders_t no_borders = {0, 0, 0, 0};

/* Typical Windows 11 decorations: title bar plus a 1-pixel frame. */
static const vid_borders_t win_borders = {31, 1, 1, 1};

static vid_rect_t rect(int x, int y, int w, int h)
{
    vid_rect_t r = {x, y, w, h};
    return r;
}

/* Assert the client rectangle, field by field for readable failures. */
static void assert_client(const vid_fit_t *fit, int x, int y, int w, int h)
{
    assert_int_equal(fit->client.x, x);
    assert_int_equal(fit->client.y, y);
    assert_int_equal(fit->client.w, w);
    assert_int_equal(fit->client.h, h);
}

/* Assert the whole window, decorations included, lies inside usable. */
static void assert_window_inside(const vid_fit_t *fit, vid_borders_t b, vid_rect_t usable)
{
    assert_true(fit->client.x - b.left >= usable.x);
    assert_true(fit->client.y - b.top >= usable.y);
    assert_true(fit->client.x + fit->client.w + b.right <= usable.x + usable.w);
    assert_true(fit->client.y + fit->client.h + b.bottom <= usable.y + usable.h);
}

/* --- Windows that already fit ---------------------------------------- */

static void test_fitting_window_is_unchanged(void **state)
{
    (void)state;

    vid_rect_t usable = rect(0, 0, 1920, 1040);
    vid_fit_t fit = vid_fit_window(640, 480, rect(100, 80, 0, 0), win_borders, usable);

    assert_client(&fit, 100, 80, 640, 480);
    assert_false(fit.shrunk);
    assert_false(fit.moved);
    assert_int_equal(vid_fit_percent(&fit, 640), 100);
}

static void test_client_size_comes_from_native_not_current(void **state)
{
    (void)state;

    vid_fit_t fit = vid_fit_window(640, 480, rect(100, 80, 5, 7), no_borders, rect(0, 0, 1920, 1080));

    assert_client(&fit, 100, 80, 640, 480);
}

static void test_exact_fit_is_not_shrunk(void **state)
{
    (void)state;

    /* 1024 + 31 + 1 == 1056 tall, 1024 + 1 + 1 == 1026 wide. */
    vid_rect_t usable = rect(0, 0, 1026, 1056);
    vid_fit_t fit = vid_fit_window(1024, 1024, rect(1, 31, 0, 0), win_borders, usable);

    assert_client(&fit, 1, 31, 1024, 1024);
    assert_false(fit.shrunk);
    assert_false(fit.moved);
}

static void test_window_past_right_edge_moves_left(void **state)
{
    (void)state;

    vid_rect_t usable = rect(0, 0, 1920, 1040);
    vid_fit_t fit = vid_fit_window(640, 480, rect(1500, 100, 0, 0), win_borders, usable);

    assert_client(&fit, 1920 - 1 - 640, 100, 640, 480);
    assert_false(fit.shrunk);
    assert_true(fit.moved);
    assert_window_inside(&fit, win_borders, usable);
}

static void test_window_past_bottom_edge_moves_up(void **state)
{
    (void)state;

    vid_rect_t usable = rect(0, 0, 1920, 1040);
    vid_fit_t fit = vid_fit_window(640, 480, rect(100, 900, 0, 0), win_borders, usable);

    assert_client(&fit, 100, 1040 - 1 - 480, 640, 480);
    assert_true(fit.moved);
    assert_window_inside(&fit, win_borders, usable);
}

static void test_title_bar_above_usable_top_moves_down(void **state)
{
    (void)state;

    /* macOS-style menu bar: usable area starts at y = 25. */
    vid_rect_t usable = rect(0, 25, 1440, 875);
    vid_borders_t mac_borders = {28, 0, 0, 0};
    vid_fit_t fit = vid_fit_window(640, 480, rect(200, 30, 0, 0), mac_borders, usable);

    assert_client(&fit, 200, 25 + 28, 640, 480);
    assert_true(fit.moved);
    assert_window_inside(&fit, mac_borders, usable);
}

static void test_frame_left_of_usable_left_moves_right(void **state)
{
    (void)state;

    /* Task bar docked on the left: usable area starts at x = 48. */
    vid_rect_t usable = rect(48, 0, 1872, 1080);
    vid_fit_t fit = vid_fit_window(640, 480, rect(20, 100, 0, 0), win_borders, usable);

    assert_client(&fit, 48 + 1, 100, 640, 480);
    assert_true(fit.moved);
    assert_window_inside(&fit, win_borders, usable);
}

static void test_fitting_window_on_negative_coordinate_monitor(void **state)
{
    (void)state;

    /* A monitor to the left of the primary has negative coordinates. */
    vid_rect_t usable = rect(-1280, 0, 1280, 1024);
    vid_fit_t fit = vid_fit_window(640, 480, rect(-1200, 50, 0, 0), no_borders, usable);

    assert_client(&fit, -1200, 50, 640, 480);
    assert_false(fit.moved);
}

/* --- Windows that must shrink ----------------------------------------- */

static void test_imlac_on_laptop_shrinks_to_usable_height(void **state)
{
    (void)state;

    /* 1920x1080 screen with a 40-pixel task bar at the bottom. */
    vid_rect_t usable = rect(0, 0, 1920, 1040);
    vid_fit_t fit = vid_fit_window(1024, 1024, rect(0, 0, 0, 0), win_borders, usable);

    /* 1040 - 31 - 1 = 1008 pixels of client height; square frame. */
    assert_client(&fit, 1 + (1918 - 1008) / 2, 31, 1008, 1008);
    assert_true(fit.shrunk);
    assert_true(fit.moved);
    assert_int_equal(vid_fit_percent(&fit, 1024), 98);
    assert_window_inside(&fit, win_borders, usable);
}

static void test_shrink_below_menu_bar_and_above_dock(void **state)
{
    (void)state;

    vid_rect_t usable = rect(0, 25, 1440, 875);
    vid_borders_t mac_borders = {28, 0, 0, 0};
    vid_fit_t fit = vid_fit_window(1024, 1024, rect(0, 0, 0, 0), mac_borders, usable);

    assert_client(&fit, (1440 - 847) / 2, 25 + 28, 847, 847);
    assert_true(fit.shrunk);
    assert_window_inside(&fit, mac_borders, usable);
}

static void test_one_pixel_too_tall_shrinks(void **state)
{
    (void)state;

    vid_rect_t usable = rect(0, 0, 1026, 1055);
    vid_fit_t fit = vid_fit_window(1024, 1024, rect(1, 31, 0, 0), win_borders, usable);

    assert_true(fit.shrunk);
    assert_int_equal(fit.client.h, 1023);
    assert_int_equal(fit.client.w, 1023);
    assert_window_inside(&fit, win_borders, usable);
}

static void test_width_limited_frame_shrinks_to_usable_width(void **state)
{
    (void)state;

    /* VR48 (1152x1024 including the menu area) on a portrait screen. */
    vid_rect_t usable = rect(0, 0, 1024, 2000);
    vid_fit_t fit = vid_fit_window(1152, 1024, rect(0, 0, 0, 0), no_borders, usable);

    /* 1024 * 1024 / 1152 = 910.2 -> 910. */
    assert_client(&fit, 0, (2000 - 910) / 2, 1024, 910);
    assert_true(fit.shrunk);
    assert_int_equal(vid_fit_percent(&fit, 1152), 88);
}

static void test_shrink_centers_on_secondary_monitor(void **state)
{
    (void)state;

    vid_rect_t usable = rect(1920, 0, 1280, 800);
    vid_borders_t b = {30, 0, 0, 0};
    vid_fit_t fit = vid_fit_window(1024, 1024, rect(2000, 100, 0, 0), b, usable);

    assert_client(&fit, 1920 + (1280 - 770) / 2, 30, 770, 770);
    assert_true(fit.shrunk);
    assert_window_inside(&fit, b, usable);
}

static void test_huge_frame_does_not_overflow(void **state)
{
    (void)state;

    vid_rect_t usable = rect(0, 0, 3840, 2160);
    vid_fit_t fit = vid_fit_window(100000, 50000, rect(0, 0, 0, 0), no_borders, usable);

    /* Width-limited: 3840 x 1920. */
    assert_client(&fit, 0, (2160 - 1920) / 2, 3840, 1920);
    assert_true(fit.shrunk);
}

static void test_borders_larger_than_usable_give_minimum_client(void **state)
{
    (void)state;

    vid_borders_t b = {100, 100, 100, 100};
    vid_fit_t fit = vid_fit_window(640, 480, rect(0, 0, 0, 0), b, rect(0, 0, 150, 150));

    assert_int_equal(fit.client.w, 1);
    assert_int_equal(fit.client.h, 1);
    assert_true(fit.shrunk);
}

static void test_negative_borders_count_as_zero(void **state)
{
    (void)state;

    vid_borders_t b = {-5, -5, -5, -5};
    vid_fit_t fit = vid_fit_window(1024, 1024, rect(0, 0, 0, 0), b, rect(0, 0, 1024, 1024));

    assert_client(&fit, 0, 0, 1024, 1024);
    assert_false(fit.shrunk);
    assert_false(fit.moved);
}

static void test_tiny_frame_in_tiny_area(void **state)
{
    (void)state;

    vid_fit_t fit = vid_fit_window(3, 1, rect(0, 0, 0, 0), no_borders, rect(0, 0, 1, 1));

    /* Width-limited: 1 x (1 * 1 / 3 = 0), clamped to 1 x 1. */
    assert_client(&fit, 0, 0, 1, 1);
    assert_true(fit.shrunk);
}

/* Property: for many frame and screen sizes, a shrunk client fills the
   limiting dimension, keeps the aspect ratio to within one pixel, stays
   inside the usable area, and never exceeds the native size. */
static void test_shrink_preserves_aspect_and_bounds(void **state)
{
    (void)state;

    static const int natives[][2] = {
        {1024, 1024}, {1152, 1024}, {1024, 768}, {512, 511}, {800, 600}, {1280, 1024}, {640, 400}, {2048, 1536},
    };
    static const int screens[][2] = {
        {1366, 768}, {1440, 900}, {1920, 1080}, {1280, 800}, {800, 1280}, {1024, 600}, {2560, 1440}, {640, 480},
    };

    for (size_t i = 0; i < sizeof(natives) / sizeof(natives[0]); i++) {
        for (size_t j = 0; j < sizeof(screens) / sizeof(screens[0]); j++) {
            int nw = natives[i][0], nh = natives[i][1];
            vid_rect_t usable = rect(0, 0, screens[j][0], screens[j][1] - 40);
            int avail_w = usable.w - win_borders.left - win_borders.right;
            int avail_h = usable.h - win_borders.top - win_borders.bottom;
            vid_fit_t fit = vid_fit_window(nw, nh, rect(10, 40, 0, 0), win_borders, usable);

            assert_true(fit.client.w <= nw);
            assert_true(fit.client.h <= nh);
            assert_window_inside(&fit, win_borders, usable);
            if (!fit.shrunk) {
                assert_int_equal(fit.client.w, nw);
                assert_int_equal(fit.client.h, nh);
                continue;
            }
            assert_true(fit.client.w == avail_w || fit.client.h == avail_h);
            /* |w/h - nw/nh| within one pixel of the derived dimension. */
            int64_t skew = (int64_t)fit.client.w * nh - (int64_t)fit.client.h * nw;
            if (skew < 0)
                skew = -skew;
            assert_true(skew < (nw > nh ? nw : nh));
        }
    }
}

/* --- Invalid input ------------------------------------------------------ */

static void test_invalid_native_size_returns_current(void **state)
{
    (void)state;

    vid_rect_t current = rect(10, 20, 30, 40);
    vid_rect_t usable = rect(0, 0, 1920, 1080);
    vid_fit_t fit;

    fit = vid_fit_window(0, 480, current, no_borders, usable);
    assert_client(&fit, 10, 20, 30, 40);
    assert_false(fit.shrunk);
    assert_false(fit.moved);

    fit = vid_fit_window(640, -1, current, no_borders, usable);
    assert_client(&fit, 10, 20, 30, 40);
}

static void test_invalid_usable_area_returns_current(void **state)
{
    (void)state;

    vid_rect_t current = rect(10, 20, 30, 40);
    vid_fit_t fit;

    fit = vid_fit_window(640, 480, current, no_borders, rect(0, 0, 0, 1080));
    assert_client(&fit, 10, 20, 30, 40);
    assert_false(fit.shrunk);

    fit = vid_fit_window(640, 480, current, no_borders, rect(0, 0, 1920, -5));
    assert_client(&fit, 10, 20, 30, 40);
}

static void test_percent_of_invalid_native_width_is_100(void **state)
{
    (void)state;

    vid_fit_t fit = vid_fit_window(1024, 1024, rect(0, 0, 0, 0), no_borders, rect(0, 0, 512, 512));
    assert_int_equal(vid_fit_percent(&fit, 1024), 50);
    assert_int_equal(vid_fit_percent(&fit, 0), 100);
}

/* --- Letterbox (matches sim_video.c vid_stretch) ----------------------- */

/* Assert a rectangle, field by field. */
static void assert_rect(vid_rect_t r, int x, int y, int w, int h)
{
    assert_int_equal(r.x, x);
    assert_int_equal(r.y, y);
    assert_int_equal(r.w, w);
    assert_int_equal(r.h, h);
}

static void test_letterbox_same_size_fills_output(void **state)
{
    (void)state;

    assert_rect(vid_letterbox(1024, 768, 1024, 768, false), 0, 0, 1024, 768);
}

static void test_letterbox_scaled_same_aspect_fills_output(void **state)
{
    (void)state;

    assert_rect(vid_letterbox(1024, 1024, 700, 700, false), 0, 0, 700, 700);
}

static void test_letterbox_wide_output_has_side_bars(void **state)
{
    (void)state;

    /* Square frame in fullscreen 1920x1080. */
    assert_rect(vid_letterbox(1024, 1024, 1920, 1080, false), 420, 0, 1080, 1080);
}

static void test_letterbox_tall_output_has_top_bars(void **state)
{
    (void)state;

    /* 1024x768 frame in a 1024x1024 output: 768 tall, centered. */
    assert_rect(vid_letterbox(1024, 768, 1024, 1024, false), 0, 128, 1024, 768);
}

static void test_letterbox_truncates_toward_zero(void **state)
{
    (void)state;

    /* 1152x1024 in 1000x1000: width-limited, 1024 * 1000 / 1152 = 888.9. */
    assert_rect(vid_letterbox(1152, 1024, 1000, 1000, false), 0, 56, 1000, 888);
}

static void test_letterbox_stretch_fills_output(void **state)
{
    (void)state;

    assert_rect(vid_letterbox(1024, 1024, 1920, 1080, true), 0, 0, 1920, 1080);
}

static void test_letterbox_invalid_sizes_fill_output(void **state)
{
    (void)state;

    assert_rect(vid_letterbox(0, 1024, 800, 600, false), 0, 0, 800, 600);
    assert_rect(vid_letterbox(1024, -1, 800, 600, false), 0, 0, 800, 600);
    assert_rect(vid_letterbox(1024, 1024, 0, 600, false), 0, 0, 0, 600);
}

/* --- Mouse mapping ------------------------------------------------------ */

static vid_view_t view(int nw, int nh, int ww, int wh, int ow, int oh, bool stretch)
{
    vid_view_t v = {nw, nh, ww, wh, ow, oh, stretch};
    return v;
}

static void test_unscaled_window_maps_identically(void **state)
{
    (void)state;

    vid_view_t v = view(1024, 768, 1024, 768, 1024, 768, false);
    int nx, ny, wx, wy;

    vid_window_to_native(&v, 0, 0, &nx, &ny);
    assert_int_equal(nx, 0);
    assert_int_equal(ny, 0);
    vid_window_to_native(&v, 1023, 767, &nx, &ny);
    assert_int_equal(nx, 1023);
    assert_int_equal(ny, 767);
    vid_window_to_native(&v, 500, 300, &nx, &ny);
    assert_int_equal(nx, 500);
    assert_int_equal(ny, 300);

    vid_native_to_window(&v, 500, 300, &wx, &wy);
    assert_int_equal(wx, 500);
    assert_int_equal(wy, 300);
}

static void test_shrunk_window_maps_to_native_pixels(void **state)
{
    (void)state;

    /* IMLAC 1024x1024 shown at 768x768: one point is 4/3 native pixels. */
    vid_view_t v = view(1024, 1024, 768, 768, 768, 768, false);
    int nx, ny;

    vid_window_to_native(&v, 384, 384, &nx, &ny);
    assert_int_equal(nx, 512);
    assert_int_equal(ny, 512);
    vid_window_to_native(&v, 767, 767, &nx, &ny);
    assert_int_equal(nx, 1023);
    assert_int_equal(ny, 1023);
    vid_window_to_native(&v, 3, 6, &nx, &ny);
    assert_int_equal(nx, 4);
    assert_int_equal(ny, 8);
}

static void test_hidpi_window_maps_points_through_pixels(void **state)
{
    (void)state;

    /* Retina: 512x512 points backed by 1024x1024 pixels, native 1024. */
    vid_view_t v = view(1024, 1024, 512, 512, 1024, 1024, false);
    int nx, ny, wx, wy;

    /* Point 256 covers pixels 512-513; its center is the left edge of 513. */
    vid_window_to_native(&v, 256, 100, &nx, &ny);
    assert_int_equal(nx, 513);
    assert_int_equal(ny, 201);

    /* Native pixel 513 is the right half of point 256. */
    vid_native_to_window(&v, 513, 201, &wx, &wy);
    assert_int_equal(wx, 256);
    assert_int_equal(wy, 100);
}

static void test_letterbox_bars_clamp_to_frame_edges(void **state)
{
    (void)state;

    /* Square frame fullscreen at 1920x1080: frame spans x 420..1499. */
    vid_view_t v = view(1024, 1024, 1920, 1080, 1920, 1080, false);
    int nx, ny;

    vid_window_to_native(&v, 100, 540, &nx, &ny);
    assert_int_equal(nx, 0);
    vid_window_to_native(&v, 1800, 540, &nx, &ny);
    assert_int_equal(nx, 1023);
    vid_window_to_native(&v, 420, 0, &nx, &ny);
    assert_int_equal(nx, 0);
    assert_int_equal(ny, 0);
    vid_window_to_native(&v, 960, 540, &nx, &ny);
    assert_int_equal(nx, 512);
    assert_int_equal(ny, 512);
}

static void test_positions_outside_window_clamp(void **state)
{
    (void)state;

    vid_view_t v = view(1024, 1024, 768, 768, 768, 768, false);
    int nx, ny;

    vid_window_to_native(&v, -5, -1, &nx, &ny);
    assert_int_equal(nx, 0);
    assert_int_equal(ny, 0);
    vid_window_to_native(&v, 10000, 768, &nx, &ny);
    assert_int_equal(nx, 1023);
    assert_int_equal(ny, 1023);
}

static void test_stretched_view_maps_axes_independently(void **state)
{
    (void)state;

    /* Dazzler-style stretch: 128x128 native in 512x256. */
    vid_view_t v = view(128, 128, 512, 256, 512, 256, true);
    int nx, ny;

    vid_window_to_native(&v, 256, 128, &nx, &ny);
    assert_int_equal(nx, 64);
    assert_int_equal(ny, 64);
    vid_window_to_native(&v, 511, 255, &nx, &ny);
    assert_int_equal(nx, 127);
    assert_int_equal(ny, 127);
}

static void test_warp_targets_center_of_native_pixel(void **state)
{
    (void)state;

    /* Enlarged 2x (fullscreen-like): native pixel 10 covers points 20-21;
       its center is the boundary, 21. */
    vid_view_t v = view(512, 512, 1024, 1024, 1024, 1024, false);
    int wx, wy;

    vid_native_to_window(&v, 10, 0, &wx, &wy);
    assert_int_equal(wx, 21);
    assert_int_equal(wy, 1);

    /* Out-of-frame native positions clamp to the frame. */
    vid_native_to_window(&v, -3, 600, &wx, &wy);
    assert_int_equal(wx, 1);
    assert_int_equal(wy, 1023);
}

static void test_warp_into_letterboxed_frame(void **state)
{
    (void)state;

    vid_view_t v = view(1024, 1024, 1920, 1080, 1920, 1080, false);
    int wx, wy;

    vid_native_to_window(&v, 0, 0, &wx, &wy);
    assert_int_equal(wx, 420);
    assert_int_equal(wy, 0);
    vid_native_to_window(&v, 512, 512, &wx, &wy);
    assert_int_equal(wx, 960);
    assert_int_equal(wy, 540);
}

/* Property: native -> window -> native returns the same pixel when the
   frame is shown at 1:1 or larger, and a pixel under the same window
   point when it is shrunk. */
static void test_round_trip_property(void **state)
{
    (void)state;

    static const vid_view_t views[] = {
        {1024, 1024, 1024, 1024, 1024, 1024, false}, {512, 511, 1024, 1022, 1024, 1022, false},
        {1024, 1024, 1920, 1080, 1920, 1080, false}, {1024, 768, 2048, 2048, 2048, 2048, false},
        {1024, 1024, 512, 512, 1024, 1024, false},   {1024, 1024, 768, 768, 768, 768, false},
        {1152, 1024, 1000, 900, 1000, 900, false},   {128, 128, 512, 256, 512, 256, true},
    };

    for (size_t i = 0; i < sizeof(views) / sizeof(views[0]); i++) {
        const vid_view_t *v = &views[i];
        vid_rect_t box = vid_letterbox(v->native_w, v->native_h, v->output_w, v->output_h, v->stretch);
        /* Native pixels per window point, rounded up. */
        int per_x = (v->native_w * v->output_w + box.w * v->window_w - 1) / (box.w * v->window_w);
        int per_y = (v->native_h * v->output_h + box.h * v->window_h - 1) / (box.h * v->window_h);

        for (int n = 0; n < v->native_w; n += 7) {
            int m = n % v->native_h;
            int wx, wy, nx, ny;
            vid_native_to_window(v, n, m, &wx, &wy);
            vid_window_to_native(v, wx, wy, &nx, &ny);
            assert_true(abs(nx - n) < (per_x > 1 ? per_x : 1));
            assert_true(abs(ny - m) < (per_y > 1 ? per_y : 1));
        }
    }
}

static void test_invalid_view_maps_unchanged(void **state)
{
    (void)state;

    vid_view_t v = view(1024, 1024, 0, 768, 768, 768, false);
    int nx, ny;

    vid_window_to_native(&v, 33, 44, &nx, &ny);
    assert_int_equal(nx, 33);
    assert_int_equal(ny, 44);
    vid_native_to_window(&v, 55, 66, &nx, &ny);
    assert_int_equal(nx, 55);
    assert_int_equal(ny, 66);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_fitting_window_is_unchanged),
        cmocka_unit_test(test_client_size_comes_from_native_not_current),
        cmocka_unit_test(test_exact_fit_is_not_shrunk),
        cmocka_unit_test(test_window_past_right_edge_moves_left),
        cmocka_unit_test(test_window_past_bottom_edge_moves_up),
        cmocka_unit_test(test_title_bar_above_usable_top_moves_down),
        cmocka_unit_test(test_frame_left_of_usable_left_moves_right),
        cmocka_unit_test(test_fitting_window_on_negative_coordinate_monitor),
        cmocka_unit_test(test_imlac_on_laptop_shrinks_to_usable_height),
        cmocka_unit_test(test_shrink_below_menu_bar_and_above_dock),
        cmocka_unit_test(test_one_pixel_too_tall_shrinks),
        cmocka_unit_test(test_width_limited_frame_shrinks_to_usable_width),
        cmocka_unit_test(test_shrink_centers_on_secondary_monitor),
        cmocka_unit_test(test_huge_frame_does_not_overflow),
        cmocka_unit_test(test_borders_larger_than_usable_give_minimum_client),
        cmocka_unit_test(test_negative_borders_count_as_zero),
        cmocka_unit_test(test_tiny_frame_in_tiny_area),
        cmocka_unit_test(test_shrink_preserves_aspect_and_bounds),
        cmocka_unit_test(test_invalid_native_size_returns_current),
        cmocka_unit_test(test_invalid_usable_area_returns_current),
        cmocka_unit_test(test_percent_of_invalid_native_width_is_100),
        cmocka_unit_test(test_letterbox_same_size_fills_output),
        cmocka_unit_test(test_letterbox_scaled_same_aspect_fills_output),
        cmocka_unit_test(test_letterbox_wide_output_has_side_bars),
        cmocka_unit_test(test_letterbox_tall_output_has_top_bars),
        cmocka_unit_test(test_letterbox_truncates_toward_zero),
        cmocka_unit_test(test_letterbox_stretch_fills_output),
        cmocka_unit_test(test_letterbox_invalid_sizes_fill_output),
        cmocka_unit_test(test_unscaled_window_maps_identically),
        cmocka_unit_test(test_shrunk_window_maps_to_native_pixels),
        cmocka_unit_test(test_hidpi_window_maps_points_through_pixels),
        cmocka_unit_test(test_letterbox_bars_clamp_to_frame_edges),
        cmocka_unit_test(test_positions_outside_window_clamp),
        cmocka_unit_test(test_stretched_view_maps_axes_independently),
        cmocka_unit_test(test_warp_targets_center_of_native_pixel),
        cmocka_unit_test(test_warp_into_letterboxed_frame),
        cmocka_unit_test(test_round_trip_property),
        cmocka_unit_test(test_invalid_view_maps_unchanged),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
