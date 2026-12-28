/* test_display.c: characterization tests for the XY display library */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * These tests pin down the current behavior of display.c (the phosphor
 * decay delta queue, color tables, plotting, light pen, and keyboard
 * switches) through a fake ws_* backend that records every call. They are
 * the oracle for the display rework in projects/VIDEO_MIGRATION.md
 * (stages 3, 5 and 7).
 *
 * display.c is included directly so the tests can see its file-scope
 * constants and state. Its state is static and persists across tests, so
 * every test that initializes the display drains and closes it in its
 * teardown, and the test that makes initialization fail permanently runs
 * last.
 */

#include <stdint.h>
#include <string.h>

#include "test_cmocka.h"

#if defined(__clang__)
#    pragma clang diagnostic push
#    pragma clang diagnostic ignored "-Wunused-parameter"
#    pragma clang diagnostic ignored "-Wsign-compare"
#endif

#include "display.c"

#if defined(__clang__)
#    pragma clang diagnostic pop
#endif

/* --- Fake window-system backend ------------------------------------- */

enum fake_call_kind {
    CALL_INIT,
    CALL_SHUTDOWN,
    CALL_POINT,
    CALL_SYNC,
    CALL_POLL,
    CALL_BEEP,
};

typedef struct {
    enum fake_call_kind kind;
    int x, y;
    const void *color;
    int poll_maxus;
} fake_call;

/* A color handed out by ws_color_rgb(), remembered so tests can decode. */
typedef struct {
    int r, g, b;
} fake_color;

#define MAX_CALLS 8192
#define MAX_COLORS 1024

static struct {
    fake_call calls[MAX_CALLS];
    int ncalls;
    fake_color colors[MAX_COLORS];
    int ncolors;
    bool fail_color_rgb;
    bool fail_init;
    const char *init_name;
    int init_x, init_y, init_ncolors;
    void *init_dptr;
    unsigned long elapsed_value;
    unsigned long switches1, switches2;
    int set_switches_count;
} fake;

static fake_color fake_black;
static fake_color fake_white;

int ws_lp_x = -1;
int ws_lp_y = -1;

/* Append one recorded backend call; tests fail loudly on overflow. */
static fake_call *record_call(enum fake_call_kind kind)
{
    assert_true(fake.ncalls < MAX_CALLS);
    fake_call *call = &fake.calls[fake.ncalls++];
    memset(call, 0, sizeof(*call));
    call->kind = kind;
    return call;
}

int ws_init(const char *name, int xp, int yp, int ncolors, void *dptr)
{
    record_call(CALL_INIT);
    fake.init_name = name;
    fake.init_x = xp;
    fake.init_y = yp;
    fake.init_ncolors = ncolors;
    fake.init_dptr = dptr;
    return !fake.fail_init;
}

void ws_shutdown(void)
{
    record_call(CALL_SHUTDOWN);
}

void *ws_color_rgb(int r, int g, int b)
{
    if (fake.fail_color_rgb)
        return NULL;
    assert_true(fake.ncolors < MAX_COLORS);
    fake_color *color = &fake.colors[fake.ncolors++];
    color->r = r;
    color->g = g;
    color->b = b;
    return color;
}

void *ws_color_black(void)
{
    return &fake_black;
}

void *ws_color_white(void)
{
    return &fake_white;
}

void ws_display_point(int x, int y, void *color)
{
    fake_call *call = record_call(CALL_POINT);
    call->x = x;
    call->y = y;
    call->color = color;
}

void ws_sync(void)
{
    record_call(CALL_SYNC);
}

int ws_poll(int *valp, int maxus)
{
    (void)valp;
    record_call(CALL_POLL)->poll_maxus = maxus;
    return 0;
}

void ws_beep(void)
{
    record_call(CALL_BEEP);
}

unsigned long os_elapsed(void)
{
    return fake.elapsed_value;
}

void cpu_get_switches(unsigned long *p1, unsigned long *p2)
{
    *p1 = fake.switches1;
    *p2 = fake.switches2;
}

void cpu_set_switches(unsigned long v1, unsigned long v2)
{
    fake.switches1 = v1;
    fake.switches2 = v2;
    fake.set_switches_count++;
}

/* Forget recorded calls (but keep the color table) before an action. */
static void clear_calls(void)
{
    fake.ncalls = 0;
}

/* Count recorded calls of one kind. */
static int count_calls(enum fake_call_kind kind)
{
    int n = 0;
    for (int i = 0; i < fake.ncalls; i++)
        if (fake.calls[i].kind == kind)
            n++;
    return n;
}

/* Count polls made by the slowdown delay logic. display_sync() also polls,
   but always immediately followed by ws_sync(); exclude those. */
static int count_delay_polls(void)
{
    int n = 0;
    for (int i = 0; i < fake.ncalls; i++)
        if (fake.calls[i].kind == CALL_POLL && !(i + 1 < fake.ncalls && fake.calls[i + 1].kind == CALL_SYNC))
            n++;
    return n;
}

/* Return the only recorded point call; fail unless there is exactly one. */
static const fake_call *only_point(void)
{
    const fake_call *found = NULL;
    for (int i = 0; i < fake.ncalls; i++) {
        if (fake.calls[i].kind == CALL_POINT) {
            assert_null(found);
            found = &fake.calls[i];
        }
    }
    assert_non_null(found);
    return found;
}

/* --- Fixtures --------------------------------------------------------- */

/* VR17: one P29 phosphor, half-life 25000 us, 1024x1024 points. */
static int test_device;

/* Microseconds per decay step for the VR17: refresh_interval DELAY_UNITs. */
#define VR17_STEP_US (25 * DELAY_UNIT)

static void reset_fake(void)
{
    memset(&fake, 0, sizeof(fake));
    ws_lp_x = -1;
    ws_lp_y = -1;
    spacewar_switches = 0;
}

static int setup_vr17(void **state)
{
    (void)state;
    reset_fake();
    assert_int_equal(display_init(DIS_VR17, RES_FULL, &test_device), 1);
    return 0;
}

/* Age until every point is dark so queue state is clean, then close. */
static void drain_and_close(void *dptr)
{
    /* Long enough for the VR20's 100-unit steps as well as the VR17's. */
    for (int i = 0; i < 8 * NTTL && !display_is_blank(); i++)
        display_age(VR17_STEP_US, 0);
    assert_true(display_is_blank());
    display_close(dptr);
}

static int teardown_display(void **state)
{
    (void)state;
    if (initialized)
        drain_and_close(device);
    ws_lp_x = -1;
    ws_lp_y = -1;
    return 0;
}

/* --- Initialization and color tables ---------------------------------- */

static void test_init_reports_geometry_to_backend(void **state)
{
    (void)state;

    assert_string_equal(fake.init_name, "VR17");
    assert_int_equal(fake.init_x, 1024);
    assert_int_equal(fake.init_y, 1024);
    assert_int_equal(fake.init_ncolors, 1);
    assert_ptr_equal(fake.init_dptr, &test_device);
    assert_int_equal(display_xpoints(), 1024);
    assert_int_equal(display_ypoints(), 1024);
    assert_int_equal(display_scale(), RES_FULL);
    assert_true(display_is_blank());
}

static void test_init_derives_decay_timing_from_half_life(void **state)
{
    (void)state;

    /* 4 levels per half-life, 5 half-lives displayed. */
    assert_int_equal(NTTL, 20);
    assert_int_equal(NLEVELS, 8);
    /* P29 half-life 25000 us -> 160 steps/s -> 25 DELAY_UNITs per step. */
    assert_int_equal(refresh_rate, 160);
    assert_int_equal(refresh_interval, 25);
}

static void test_init_builds_color_table_for_every_age_and_level(void **state)
{
    (void)state;

    /* TTL 1..NTTL-1 for each of the 8 levels; TTL index 0 stays NULL. */
    assert_int_equal(fake.ncolors, (NTTL - 1) * NLEVELS);
    for (int level = 0; level < NLEVELS; level++) {
        assert_null(colors[0][level][0]);
        for (int ttl = 1; ttl < NTTL; ttl++)
            assert_non_null(colors[0][level][ttl]);
    }
}

static void test_color_table_dims_with_age_and_level(void **state)
{
    (void)state;

    const fake_color *newest_bright = colors[0][MAXLEVEL][NTTL - 1];
    const fake_color *older_bright = colors[0][MAXLEVEL][NTTL - 2];
    const fake_color *newest_dim = colors[0][0][NTTL - 1];

    /* P29 is green-dominant: {0.026, 1.0, 0.00121}. */
    assert_true(newest_bright->g > newest_bright->r);
    assert_true(newest_bright->g > newest_bright->b);
    assert_true(older_bright->g < newest_bright->g);
    assert_true(newest_dim->g < newest_bright->g);
    /* level_scale[MAXLEVEL] == 1.0 and no decay at the newest age. */
    assert_int_equal(newest_bright->g, 0xffff);
}

static void test_reinit_same_type_succeeds_other_type_fails(void **state)
{
    (void)state;

    clear_calls();
    assert_int_equal(display_init(DIS_VR17, RES_HALF, NULL), 1);
    assert_int_equal(display_init(DIS_TYPE30, RES_FULL, NULL), 0);
    assert_int_equal(count_calls(CALL_INIT), 0);
    /* The scale of the first initialization is kept. */
    assert_int_equal(display_scale(), RES_FULL);
}

static void test_two_color_display_builds_second_table(void **state)
{
    (void)state;

    drain_and_close(&test_device);
    reset_fake();
    assert_int_equal(display_init(DIS_VR20, RES_FULL, &test_device), 1);

    assert_int_equal(fake.init_ncolors, 2);
    assert_int_equal(fake.ncolors, 2 * (NTTL - 1) * NLEVELS);
    const fake_color *red = colors[1][MAXLEVEL][NTTL - 1];
    assert_true(red->r > red->g);
    /* VR20 takes the longer half-life of its two colors (red, 100000 us). */
    assert_int_equal(refresh_rate, 40);
    assert_int_equal(refresh_interval, 100);
}

static void test_color_allocation_failure_falls_back(void **state)
{
    (void)state;

    drain_and_close(&test_device);
    reset_fake();
    fake.fail_color_rgb = true;
    assert_int_equal(display_init(DIS_VR17, RES_FULL, &test_device), 1);

    /* Newest age: white at full intensity, next level up below that. */
    for (int level = 0; level < NLEVELS; level++)
        assert_ptr_equal(colors[0][level][NTTL - 1], &fake_white);
    /* Older ages: previous age if light-ish, else black. */
    for (int ttl = 1; ttl < NTTL - 1; ttl++)
        for (int level = 0; level < NLEVELS; level++) {
            const void *c = colors[0][level][ttl];
            assert_true(c == &fake_white || c == &fake_black);
        }
}

/* --- Plotting and decay ------------------------------------------------ */

static void test_point_draws_newest_color_and_lights_display(void **state)
{
    (void)state;

    clear_calls();
    assert_int_equal(display_point(10, 20, 5, 0), 0);

    const fake_call *call = only_point();
    assert_int_equal(call->x, 10);
    assert_int_equal(call->y, 20);
    assert_ptr_equal(call->color, colors[0][5][NTTL - 1]);
    assert_false(display_is_blank());
}

static void test_point_decays_one_step_per_refresh_interval(void **state)
{
    (void)state;

    display_point(3, 4, MAXLEVEL, 0);

    /* Plotting draws colors[ttl - 1] but aging draws colors[--ttl], so the
       first aging step repaints the plot color and there are NTTL aging
       draws in all. */
    for (int ttl = NTTL - 1; ttl >= 0; ttl--) {
        clear_calls();
        /* One DELAY_UNIT short of the step: nothing changes. */
        assert_int_equal(display_age(VR17_STEP_US - DELAY_UNIT, 0), 0);
        assert_int_equal(count_calls(CALL_POINT), 0);
        /* Completing the step redraws the point one age older. */
        assert_int_equal(display_age(DELAY_UNIT, 0), 1);
        const fake_call *call = only_point();
        assert_int_equal(call->x, 3);
        assert_int_equal(call->y, 4);
        assert_ptr_equal(call->color, colors[0][MAXLEVEL][ttl]);
    }
    /* The last step drew TTL 0 (a NULL color, which the backend paints
       black) and unlinked the point. */
    assert_true(display_is_blank());
    clear_calls();
    assert_int_equal(display_age(VR17_STEP_US, 0), 0);
    assert_int_equal(count_calls(CALL_POINT), 0);
}

static void test_age_below_one_delay_unit_accumulates(void **state)
{
    (void)state;

    display_point(1, 1, 3, 0);
    clear_calls();
    /* Sub-DELAY_UNIT calls accumulate until they make up a whole unit. */
    for (int i = 0; i < 4; i++)
        assert_int_equal(display_age(DELAY_UNIT / 4 - 1, 0), 0);
    assert_int_equal(display_age(DELAY_UNIT - 4 * (DELAY_UNIT / 4 - 1), 0), 0);
    /* 1 unit consumed; 24 more units complete the first step. */
    assert_int_equal(display_age(24 * DELAY_UNIT, 0), 1);
    assert_ptr_equal(only_point()->color, colors[0][3][NTTL - 1]);
}

static void test_points_expire_in_plot_order(void **state)
{
    (void)state;

    display_point(100, 0, 2, 0);
    display_age(10 * DELAY_UNIT, 0);
    display_point(200, 0, 2, 0);

    /* First point ages 15 units later; second point 25 units after its
       plot, i.e. 10 units after the first. */
    clear_calls();
    display_age(15 * DELAY_UNIT, 0);
    assert_int_equal(only_point()->x, 100);
    clear_calls();
    display_age(9 * DELAY_UNIT, 0);
    assert_int_equal(count_calls(CALL_POINT), 0);
    display_age(DELAY_UNIT, 0);
    assert_int_equal(only_point()->x, 200);
}

static void test_one_age_call_can_expire_several_steps(void **state)
{
    (void)state;

    display_point(7, 7, 6, 0);
    clear_calls();
    /* Three steps' worth of time in one call ages the point three times. */
    display_age(3 * VR17_STEP_US, 0);
    assert_int_equal(count_calls(CALL_POINT), 3);
    assert_ptr_equal(fake.calls[fake.ncalls - 1].color, colors[0][6][NTTL - 3]);
}

static void test_replot_restarts_decay_from_newest_age(void **state)
{
    (void)state;

    /* Old enough (TTL below 2/3 of MAXTTL) that the re-plot is not
       brightened; see test_recent_replot_alternates_brightness. */
    display_point(50, 60, 4, 0);
    display_age(8 * VR17_STEP_US, 0);
    assert_int_equal(P(50, 60)->ttl, MAXTTL - 8);

    clear_calls();
    display_point(50, 60, 4, 0);
    assert_ptr_equal(only_point()->color, colors[0][4][NTTL - 1]);
    assert_int_equal(P(50, 60)->ttl, MAXTTL);
    assert_int_equal(P(50, 60)->level, 4);

    /* A full step must pass again before the next redraw. */
    clear_calls();
    display_age(VR17_STEP_US - DELAY_UNIT, 0);
    assert_int_equal(count_calls(CALL_POINT), 0);
    display_age(DELAY_UNIT, 0);
    assert_ptr_equal(only_point()->color, colors[0][4][NTTL - 1]);
}

static void test_replot_of_queue_head_keeps_followers_on_time(void **state)
{
    (void)state;

    display_point(1, 0, 1, 0);
    display_age(10 * DELAY_UNIT, 0);
    display_point(2, 0, 1, 0);
    /* Re-plotting the head moves it behind point 2. */
    display_age(5 * DELAY_UNIT, 0);
    display_point(1, 0, 1, 0);

    clear_calls();
    display_age(19 * DELAY_UNIT, 0);
    assert_int_equal(count_calls(CALL_POINT), 0);
    display_age(DELAY_UNIT, 0);
    assert_int_equal(only_point()->x, 2);
    clear_calls();
    display_age(5 * DELAY_UNIT, 0);
    assert_int_equal(only_point()->x, 1);
}

static void test_recent_replot_alternates_brightness(void **state)
{
    (void)state;

    /* The "brighten if recently drawn" experiment: a recent point at the
       same level is bumped one level; the next plot at the original level
       is dimmer than the stored level, so it is not bumped and is drawn
       at the original level. */
    int drawn[4];
    for (int i = 0; i < 4; i++) {
        clear_calls();
        display_point(9, 9, 3, 0);
        drawn[i] = P(9, 9)->level;
        assert_ptr_equal(only_point()->color, colors[0][drawn[i]][NTTL - 1]);
    }
    assert_int_equal(drawn[0], 3);
    assert_int_equal(drawn[1], 4);
    assert_int_equal(drawn[2], 3);
    assert_int_equal(drawn[3], 4);
}

static void test_replot_at_max_level_is_not_redrawn(void **state)
{
    (void)state;

    display_point(9, 9, MAXLEVEL, 0);
    clear_calls();
    display_point(9, 9, MAXLEVEL, 0);
    assert_int_equal(count_calls(CALL_POINT), 0);
}

static void test_dim_replot_overwrites_bright_point(void **state)
{
    (void)state;

    display_point(9, 9, MAXLEVEL, 0);
    clear_calls();
    display_point(9, 9, 0, 0);
    assert_ptr_equal(only_point()->color, colors[0][0][NTTL - 1]);
}

static void test_points_off_screen_are_ignored(void **state)
{
    (void)state;

    clear_calls();
    display_point(-1, 0, 3, 0);
    display_point(0, -1, 3, 0);
    display_point(1024, 0, 3, 0);
    display_point(0, 1024, 3, 0);
    assert_int_equal(fake.ncalls, 0);
    assert_true(display_is_blank());
}

static void test_half_resolution_scales_coordinates(void **state)
{
    (void)state;

    drain_and_close(&test_device);
    reset_fake();
    assert_int_equal(display_init(DIS_VR17, RES_HALF, &test_device), 1);
    assert_int_equal(fake.init_x, 512);
    assert_int_equal(display_xpoints(), 1024);

    clear_calls();
    display_point(1023, 7, 2, 0);
    assert_int_equal(only_point()->x, 511);
    assert_int_equal(only_point()->y, 3);
}

static void test_quarter_resolution_divides_coordinates(void **state)
{
    (void)state;

    drain_and_close(&test_device);
    reset_fake();
    assert_int_equal(display_init(DIS_VR17, RES_QUARTER, &test_device), 1);
    assert_int_equal(fake.init_x, 256);

    clear_calls();
    display_point(1023, 7, 2, 0);
    assert_int_equal(only_point()->x, 255);
    assert_int_equal(only_point()->y, 1);
}

static void test_second_color_uses_second_table(void **state)
{
    (void)state;

    drain_and_close(&test_device);
    reset_fake();
    assert_int_equal(display_init(DIS_VR20, RES_FULL, &test_device), 1);

    clear_calls();
    display_point(5, 5, 2, 1);
    assert_ptr_equal(only_point()->color, colors[1][2][NTTL - 1]);
    clear_calls();
    display_age(2 * 100 * DELAY_UNIT, 0);
    assert_int_equal(count_calls(CALL_POINT), 2);
    assert_ptr_equal(fake.calls[fake.ncalls - 1].color, colors[1][2][NTTL - 2]);
}

static void test_close_with_lit_points_then_reinit_keeps_timing(void **state)
{
    (void)state;

    /* Close while a point is partway through a decay step. */
    display_point(1, 1, 3, 0);
    display_age(10 * DELAY_UNIT, 0);
    display_close(&test_device);

    reset_fake();
    assert_int_equal(display_init(DIS_VR17, RES_FULL, &test_device), 1);
    assert_true(display_is_blank());

    /* A fresh point must take a full refresh interval to age. */
    display_point(2, 2, 3, 0);
    clear_calls();
    display_age(VR17_STEP_US - DELAY_UNIT, 0);
    assert_int_equal(count_calls(CALL_POINT), 0);
    display_age(DELAY_UNIT, 0);
    assert_int_equal(count_calls(CALL_POINT), 1);
}

/* --- Light pen ---------------------------------------------------------- */

static void test_light_pen_hits_within_radius(void **state)
{
    (void)state;

    ws_lp_x = 100;
    ws_lp_y = 100;
    /* Default radius 4 at full resolution: distance squared <= 16. */
    assert_int_equal(display_point(100, 100, 3, 0), 1);
    assert_int_equal(display_point(104, 100, 3, 0), 1);
    assert_int_equal(display_point(105, 100, 3, 0), 0);
    assert_int_equal(display_point(103, 103, 3, 0), 0);
    assert_int_equal(display_point(102, 102, 3, 0), 1);
}

static void test_light_pen_absent_never_hits(void **state)
{
    (void)state;

    ws_lp_x = -1;
    ws_lp_y = 100;
    assert_int_equal(display_point(100, 100, 3, 0), 0);
    ws_lp_x = 100;
    ws_lp_y = -1;
    assert_int_equal(display_point(100, 100, 3, 0), 0);
}

static void test_light_pen_radius_is_scaled(void **state)
{
    (void)state;

    drain_and_close(&test_device);
    reset_fake();
    assert_int_equal(display_init(DIS_VR17, RES_HALF, &test_device), 1);

    /* Pen position is in scaled (window) pixels; radius 8 -> 4 pixels. */
    display_lp_radius(8);
    ws_lp_x = 50;
    ws_lp_y = 50;
    assert_int_equal(display_point(108, 100, 3, 0), 1);
    assert_int_equal(display_point(110, 100, 3, 0), 0);
    display_lp_radius(PEN_RADIUS);
}

/* --- Lines, repaint, sync ---------------------------------------------- */

/* Collect the coordinates of recorded point calls. */
static int collect_points(int xy[][2], int max)
{
    int n = 0;
    for (int i = 0; i < fake.ncalls && n < max; i++) {
        if (fake.calls[i].kind == CALL_POINT) {
            xy[n][0] = fake.calls[i].x;
            xy[n][1] = fake.calls[i].y;
            n++;
        }
    }
    return n;
}

static void test_shallow_line_steps_in_x(void **state)
{
    (void)state;

    static const int expected[][2] = {{0, 0}, {1, 1}, {2, 1}, {3, 2}, {4, 2}};
    int got[8][2];

    clear_calls();
    display_line(0, 0, 4, 2, 3);
    assert_int_equal(collect_points(got, 8), 5);
    assert_memory_equal(got, expected, sizeof(expected));
}

static void test_steep_line_steps_in_y(void **state)
{
    (void)state;

    static const int expected[][2] = {{0, 0}, {0, 1}, {1, 2}, {1, 3}};
    int got[8][2];

    clear_calls();
    display_line(0, 0, 1, 3, 3);
    assert_int_equal(collect_points(got, 8), 4);
    assert_memory_equal(got, expected, sizeof(expected));
}

static void test_reversed_line_steps_backwards(void **state)
{
    (void)state;

    /* Not the forward line's mirror: the error term starts at the same
       half-step, so the y steps fall on different columns. */
    static const int expected[][2] = {{4, 2}, {3, 1}, {2, 1}, {1, 0}, {0, 0}};
    int got[8][2];

    clear_calls();
    display_line(4, 2, 0, 0, 3);
    assert_int_equal(collect_points(got, 8), 5);
    assert_memory_equal(got, expected, sizeof(expected));
}

static void test_zero_length_line_plots_one_point(void **state)
{
    (void)state;

    clear_calls();
    display_line(8, 9, 8, 9, 3);
    assert_int_equal(only_point()->x, 8);
    assert_int_equal(only_point()->y, 9);
}

static void test_repaint_redraws_lit_points_in_raster_order(void **state)
{
    (void)state;

    display_point(5, 2, 1, 0);
    display_point(1, 2, 6, 0);
    display_point(9, 0, 3, 0);
    display_age(VR17_STEP_US, 0);

    clear_calls();
    display_repaint();

    /* Repaint draws colors[ttl - 1]; the aging step just drew colors[ttl],
       so a repaint shows each point one step dimmer than it was. */
    assert_int_equal(fake.ncalls, 4);
    assert_int_equal(fake.calls[0].x, 9);
    assert_int_equal(fake.calls[0].y, 0);
    assert_ptr_equal(fake.calls[0].color, colors[0][3][NTTL - 2]);
    assert_int_equal(fake.calls[1].x, 1);
    assert_int_equal(fake.calls[1].y, 2);
    assert_int_equal(fake.calls[2].x, 5);
    assert_int_equal(fake.calls[2].y, 2);
    assert_int_equal(fake.calls[3].kind, CALL_SYNC);
}

static void test_age_syncs_once_per_refresh_interval_calls(void **state)
{
    (void)state;

    /* The sync counter counts calls that reach a DELAY_UNIT, not time:
       every refresh_interval such calls, whatever their length. */
    clear_calls();
    for (int i = 0; i < 25; i++)
        display_age(DELAY_UNIT, 0);
    assert_int_equal(count_calls(CALL_SYNC), 1);
    assert_int_equal(count_calls(CALL_POLL), 1);

    clear_calls();
    for (int i = 0; i < 50; i++)
        display_age(VR17_STEP_US, 0);
    assert_int_equal(count_calls(CALL_SYNC), 2);
}

static void test_sync_beep_reset_forward_to_backend(void **state)
{
    (void)state;

    clear_calls();
    display_sync();
    display_beep();
    display_reset();
    assert_int_equal(fake.ncalls, 3);
    assert_int_equal(fake.calls[0].kind, CALL_POLL);
    assert_int_equal(fake.calls[0].poll_maxus, 0);
    assert_int_equal(fake.calls[1].kind, CALL_SYNC);
    assert_int_equal(fake.calls[2].kind, CALL_BEEP);
}

static void test_close_ignores_other_device(void **state)
{
    (void)state;

    int other;
    clear_calls();
    display_close(&other);
    assert_int_equal(count_calls(CALL_SHUTDOWN), 0);
    assert_true(initialized);

    display_close(&test_device);
    assert_int_equal(count_calls(CALL_SHUTDOWN), 1);
    assert_false(initialized);
    /* Closing again is a no-op. */
    display_close(&test_device);
    assert_int_equal(count_calls(CALL_SHUTDOWN), 1);
}

/* --- Slowdown polling --------------------------------------------------- */

static void test_slowdown_polls_and_sleeps_off_excess_time(void **state)
{
    (void)state;

    /* First check: the elapsed timer has no reading yet (~0), so it only
       polls, and grows the check period by 1/8. */
    fake.elapsed_value = ~0UL;
    clear_calls();
    display_age(1000, 1);
    assert_int_equal(count_delay_polls(), 1);
    assert_int_equal(fake.calls[0].kind, CALL_POLL);
    assert_int_equal(fake.calls[0].poll_maxus, 0);

    /* Not enough simulated time for the next check (period 1125 us). */
    clear_calls();
    display_age(DELAY_UNIT, 1);
    assert_int_equal(count_delay_polls(), 0);

    /* 1250 us simulated in 250 us real: sleep (poll) the 1000 us excess.
       The earlier 250 us call counts toward the next check. */
    fake.elapsed_value = 250;
    clear_calls();
    display_age(1000, 1);
    assert_int_equal(count_delay_polls(), 1);
    assert_int_equal(fake.calls[0].kind, CALL_POLL);
    assert_int_equal(fake.calls[0].poll_maxus, 1000);
}

/* --- Keyboard switches -------------------------------------------------- */

static void test_spacewar_keys_hold_switches_while_down(void **state)
{
    (void)state;

    display_keydown('f');
    display_keydown('K');
    display_keydown('\n');
    assert_int_equal(spacewar_switches, 01 | 0200000 | 020000000000UL);

    display_keyup('F');
    assert_int_equal(spacewar_switches, 0200000 | 020000000000UL);
    assert_int_equal(fake.set_switches_count, 0);

    display_keydown('#');
    assert_int_equal(spacewar_switches, 0200000 | 020000000000UL);
}

static void test_test_switch_keys_toggle_on_key_up(void **state)
{
    (void)state;

    fake.switches1 = 0;
    fake.switches2 = 0;
    display_keyup('1');
    display_keyup('o');
    display_keyup('@');
    display_keyup('O');
    assert_int_equal(fake.switches1, (1UL << 17) | 1UL);
    assert_int_equal(fake.switches2, (1UL << 16) | 1UL);

    display_keyup('1');
    assert_int_equal(fake.switches1, 1UL);

    display_keyup(' ');
    assert_int_equal(fake.switches1, 0);
    assert_int_equal(fake.switches2, 0);

    int before = fake.set_switches_count;
    display_keyup('Z');
    display_keyup('-');
    assert_int_equal(fake.set_switches_count, before);
}

/* --- Initialization defaults and failure (state-changing; run last) --- */

static void test_first_use_initializes_default_type30(void **state)
{
    (void)state;

    reset_fake();
    assert_false(initialized);
    display_point(10, 10, 3, 0);
    assert_true(initialized);
    assert_string_equal(fake.init_name, "Type 30");
    assert_int_equal(fake.init_x, 512);
    assert_int_equal(fake.init_y, 512);
    assert_null(fake.init_dptr);
    assert_int_equal(display_scale(), RES_HALF);
    /* P7 half-life 125000 us -> 32 steps/s -> 125 DELAY_UNITs per step. */
    assert_int_equal(refresh_interval, 125);

    for (int i = 0; i < 4 * NTTL && !display_is_blank(); i++)
        display_age(125 * DELAY_UNIT, 0);
    display_close(NULL);
}

static void test_failed_init_disables_display_for_good(void **state)
{
    (void)state;

    reset_fake();
    assert_int_equal(display_init((enum display_type)9999, RES_FULL, NULL), 0);
    assert_int_equal(count_calls(CALL_INIT), 0);

    /* Once an initialization fails, every later attempt fails at once. */
    assert_int_equal(display_init(DIS_VR17, RES_FULL, NULL), 0);
    assert_int_equal(count_calls(CALL_INIT), 0);
    assert_int_equal(display_point(1, 1, 3, 0), 0);
    assert_int_equal(display_age(VR17_STEP_US, 0), 0);
    assert_int_equal(fake.ncalls, 0);
}

#define DISPLAY_TEST(fn) cmocka_unit_test_setup_teardown(fn, setup_vr17, teardown_display)

int main(void)
{
    const struct CMUnitTest tests[] = {
        DISPLAY_TEST(test_init_reports_geometry_to_backend),
        DISPLAY_TEST(test_init_derives_decay_timing_from_half_life),
        DISPLAY_TEST(test_init_builds_color_table_for_every_age_and_level),
        DISPLAY_TEST(test_color_table_dims_with_age_and_level),
        DISPLAY_TEST(test_reinit_same_type_succeeds_other_type_fails),
        DISPLAY_TEST(test_two_color_display_builds_second_table),
        DISPLAY_TEST(test_color_allocation_failure_falls_back),
        DISPLAY_TEST(test_point_draws_newest_color_and_lights_display),
        DISPLAY_TEST(test_point_decays_one_step_per_refresh_interval),
        DISPLAY_TEST(test_age_below_one_delay_unit_accumulates),
        DISPLAY_TEST(test_points_expire_in_plot_order),
        DISPLAY_TEST(test_one_age_call_can_expire_several_steps),
        DISPLAY_TEST(test_replot_restarts_decay_from_newest_age),
        DISPLAY_TEST(test_replot_of_queue_head_keeps_followers_on_time),
        DISPLAY_TEST(test_recent_replot_alternates_brightness),
        DISPLAY_TEST(test_replot_at_max_level_is_not_redrawn),
        DISPLAY_TEST(test_dim_replot_overwrites_bright_point),
        DISPLAY_TEST(test_points_off_screen_are_ignored),
        DISPLAY_TEST(test_half_resolution_scales_coordinates),
        DISPLAY_TEST(test_quarter_resolution_divides_coordinates),
        DISPLAY_TEST(test_second_color_uses_second_table),
        DISPLAY_TEST(test_close_with_lit_points_then_reinit_keeps_timing),
        DISPLAY_TEST(test_light_pen_hits_within_radius),
        DISPLAY_TEST(test_light_pen_absent_never_hits),
        DISPLAY_TEST(test_light_pen_radius_is_scaled),
        DISPLAY_TEST(test_shallow_line_steps_in_x),
        DISPLAY_TEST(test_steep_line_steps_in_y),
        DISPLAY_TEST(test_reversed_line_steps_backwards),
        DISPLAY_TEST(test_zero_length_line_plots_one_point),
        DISPLAY_TEST(test_repaint_redraws_lit_points_in_raster_order),
        DISPLAY_TEST(test_age_syncs_once_per_refresh_interval_calls),
        DISPLAY_TEST(test_sync_beep_reset_forward_to_backend),
        DISPLAY_TEST(test_close_ignores_other_device),
        DISPLAY_TEST(test_slowdown_polls_and_sleeps_off_excess_time),
        DISPLAY_TEST(test_spacewar_keys_hold_switches_while_down),
        DISPLAY_TEST(test_test_switch_keys_toggle_on_key_up),
        cmocka_unit_test_teardown(test_first_use_initializes_default_type30, teardown_display),
        cmocka_unit_test(test_failed_init_disables_display_for_good),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
