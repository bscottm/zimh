/* test_display.c: tests for the XY display library */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * These tests pin down display.c (the color tables, the step clock, the
 * tiled frame drawing, plotting, light pen, and keyboard switches)
 * through a fake ws_* backend that records every call and keeps a frame
 * buffer of what ws_draw() painted. The frame callback that the real
 * backend runs on the SDL thread is run here by the test, one frame at a
 * time, except in the threaded stress test.
 *
 * display.c is included directly so the tests can see its file-scope
 * constants and state. Its state is static and persists across tests, so
 * every test that initializes the display closes it in its teardown, and
 * the tests that make initialization fail permanently run last.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "test_cmocka.h"

#include "sim_atomic.h"
#include "sim_threads.h"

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
    CALL_FRAME_FN,
    CALL_DRAW,
    CALL_PLOT,
    CALL_POLL,
    CALL_BEEP,
};

typedef struct {
    enum fake_call_kind kind;
    int x, y, w, h; /* CALL_DRAW, CALL_PLOT */
    uint32_t black; /* CALL_PLOT */
    int shift;      /* CALL_PLOT: tile-local position shift */
    int nruns;      /* CALL_PLOT */
    int npoints;    /* CALL_PLOT: points in all runs */
    int poll_maxus; /* CALL_POLL */
    int period_ms;  /* CALL_FRAME_FN */
    bool fn_set;    /* CALL_FRAME_FN */
} fake_call;

/* A color asked of ws_color_rgb(), remembered so tests can decode the
   pixel handed back (FAKE_PIXEL plus the color's index here). */
typedef struct {
    int r, g, b;
} fake_color;

#define MAX_CALLS 8192
#define MAX_COLORS 1024
#define MAX_RUNS (TILE_SIZE * TILE_SIZE) /* a point per run at worst */
#define FAKE_PIXEL 0xff000000u
#define NEVER_DRAWN 0x00badbadu

static struct {
    fake_call calls[MAX_CALLS];
    int ncalls;
    bool quiet; /* record nothing (the stress test's two threads) */
    fake_color colors[MAX_COLORS];
    int ncolors;
    bool fail_init;
    bool fail_frame_fn;
    const char *init_name;
    int init_x, init_y;
    struct DEVICE *init_dptr;
    uint32_t *frame; /* what ws_draw() painted, top row first */
    ws_frame_fn frame_fn;
    void *frame_arg;
    unsigned long elapsed_value;
    unsigned long switches1, switches2;
    int set_switches_count;
    bool can_plot;                  /* what ws_can_plot() reports */
    struct ws_run last_runs[MAX_RUNS];  /* the latest ws_plot(), copied */
    uint16_t last_pos[MAX_RUNS];
    int last_nruns, last_npoints;
} fake;

int ws_lp_x = -1;
int ws_lp_y = -1;

/* Append one recorded backend call; tests fail loudly on overflow. */
static fake_call *record_call(enum fake_call_kind kind)
{
    static fake_call ignored;

    if (fake.quiet)
        return &ignored;
    assert_true(fake.ncalls < MAX_CALLS);
    fake_call *call = &fake.calls[fake.ncalls++];
    memset(call, 0, sizeof(*call));
    call->kind = kind;
    return call;
}

bool ws_init(const char *name, int xp, int yp, struct DEVICE *dptr)
{
    record_call(CALL_INIT);
    fake.init_name = name;
    fake.init_x = xp;
    fake.init_y = yp;
    fake.init_dptr = dptr;
    if (fake.fail_init)
        return false;
    fake.frame = malloc((size_t)xp * (size_t)yp * sizeof(*fake.frame));
    assert_non_null(fake.frame);
    for (size_t i = 0; i < (size_t)xp * (size_t)yp; i++)
        fake.frame[i] = NEVER_DRAWN;
    return true;
}

void ws_shutdown(void)
{
    record_call(CALL_SHUTDOWN);
    free(fake.frame);
    fake.frame = NULL;
}

uint32_t ws_color_rgb(int r, int g, int b)
{
    assert_true(fake.ncolors < MAX_COLORS);
    fake_color *color = &fake.colors[fake.ncolors];
    color->r = r;
    color->g = g;
    color->b = b;
    return FAKE_PIXEL | (uint32_t)fake.ncolors++;
}

/* Decode a pixel handed out by ws_color_rgb(). */
static const fake_color *rgb_of(uint32_t pixel)
{
    assert_int_equal(pixel & ~0xffffffu, FAKE_PIXEL);
    assert_true((int)(pixel & 0xffffffu) < fake.ncolors);
    return &fake.colors[pixel & 0xffffffu];
}

bool ws_set_frame_callback(int period_ms, ws_frame_fn fn, void *arg)
{
    fake_call *call = record_call(CALL_FRAME_FN);

    call->period_ms = period_ms;
    call->fn_set = (fn != NULL);
    if (fn != NULL && fake.fail_frame_fn)
        return false;
    fake.frame_fn = fn;
    fake.frame_arg = arg;
    return true;
}

void ws_draw(int x, int y, int w, int h, const uint32_t *pixels)
{
    fake_call *call = record_call(CALL_DRAW);

    call->x = x;
    call->y = y;
    call->w = w;
    call->h = h;
    assert_non_null(fake.frame);
    assert_true(x >= 0 && y >= 0 && w > 0 && h > 0);
    assert_true(x + w <= fake.init_x && y + h <= fake.init_y);
    for (int row = 0; row < h; row++)
        memcpy(&fake.frame[(size_t)(y + row) * fake.init_x + x], &pixels[row * w], w * sizeof(*pixels));
}

bool ws_can_plot(void)
{
    return fake.can_plot;
}

/* Record a tile plot and paint it into the frame as a plotting backend
   would: the tile black, then each run's points in the run's pixel. */
void ws_plot(const struct ws_tile_plot *tp)
{
    fake_call *call = record_call(CALL_PLOT);
    int at = 0;

    call->x = tp->x;
    call->y = tp->y;
    call->w = tp->w;
    call->h = tp->h;
    call->black = tp->black;
    call->shift = tp->pos_shift;
    call->nruns = tp->nruns;
    assert_non_null(fake.frame);
    assert_true(tp->x >= 0 && tp->y >= 0 && tp->w > 0 && tp->h > 0);
    assert_true(tp->x + tp->w <= fake.init_x && tp->y + tp->h <= fake.init_y);
    assert_true(tp->nruns >= 0 && tp->nruns <= MAX_RUNS);
    for (int row = 0; row < tp->h; row++)
        for (int col = 0; col < tp->w; col++)
            fake.frame[(size_t)(tp->y + row) * fake.init_x + tp->x + col] = tp->black;
    for (int r = 0; r < tp->nruns; r++) {
        assert_true(tp->runs[r].n > 0);
        fake.last_runs[r] = tp->runs[r];
        for (int k = 0; k < tp->runs[r].n; k++, at++) {
            int px = tp->pos[at] & ((1 << tp->pos_shift) - 1);
            int py = tp->pos[at] >> tp->pos_shift;

            assert_true(at < MAX_RUNS);
            assert_true(px < tp->w && py < tp->h);
            fake.last_pos[at] = tp->pos[at];
            fake.frame[(size_t)(tp->y + py) * fake.init_x + tp->x + px] = tp->runs[r].pixel;
        }
    }
    fake.last_nruns = tp->nruns;
    fake.last_npoints = at;
    call->npoints = at;
}

void ws_poll(int maxus)
{
    record_call(CALL_POLL)->poll_maxus = maxus;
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

/* Return the only recorded draw; fail unless there is exactly one. */
static const fake_call *only_draw(void)
{
    const fake_call *found = NULL;
    for (int i = 0; i < fake.ncalls; i++) {
        if (fake.calls[i].kind == CALL_DRAW) {
            assert_null(found);
            found = &fake.calls[i];
        }
    }
    assert_non_null(found);
    return found;
}

/* Run one frame, as the SDL thread would, and count what it drew. */
static int run_frame(void)
{
    clear_calls();
    assert_non_null(fake.frame_fn);
    fake.frame_fn(fake.frame_arg);
    return count_calls(CALL_DRAW);
}

/* The colors[..][] entry for a point age steps old: the newest entry for
   ages 0 and 1, then one entry dimmer per step. */
static int shade(int age)
{
    return age <= 1 ? NTTL - 1 : NTTL - age;
}

/* The painted pixel at display (x, y), (0, 0) at the lower left. */
static uint32_t pixel_at(int x, int y)
{
    return fake.frame[(size_t)(fake.init_y - 1 - y) * fake.init_x + x];
}

/* The stamp of display point (x, y), (0, 0) at the lower left. */
static uint32_t stamp_at(int x, int y)
{
    return sim_atomic_u32_get(
        &stamps[(size_t)(ypixels - 1 - y) * xpixels + x]);
}

/* Count the pixels with a stamp. */
static int count_stamped(void)
{
    int n = 0;
    for (size_t i = 0; i < (size_t)xpixels * ypixels; i++)
        if (sim_atomic_u32_get(&stamps[i]) != 0)
            n++;
    return n;
}

#define BLACK (colors[0][0][0])

/* --- Fixtures --------------------------------------------------------- */

/* The display library only passes device pointers through and never
   sees inside one, so this test can complete the type its own way. */
struct DEVICE {
    int unused;
};

/* VR17: one P29 phosphor, half-life 25000 us, 1024x1024 points. */
static struct DEVICE test_device;
static struct DEVICE other_device;

/* Microseconds per decay step for the VR17: refresh_interval DELAY_UNITs. */
#define VR17_STEP_US (25 * DELAY_UNIT)

static void reset_fake(void)
{
    free(fake.frame);
    memset(&fake, 0, sizeof(fake));
    ws_lp_x = -1;
    ws_lp_y = -1;
    spacewar_switches = 0;
}

/* Close the display and start the fake afresh, then open `type`. */
static void reopen(enum display_type type, int scale_factor)
{
    display_close(device);
    reset_fake();
    assert_int_equal(display_init(type, scale_factor, &test_device), 1);
}

static int setup_vr17(void **state)
{
    (void)state;
    reset_fake();
    assert_int_equal(display_init(DIS_VR17, RES_FULL, &test_device), 1);
    return 0;
}

static int teardown_display(void **state)
{
    (void)state;
    if (initialized)
        display_close(device);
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
    assert_ptr_equal(fake.init_dptr, &test_device);
    assert_int_equal(display_xpoints(), 1024);
    assert_int_equal(display_ypoints(), 1024);
    assert_int_equal(display_scale(), RES_FULL);
    assert_true(display_is_blank());
    assert_int_equal(xtiles, 1024 / TILE_SIZE);
    assert_int_equal(ytiles, 1024 / TILE_SIZE);
}

static void test_init_installs_frame_callback(void **state)
{
    (void)state;

    /* Installed after the window is open and the color tables are built. */
    assert_int_equal(fake.calls[0].kind, CALL_INIT);
    assert_int_equal(fake.calls[fake.ncalls - 1].kind, CALL_FRAME_FN);
    assert_true(fake.calls[fake.ncalls - 1].fn_set);
    assert_int_equal(fake.calls[fake.ncalls - 1].period_ms, FRAME_MS);
    assert_non_null(fake.frame_fn);

    /* Nothing is lit, so a frame draws nothing. */
    assert_int_equal(run_frame(), 0);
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

    /* One black for TTL 0 (point off), then TTL 1..NTTL-1 for each of the
       8 levels. */
    assert_int_equal(fake.ncolors, 1 + (NTTL - 1) * NLEVELS);
    const fake_color *black = rgb_of(BLACK);
    assert_int_equal(black->r + black->g + black->b, 0);
    for (int level = 0; level < NLEVELS; level++) {
        assert_int_equal(colors[0][level][0], BLACK);
        for (int ttl = 1; ttl < NTTL; ttl++)
            assert_int_not_equal(colors[0][level][ttl], BLACK);
    }
}

static void test_color_table_dims_with_age_and_level(void **state)
{
    (void)state;

    const fake_color *newest_bright = rgb_of(colors[0][MAXLEVEL][NTTL - 1]);
    const fake_color *older_bright = rgb_of(colors[0][MAXLEVEL][NTTL - 2]);
    const fake_color *newest_dim = rgb_of(colors[0][0][NTTL - 1]);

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

    reopen(DIS_VR20, RES_FULL);

    assert_int_equal(fake.ncolors, 2 * (1 + (NTTL - 1) * NLEVELS));
    const fake_color *red = rgb_of(colors[1][MAXLEVEL][NTTL - 1]);
    assert_true(red->r > red->g);
    /* VR20 takes the longer half-life of its two colors (red, 100000 us). */
    assert_int_equal(refresh_rate, 40);
    assert_int_equal(refresh_interval, 100);
}

/* --- Stamps and the step clock ----------------------------------------- */

static void test_stamp_packs_step_level_and_color(void **state)
{
    (void)state;

    uint32_t s = STAMP(0xabcdef, 5, 1);
    assert_int_equal(STAMP_STEP(s), 0xabcdef);
    assert_int_equal(STAMP_LEVEL(s), 5);
    assert_int_equal(STAMP_COLOR(s), 1);
    /* Even step 0, level 0, color 0 is distinct from a dark pixel. */
    assert_int_not_equal(STAMP(0, 0, 0), 0);
    assert_int_equal(STAMP_LEVEL(STAMP(STEP_MASK, MAXLEVEL, 0)), MAXLEVEL);
}

static void test_step_age_wraps_and_treats_future_stamps_as_new(void **state)
{
    (void)state;

    assert_int_equal(step_age(5, 5), 0);
    assert_int_equal(step_age(5, 3), 2);
    assert_int_equal(step_age(1, STEP_MASK), 2);
    assert_int_equal(step_age(0, STEP_MASK - 18), 19);
    /* Stamped after the frame read the clock: brand new, not ancient. */
    assert_int_equal(step_age(5, 6), 0);
    assert_int_equal(step_age(STEP_MASK, 0), 0);
}

static void test_step_clock_advances_on_simulated_time(void **state)
{
    (void)state;

    assert_int_equal(sim_atomic_u32_get(&now_step), 0);
    display_age(VR17_STEP_US - 1, 0);
    assert_int_equal(sim_atomic_u32_get(&now_step), 0);
    display_age(1, 0);
    assert_int_equal(sim_atomic_u32_get(&now_step), 1);
    /* One call can pass several steps; the remainder carries over. */
    display_age(3 * VR17_STEP_US + 7, 0);
    assert_int_equal(sim_atomic_u32_get(&now_step), 4);
    display_age(VR17_STEP_US - 7, 0);
    assert_int_equal(sim_atomic_u32_get(&now_step), 5);
}

/* Verify that all shared display state uses the atomic wrappers. */
static void test_shared_state_uses_atomic_wrappers(void **state)
{
    (void)state;

    sim_atomic_u32_put(&now_step, 7);
    sim_atomic_u32_put(&stamps[0], 11);
    sim_atomic_u8_put(&tile_dirty[0], 1);
    assert_int_equal(sim_atomic_u32_get(&now_step), 7);
    assert_int_equal(sim_atomic_u32_get(&stamps[0]), 11);
    assert_int_equal(sim_atomic_u8_get(&tile_dirty[0]), 1);
}

static void test_step_clock_wraps_at_24_bits(void **state)
{
    (void)state;

    sim_atomic_u32_put(&now_step, STEP_MASK - 1);
    drawn_step = STEP_MASK - 1;
    display_point(3, 4, MAXLEVEL, 0);
    display_age(3 * VR17_STEP_US, 0);
    assert_int_equal(sim_atomic_u32_get(&now_step), 1);
    run_frame();
    assert_int_equal(pixel_at(3, 4), colors[0][MAXLEVEL][shade(3)]);
    assert_false(display_is_blank());
}

/* --- Plotting and decay ------------------------------------------------ */

static void test_point_is_drawn_by_the_next_frame(void **state)
{
    (void)state;

    clear_calls();
    assert_int_equal(display_point(10, 20, 5, 0), 0);
    assert_false(display_is_blank());
    /* Plotting only stamps; it draws nothing itself. */
    assert_int_equal(fake.ncalls, 0);
    assert_int_equal(stamp_at(10, 20), STAMP(0, 5, 0));

    /* The frame draws the one tile that holds it: screen row 1003. */
    assert_int_equal(run_frame(), 1);
    const fake_call *draw = only_draw();
    assert_int_equal(draw->x, 0);
    assert_int_equal(draw->y, 992);
    assert_int_equal(draw->w, TILE_SIZE);
    assert_int_equal(draw->h, TILE_SIZE);
    assert_int_equal(pixel_at(10, 20), colors[0][5][NTTL - 1]);
    assert_int_equal(pixel_at(11, 20), BLACK);
    assert_int_equal(pixel_at(10, 21), BLACK);

    /* Nothing changed: the next frame draws nothing. */
    assert_int_equal(run_frame(), 0);
}

static void test_point_decays_one_step_per_step_clock(void **state)
{
    (void)state;

    display_point(3, 4, MAXLEVEL, 0);

    /* The newest color is shown for two steps, so that a display refreshed
       once per step never dims as a whole; then each older color is shown
       for one step, and the dimmest (entry 1) at age NTTL - 1. */
    assert_int_equal(LIFETIME, NTTL);
    assert_int_equal(shade(0), NTTL - 1);
    assert_int_equal(shade(1), NTTL - 1);
    assert_int_equal(shade(2), NTTL - 2);
    assert_int_equal(shade(LIFETIME - 1), 1);
    for (int age = 0; age < LIFETIME; age++) {
        assert_int_equal(run_frame(), 1);
        assert_int_equal(pixel_at(3, 4), colors[0][MAXLEVEL][shade(age)]);
        assert_false(display_is_blank());
        /* One DELAY_UNIT short of the step: the next frame draws nothing. */
        assert_int_equal(display_age(VR17_STEP_US - DELAY_UNIT, 0), 0);
        assert_int_equal(run_frame(), 0);
        assert_int_equal(display_age(DELAY_UNIT, 0), 1);
    }
    /* LIFETIME steps on, the frame paints it black and clears its stamp. */
    assert_true(display_is_blank());
    assert_int_equal(run_frame(), 1);
    assert_int_equal(pixel_at(3, 4), BLACK);
    assert_int_equal(stamp_at(3, 4), 0);
    assert_int_equal(nactive, 0);

    /* The tile has left the active list: later steps draw nothing. */
    assert_int_equal(display_age(VR17_STEP_US, 0), 0);
    assert_int_equal(run_frame(), 0);
}

static void test_age_below_one_step_accumulates(void **state)
{
    (void)state;

    display_point(1, 1, 3, 0);
    run_frame();
    /* Short calls add up to exactly one step. */
    for (int i = 0; i < 49; i++)
        assert_int_equal(display_age(VR17_STEP_US / 50, 0), 0);
    assert_int_equal(run_frame(), 0);
    assert_int_equal(sim_atomic_u32_get(&now_step), 0);
    assert_int_equal(display_age(VR17_STEP_US / 50, 0), 1);
    assert_int_equal(sim_atomic_u32_get(&now_step), 1);
    assert_int_equal(run_frame(), 1);
    assert_int_equal(pixel_at(1, 1), colors[0][3][shade(1)]);
}

static void test_points_age_together_on_the_step_clock(void **state)
{
    (void)state;

    /* Stamps are rounded to the step: a point plotted 10 units into a step
       dims at the same moment as one plotted at its start. */
    display_point(100, 0, 2, 0);
    display_age(10 * DELAY_UNIT, 0);
    display_point(200, 0, 2, 0);
    run_frame();
    display_age(15 * DELAY_UNIT + VR17_STEP_US, 0); /* to step 2 */
    assert_int_equal(run_frame(), 2); /* one tile each */
    assert_int_equal(pixel_at(100, 0), colors[0][2][shade(2)]);
    assert_int_equal(pixel_at(200, 0), colors[0][2][shade(2)]);
}

static void test_one_age_call_can_pass_several_steps(void **state)
{
    (void)state;

    display_point(7, 7, 6, 0);
    run_frame();
    assert_int_equal(display_age(3 * VR17_STEP_US, 0), 1);
    /* The frame shows the latest age; the ages between are skipped. */
    assert_int_equal(run_frame(), 1);
    assert_int_equal(pixel_at(7, 7), colors[0][6][shade(3)]);
}

static void test_replot_restarts_decay_from_newest_age(void **state)
{
    (void)state;

    /* Old enough (8 steps) that the re-plot is not brightened; see
       test_recent_replot_stays_brightened. */
    display_point(50, 60, 4, 0);
    display_age(8 * VR17_STEP_US, 0);
    run_frame();
    assert_int_equal(pixel_at(50, 60), colors[0][4][shade(8)]);

    display_point(50, 60, 4, 0);
    assert_int_equal(stamp_at(50, 60), STAMP(8, 4, 0));
    assert_int_equal(run_frame(), 1);
    assert_int_equal(pixel_at(50, 60), colors[0][4][NTTL - 1]);
}

static void test_recent_replot_stays_brightened(void **state)
{
    (void)state;

    /* The "brighten if recently drawn" rule: a recent point at the same
       level is bumped one level, and later plots at the original level
       keep it there instead of alternating (which flickered). */
    int drawn[4];
    for (int i = 0; i < 4; i++) {
        display_point(9, 9, 3, 0);
        drawn[i] = STAMP_LEVEL(stamp_at(9, 9));
        assert_int_equal(run_frame(), i < 2 ? 1 : 0); /* stable: nothing to redraw */
        assert_int_equal(pixel_at(9, 9), colors[0][drawn[i]][NTTL - 1]);
    }
    assert_int_equal(drawn[0], 3);
    assert_int_equal(drawn[1], 4);
    assert_int_equal(drawn[2], 4);
    assert_int_equal(drawn[3], 4);

    /* A brighter beam over a recent point is bumped above its own level. */
    display_point(40, 40, 3, 0);
    display_point(40, 40, 5, 0);
    assert_int_equal(STAMP_LEVEL(stamp_at(40, 40)), 6);

    /* A beam two levels dimmer is not bumped: it dims the point. */
    display_point(50, 50, 5, 0);
    display_point(50, 50, 3, 0);
    assert_int_equal(STAMP_LEVEL(stamp_at(50, 50)), 3);

    /* No bump past the brightest level. */
    display_point(60, 60, MAXLEVEL, 0);
    display_point(60, 60, MAXLEVEL, 0);
    assert_int_equal(STAMP_LEVEL(stamp_at(60, 60)), MAXLEVEL);

    /* A different color is not bumped. */
    display_point(70, 70, 3, 0);
    display_point(70, 70, 3, 1);
    assert_int_equal(STAMP_LEVEL(stamp_at(70, 70)), 3);

    /* A brightened point that is no longer recent is not kept bright. */
    display_point(80, 80, 3, 0);
    display_point(80, 80, 3, 0);
    display_age(8 * VR17_STEP_US, 0);
    display_point(80, 80, 3, 0);
    assert_int_equal(STAMP_LEVEL(stamp_at(80, 80)), 3);

    /* "Recent" is up to 7 steps old (the old TTL >= 2/3 of MAXTTL). */
    display_point(20, 20, 3, 0);
    display_age(7 * VR17_STEP_US, 0);
    display_point(20, 20, 3, 0);
    assert_int_equal(STAMP_LEVEL(stamp_at(20, 20)), 4);
    display_point(30, 30, 3, 0);
    display_age(8 * VR17_STEP_US, 0);
    display_point(30, 30, 3, 0);
    assert_int_equal(STAMP_LEVEL(stamp_at(30, 30)), 3);
}

static void test_identical_replot_draws_nothing(void **state)
{
    (void)state;

    display_point(9, 9, MAXLEVEL, 0);
    run_frame();
    /* Same step, level and color: the stamp does not change. */
    display_point(9, 9, MAXLEVEL, 0);
    assert_int_equal(run_frame(), 0);
}

static void test_dim_replot_overwrites_bright_point(void **state)
{
    (void)state;

    display_point(9, 9, MAXLEVEL, 0);
    run_frame();
    display_point(9, 9, 0, 0);
    assert_int_equal(run_frame(), 1);
    assert_int_equal(pixel_at(9, 9), colors[0][0][NTTL - 1]);
}

static void test_points_off_screen_are_ignored(void **state)
{
    (void)state;

    display_point(-1, 0, 3, 0);
    display_point(0, -1, 3, 0);
    display_point(1024, 0, 3, 0);
    display_point(0, 1024, 3, 0);
    assert_int_equal(count_stamped(), 0);
    assert_int_equal(run_frame(), 0);
    assert_true(display_is_blank());
}

static void test_corners_land_in_the_corner_tiles(void **state)
{
    (void)state;

    display_point(0, 0, 3, 0);
    display_point(1023, 1023, 3, 0);
    assert_int_equal(run_frame(), 2);
    assert_int_equal(pixel_at(0, 0), colors[0][3][NTTL - 1]);
    assert_int_equal(pixel_at(1023, 1023), colors[0][3][NTTL - 1]);
    /* (0, 0) is the bottom left: the last screen row, first column. */
    assert_int_equal(fake.frame[1023 * 1024], colors[0][3][NTTL - 1]);
    assert_int_equal(fake.frame[1023], colors[0][3][NTTL - 1]);
}

static void test_half_resolution_scales_coordinates(void **state)
{
    (void)state;

    reopen(DIS_VR17, RES_HALF);
    assert_int_equal(fake.init_x, 512);
    assert_int_equal(display_xpoints(), 1024);

    display_point(1023, 7, 2, 0);
    run_frame();
    assert_int_equal(pixel_at(511, 3), colors[0][2][NTTL - 1]);
    assert_int_equal(count_stamped(), 1);
}

static void test_quarter_resolution_divides_coordinates(void **state)
{
    (void)state;

    reopen(DIS_VR17, RES_QUARTER);
    assert_int_equal(fake.init_x, 256);

    display_point(1023, 7, 2, 0);
    run_frame();
    assert_int_equal(pixel_at(255, 1), colors[0][2][NTTL - 1]);
}

static void test_second_color_uses_second_table(void **state)
{
    (void)state;

    reopen(DIS_VR20, RES_FULL);

    display_point(5, 5, 2, 1);
    run_frame();
    assert_int_equal(pixel_at(5, 5), colors[1][2][NTTL - 1]);
    display_age(2 * 100 * DELAY_UNIT, 0);
    run_frame();
    assert_int_equal(pixel_at(5, 5), colors[1][2][shade(2)]);
}

static void test_close_with_lit_points_then_reinit_starts_fresh(void **state)
{
    (void)state;

    /* Close while a point is lit and partway through a decay step. */
    display_point(1, 1, 3, 0);
    display_age(VR17_STEP_US + 10 * DELAY_UNIT, 0);
    reopen(DIS_VR17, RES_FULL);
    assert_true(display_is_blank());
    assert_int_equal(count_stamped(), 0);
    assert_int_equal(sim_atomic_u32_get(&now_step), 0);
    assert_int_equal(run_frame(), 0);

    /* A fresh point takes a full step to age: the partial step was
       dropped with the old display. */
    display_point(2, 2, 3, 0);
    display_age(VR17_STEP_US - DELAY_UNIT, 0);
    assert_int_equal(sim_atomic_u32_get(&now_step), 0);
    run_frame();
    assert_int_equal(pixel_at(2, 2), colors[0][3][shade(0)]);
    display_age(DELAY_UNIT, 0);
    assert_int_equal(sim_atomic_u32_get(&now_step), 1);
    display_age(VR17_STEP_US, 0);
    run_frame();
    assert_int_equal(pixel_at(2, 2), colors[0][3][shade(2)]);
}

/* --- Tiles --------------------------------------------------------------- */

static void test_only_tiles_with_changes_are_drawn(void **state)
{
    (void)state;

    display_point(40, 1023, 3, 0); /* screen (40, 0): tile 1 of row 0 */
    display_point(700, 0, 3, 0);   /* screen (700, 1023): last tile row */
    assert_int_equal(run_frame(), 2);
    assert_int_equal(nactive, 2);

    /* Each draw is the 32x32 tile around a point. */
    bool saw_first = false, saw_second = false;
    for (int i = 0; i < fake.ncalls; i++) {
        const fake_call *c = &fake.calls[i];
        if (c->x == 32 && c->y == 0)
            saw_first = true;
        if (c->x == 672 && c->y == 992)
            saw_second = true;
        assert_int_equal(c->w, TILE_SIZE);
        assert_int_equal(c->h, TILE_SIZE);
    }
    assert_true(saw_first);
    assert_true(saw_second);

    /* A new point in one of them redraws only that one. */
    display_point(41, 1023, 3, 0);
    assert_int_equal(run_frame(), 1);
    assert_int_equal(only_draw()->x, 32);
}

static void test_dark_tiles_leave_the_active_list(void **state)
{
    (void)state;

    /* Three tiles lit 5 steps apart go dark 5 steps apart; the swap
       removal of each must leave the others aging correctly. */
    display_point(0, 0, 3, 0);
    run_frame();
    display_age(5 * VR17_STEP_US, 0);
    display_point(100, 0, 3, 0);
    run_frame();
    display_age(5 * VR17_STEP_US, 0);
    display_point(200, 0, 3, 0);
    run_frame();
    assert_int_equal(nactive, 3);

    display_age(10 * VR17_STEP_US, 0); /* step 20: the first goes dark */
    assert_int_equal(run_frame(), 3);
    assert_int_equal(nactive, 2);
    assert_int_equal(pixel_at(0, 0), BLACK);
    assert_int_equal(pixel_at(100, 0), colors[0][3][shade(15)]);
    assert_int_equal(pixel_at(200, 0), colors[0][3][shade(10)]);

    display_age(5 * VR17_STEP_US, 0); /* step 25: the second goes dark */
    assert_int_equal(run_frame(), 2);
    assert_int_equal(nactive, 1);
    assert_int_equal(active[0], 200 / TILE_SIZE + (1023 / TILE_SIZE) * xtiles);
    assert_int_equal(active_slot[active[0]], 0);
    assert_int_equal(pixel_at(200, 0), colors[0][3][shade(15)]);

    display_age(5 * VR17_STEP_US, 0); /* step 30: all dark */
    assert_int_equal(run_frame(), 1);
    assert_int_equal(nactive, 0);
    assert_int_equal(count_stamped(), 0);
    for (int tile = 0; tile < xtiles * ytiles; tile++)
        assert_int_equal(active_slot[tile], -1);
}

static void test_edge_tiles_are_clipped(void **state)
{
    (void)state;

    /* LINC: 512x511, so the bottom tile row is 31 pixels high. */
    reopen(DIS_LINC, RES_FULL);
    assert_int_equal(ytiles, 16);

    display_point(511, 0, 3, 0); /* screen (511, 510) */
    assert_int_equal(run_frame(), 1);
    assert_int_equal(only_draw()->x, 480);
    assert_int_equal(only_draw()->y, 480);
    assert_int_equal(only_draw()->h, 31);
    assert_int_equal(pixel_at(511, 0), colors[0][3][NTTL - 1]);

    display_point(0, 510, 3, 0); /* screen (0, 0) */
    assert_int_equal(run_frame(), 1);
    assert_int_equal(only_draw()->y, 0);
    assert_int_equal(only_draw()->h, TILE_SIZE);
}

static void test_stopped_simulator_freezes_the_display(void **state)
{
    (void)state;

    display_point(5, 5, 4, 0);
    display_age(3 * VR17_STEP_US, 0);
    run_frame();
    /* No simulated time passes: frames redraw nothing, nothing fades. */
    for (int i = 0; i < 10; i++)
        assert_int_equal(run_frame(), 0);
    assert_int_equal(pixel_at(5, 5), colors[0][4][shade(3)]);
}

static void test_repaint_redraws_every_tile(void **state)
{
    (void)state;

    display_point(5, 2, 1, 0);
    run_frame();
    display_repaint();
    /* Every tile is drawn; the dark ones are dropped again at once. */
    assert_int_equal(run_frame(), xtiles * ytiles);
    assert_int_equal(nactive, 1);
    assert_int_equal(pixel_at(5, 2), colors[0][1][NTTL - 1]);
    assert_int_equal(pixel_at(500, 500), BLACK);
    assert_int_equal(run_frame(), 0);
}

static void test_frame_clears_stamps_of_dark_pixels_only(void **state)
{
    (void)state;

    display_point(3, 3, 2, 0);
    display_point(4, 3, 2, 0);
    run_frame();
    display_age((LIFETIME - 1) * VR17_STEP_US, 0);
    display_point(4, 3, 2, 0); /* re-lit: stays */
    display_age(VR17_STEP_US, 0);
    run_frame();
    assert_int_equal(stamp_at(3, 3), 0);
    assert_int_not_equal(stamp_at(4, 3), 0);
    assert_int_equal(pixel_at(3, 3), BLACK);
    assert_int_equal(pixel_at(4, 3), colors[0][2][shade(1)]);
}

/* --- Lit-point lists ------------------------------------------------------ */

/* Plot at screen pixel (sx, sy), (0, 0) the top left, as the frame is. */
static void plot_screen(int sx, int sy, int level)
{
    display_point(sx, ypixels - 1 - sy, level, 0);
}

/* The painted pixel at screen (sx, sy), (0, 0) the top left. */
static uint32_t screen_pixel(int sx, int sy)
{
    return fake.frame[(size_t)sy * fake.init_x + sx];
}

/* The stamp at screen (sx, sy), (0, 0) the top left. */
static uint32_t screen_stamp(int sx, int sy)
{
    return sim_atomic_u32_get(&stamps[(size_t)sy * xpixels + sx]);
}

/* A point's tile-local position as the lists store it. */
#define LOCAL(X, Y) ((uint16_t)(((Y) << TILE_SHIFT) | (X)))

static void test_frame_collects_a_tiles_lit_points(void **state)
{
    (void)state;

    plot_screen(5, 0, 3);
    plot_screen(6, 2, 4);
    run_frame();
    assert_int_equal(tile_pts[0].n, 2);
    /* Scan order: top row first, left to right. */
    assert_int_equal(tile_pts[0].pos[0], LOCAL(5, 0));
    assert_int_equal(tile_pts[0].stamp[0], STAMP(0, 3, 0));
    assert_int_equal(tile_pts[0].pos[1], LOCAL(6, 2));
    assert_int_equal(tile_pts[0].stamp[1], STAMP(0, 4, 0));

    /* A later plot rebuilds the list; nothing is listed twice. */
    plot_screen(7, 2, 5);
    run_frame();
    assert_int_equal(tile_pts[0].n, 3);
    assert_int_equal(tile_pts[0].pos[2], LOCAL(7, 2));
    assert_int_equal(tile_pts[0].stamp[2], STAMP(0, 5, 0));
}

static void test_list_positions_are_relative_to_their_tile(void **state)
{
    (void)state;

    /* Screen (70, 40) is tile (2, 1), at (6, 8) inside it. */
    plot_screen(70, 40, 3);
    run_frame();
    assert_int_equal(tile_pts[1 * xtiles + 2].n, 1);
    assert_int_equal(tile_pts[1 * xtiles + 2].pos[0], LOCAL(6, 8));
    assert_int_equal(tile_pts[0].n, 0);
}

static void test_step_tick_ages_the_list_without_rescanning(void **state)
{
    (void)state;

    plot_screen(5, 0, 3);
    run_frame();

    /* A stamp that is in the stamps but was never announced by a dirty
       tile: only a rescan would find it. */
    sim_atomic_u32_put(&stamps[2 * xpixels + 9], STAMP(0, 4, 0));
    display_age(VR17_STEP_US, 0);
    assert_int_equal(run_frame(), 1);
    assert_int_equal(tile_pts[0].n, 1);
    assert_int_equal(screen_pixel(5, 0), colors[0][3][shade(1)]);
    assert_int_equal(screen_pixel(9, 2), BLACK);

    /* A repaint marks the tile, and the rescan finds it. */
    display_repaint();
    run_frame();
    assert_int_equal(tile_pts[0].n, 2);
    assert_int_equal(screen_pixel(9, 2), colors[0][4][shade(1)]);
}

static void test_expired_points_leave_the_list_and_clear_their_stamps(void **state)
{
    (void)state;

    plot_screen(1, 0, 3); /* step 0 */
    run_frame();
    display_age(3 * VR17_STEP_US, 0);
    plot_screen(2, 0, 3); /* step 3 */
    plot_screen(3, 0, 3);
    run_frame();
    assert_int_equal(tile_pts[0].n, 3);

    display_age((LIFETIME - 3) * VR17_STEP_US, 0); /* the first is LIFETIME old */
    run_frame();
    assert_int_equal(tile_pts[0].n, 2);
    assert_int_equal(tile_pts[0].pos[0], LOCAL(2, 0));
    assert_int_equal(tile_pts[0].pos[1], LOCAL(3, 0));
    assert_int_equal(screen_stamp(1, 0), 0);
    assert_int_equal(screen_stamp(2, 0), STAMP(3, 3, 0));
    assert_int_equal(screen_pixel(1, 0), BLACK);
    assert_int_equal(screen_pixel(2, 0), colors[0][3][shade(LIFETIME - 3)]);
    assert_int_equal(screen_pixel(3, 0), colors[0][3][shade(LIFETIME - 3)]);
}

static void test_replot_after_collection_survives_expiry(void **state)
{
    (void)state;

    plot_screen(4, 4, 3);
    run_frame();

    /* The simulator thread restamps the pixel after the frame collected
       it, then the frame ages its older list entry past its lifetime. */
    sim_atomic_u32_put(&stamps[4 * xpixels + 4],
                   STAMP(LIFETIME, 3, 0));
    tile_age(0, LIFETIME);
    assert_int_equal(tile_pts[0].n, 0);
    assert_int_equal(screen_stamp(4, 4), STAMP(LIFETIME, 3, 0));
}

/* Exercise CAS when a stamp's high bit is set near the step-clock wrap. */
static void test_expired_high_bit_stamp_is_cleared(void **state)
{
    uint32_t now;

    (void)state;

    sim_atomic_u32_put(&now_step, STEP_MASK - 1);
    plot_screen(4, 4, 3);
    run_frame();

    now = (STEP_MASK - 1 + LIFETIME) & STEP_MASK;
    sim_atomic_u32_put(&now_step, now);
    tile_age(0, now);
    assert_int_equal(tile_pts[0].n, 0);
    assert_int_equal(screen_stamp(4, 4), 0);
}

static void test_full_tile_lists_every_pixel(void **state)
{
    (void)state;

    for (int y = 0; y < TILE_SIZE; y++)
        for (int x = 0; x < TILE_SIZE; x++)
            plot_screen(x, y, 1 + (x + y) % 4);
    run_frame();
    assert_int_equal(tile_pts[0].n, TILE_SIZE * TILE_SIZE);
    for (int y = 0; y < TILE_SIZE; y++)
        for (int x = 0; x < TILE_SIZE; x++)
            assert_int_equal(screen_pixel(x, y), colors[0][1 + (x + y) % 4][shade(0)]);
}

/* Check every painted pixel of tile 0 against what its stamp says. */
static void check_tile_against_stamps(uint32_t now)
{
    for (int y = 0; y < TILE_SIZE; y++) {
        for (int x = 0; x < TILE_SIZE; x++) {
            uint32_t s = screen_stamp(x, y);
            uint32_t expect = BLACK;

            if (s != 0) {
                uint32_t age = step_age(now, STAMP_STEP(s));

                assert_true(age < LIFETIME);
                expect = colors[STAMP_COLOR(s)][STAMP_LEVEL(s)][AGE_SHADE(age)];
            }
            assert_int_equal(screen_pixel(x, y), expect);
        }
    }
}

static void test_list_paints_what_the_stamps_say(void **state)
{
    (void)state;

    /* A third of the tile is replotted each step, with mixed levels, so
       the tile holds points of several ages. */
    for (int round = 0; round < 6; round++) {
        for (int i = 0; i < TILE_SIZE * TILE_SIZE; i++)
            if ((i + round) % 3 == 0)
                plot_screen(i % TILE_SIZE, i / TILE_SIZE, 1 + i % 4);
        display_age(VR17_STEP_US, 0);
    }
    run_frame();
    check_tile_against_stamps(sim_atomic_u32_get(&now_step));

    /* Later the oldest rounds have expired and the rest are older. */
    display_age((LIFETIME - 3) * VR17_STEP_US, 0);
    run_frame();
    check_tile_against_stamps(sim_atomic_u32_get(&now_step));
    assert_true(tile_pts[0].n > 0);
    assert_true(tile_pts[0].n < TILE_SIZE * TILE_SIZE);
}

static void test_dark_tile_releases_its_list(void **state)
{
    (void)state;

    plot_screen(5, 0, 3);
    run_frame();
    assert_non_null(tile_pts[0].pos);
    assert_non_null(tile_pts[0].stamp);

    display_age(LIFETIME * VR17_STEP_US, 0);
    run_frame();
    assert_int_equal(nactive, 0);
    assert_null(tile_pts[0].pos);
    assert_null(tile_pts[0].stamp);
    assert_int_equal(tile_pts[0].n, 0);

    /* The tile can be lit again. */
    plot_screen(6, 0, 3);
    run_frame();
    assert_int_equal(tile_pts[0].n, 1);
    assert_int_equal(tile_pts[0].pos[0], LOCAL(6, 0));
}

static void test_close_frees_the_lists_and_reinit_starts_empty(void **state)
{
    (void)state;

    plot_screen(5, 0, 3);
    run_frame();
    assert_non_null(tile_pts);

    display_close(device);
    assert_null(tile_pts);

    reset_fake();
    assert_int_equal(display_init(DIS_VR17, RES_FULL, &test_device), 1);
    assert_non_null(tile_pts);
    assert_int_equal(tile_pts[0].n, 0);
    assert_null(tile_pts[0].pos);
    plot_screen(5, 0, 3);
    run_frame();
    assert_int_equal(tile_pts[0].n, 1);
}

/* --- The point plotter ---------------------------------------------------- */

/* Close the display and open it again on a backend that can plot. */
static void reopen_plotting(enum display_type type)
{
    display_close(device);
    reset_fake();
    fake.can_plot = true;
    assert_int_equal(display_init(type, RES_FULL, &test_device), 1);
}

/* The one plot of the latest frame; fail unless there is exactly one. */
static const fake_call *only_plot(void)
{
    const fake_call *found = NULL;

    for (int i = 0; i < fake.ncalls; i++) {
        if (fake.calls[i].kind == CALL_PLOT) {
            assert_null(found);
            found = &fake.calls[i];
        }
    }
    assert_non_null(found);
    return found;
}

static void test_backend_that_plots_is_plotted_to(void **state)
{
    (void)state;
    reopen_plotting(DIS_VR17);

    plot_screen(40, 70, 3);
    run_frame();
    assert_int_equal(count_calls(CALL_DRAW), 0);
    const fake_call *plot = only_plot();
    assert_int_equal(plot->x, 32);
    assert_int_equal(plot->y, 64);
    assert_int_equal(plot->w, TILE_SIZE);
    assert_int_equal(plot->h, TILE_SIZE);
    assert_int_equal(plot->black, BLACK);
    assert_int_equal(plot->shift, TILE_SHIFT);
    assert_int_equal(plot->nruns, 1);
    assert_int_equal(plot->npoints, 1);
    assert_int_equal(fake.last_runs[0].pixel, colors[0][3][shade(0)]);
    assert_int_equal(fake.last_runs[0].n, 1);
    assert_int_equal(fake.last_pos[0], LOCAL(8, 6));
}

static void test_backend_that_cannot_plot_is_drawn_to(void **state)
{
    (void)state;

    plot_screen(40, 70, 3);
    run_frame();
    assert_int_equal(count_calls(CALL_PLOT), 0);
    assert_int_equal(count_calls(CALL_DRAW), 1);
}

static void test_plot_groups_points_by_color(void **state)
{
    (void)state;
    reopen_plotting(DIS_VR17);

    /* Alternating levels along a row: the plot gets one run per level,
       in the order each was first met, each in scan order. */
    plot_screen(1, 0, 3);
    plot_screen(2, 0, 5);
    plot_screen(3, 0, 3);
    plot_screen(4, 0, 5);
    plot_screen(5, 0, 3);
    run_frame();
    assert_int_equal(fake.last_nruns, 2);
    assert_int_equal(fake.last_runs[0].pixel, colors[0][3][shade(0)]);
    assert_int_equal(fake.last_runs[0].n, 3);
    assert_int_equal(fake.last_runs[1].pixel, colors[0][5][shade(0)]);
    assert_int_equal(fake.last_runs[1].n, 2);
    assert_int_equal(fake.last_pos[0], LOCAL(1, 0));
    assert_int_equal(fake.last_pos[1], LOCAL(3, 0));
    assert_int_equal(fake.last_pos[2], LOCAL(5, 0));
    assert_int_equal(fake.last_pos[3], LOCAL(2, 0));
    assert_int_equal(fake.last_pos[4], LOCAL(4, 0));
    assert_int_equal(screen_pixel(2, 0), colors[0][5][shade(0)]);
    assert_int_equal(screen_pixel(3, 0), colors[0][3][shade(0)]);
}

static void test_plot_separates_points_of_different_shades(void **state)
{
    (void)state;
    reopen_plotting(DIS_VR17);

    /* Ages 0 and 1 are both at full brightness and share a run; age 2 is
       one entry dimmer and gets its own. */
    plot_screen(1, 0, 3);
    display_age(VR17_STEP_US, 0);
    plot_screen(2, 0, 3);
    display_age(VR17_STEP_US, 0);
    plot_screen(3, 0, 3);
    run_frame();
    /* Points aged 2, 1 and 0 steps: the first has dimmed. */
    assert_int_equal(fake.last_nruns, 2);
    assert_int_equal(fake.last_runs[0].pixel, colors[0][3][shade(2)]);
    assert_int_equal(fake.last_runs[0].n, 1);
    assert_int_equal(fake.last_runs[1].pixel, colors[0][3][shade(1)]);
    assert_int_equal(fake.last_runs[1].n, 2);
}

static void test_plot_separates_the_two_beam_colors(void **state)
{
    (void)state;
    reopen_plotting(DIS_VR20);

    display_point(10, 10, 3, 0);
    display_point(11, 10, 3, 1);
    run_frame();
    assert_int_equal(fake.last_nruns, 2);
    assert_int_equal(fake.last_runs[0].pixel, colors[0][3][shade(0)]);
    assert_int_equal(fake.last_runs[1].pixel, colors[1][3][shade(0)]);
}

static void test_plot_of_a_full_tile_places_every_point_once(void **state)
{
    (void)state;
    reopen_plotting(DIS_VR17);

    for (int y = 0; y < TILE_SIZE; y++)
        for (int x = 0; x < TILE_SIZE; x++)
            plot_screen(x, y, 1 + (x + y) % 4);
    run_frame();
    assert_int_equal(fake.last_nruns, 4);
    assert_int_equal(fake.last_npoints, TILE_SIZE * TILE_SIZE);
    bool seen[TILE_SIZE * TILE_SIZE] = {false};
    for (int i = 0; i < fake.last_npoints; i++) {
        assert_false(seen[fake.last_pos[i]]);
        seen[fake.last_pos[i]] = true;
    }
    for (int y = 0; y < TILE_SIZE; y++)
        for (int x = 0; x < TILE_SIZE; x++)
            assert_int_equal(screen_pixel(x, y), colors[0][1 + (x + y) % 4][shade(0)]);
}

static void test_dark_tile_is_plotted_empty_to_erase_it(void **state)
{
    (void)state;
    reopen_plotting(DIS_VR17);

    plot_screen(5, 0, 3);
    run_frame();
    assert_int_equal(screen_pixel(5, 0), colors[0][3][shade(0)]);

    display_age(LIFETIME * VR17_STEP_US, 0);
    run_frame();
    assert_int_equal(only_plot()->nruns, 0);
    assert_int_equal(only_plot()->npoints, 0);
    assert_int_equal(screen_pixel(5, 0), BLACK);
    assert_int_equal(nactive, 0);
}

static void test_bucketing_leaves_its_scratch_counts_clear(void **state)
{
    (void)state;
    reopen_plotting(DIS_VR17);

    for (int i = 0; i < 40; i++)
        plot_screen(i % TILE_SIZE, i / TILE_SIZE, 1 + i % 5);
    run_frame();
    display_age(2 * VR17_STEP_US, 0);
    run_frame();
    for (size_t i = 0; i < sizeof(key_count) / sizeof(key_count[0]); i++)
        assert_int_equal(key_count[i], 0);
}

/* Plot the same scene on both kinds of backend: several tiles, mixed
   levels, ages and an edge tile, then a step with a replot. */
static void draw_scene(void)
{
    for (int round = 0; round < 4; round++) {
        for (int i = 0; i < 300; i++)
            display_point((i * 37) % 512, (i * 91 + round * 7) % 511, 1 + (i + round) % 5, 0);
        display_point(511, 0, 4, 0);
        display_point(0, 510, 2, 0);
        run_frame();
        display_age(VR17_STEP_US, 0);
    }
    run_frame();
}

static uint32_t *copy_frame(void)
{
    size_t n = (size_t)fake.init_x * fake.init_y;
    uint32_t *copy = malloc(n * sizeof(*copy));

    assert_non_null(copy);
    memcpy(copy, fake.frame, n * sizeof(*copy));
    return copy;
}

static void test_plotted_frame_matches_drawn_frame(void **state)
{
    (void)state;

    /* LINC: 512x511, so the bottom tile row and the right column are
       clipped. */
    reopen(DIS_LINC, RES_FULL);
    draw_scene();
    uint32_t *drawn = copy_frame();
    size_t n = (size_t)fake.init_x * fake.init_y;
    int draws = count_calls(CALL_DRAW);

    reopen_plotting(DIS_LINC);
    draw_scene();
    assert_int_equal(count_calls(CALL_DRAW), 0);
    assert_true(draws > 0);
    assert_memory_equal(fake.frame, drawn, n * sizeof(*drawn));
    free(drawn);
}

/* --- Two threads ---------------------------------------------------------- */

#define STRESS_STEPS 400

static sim_atomic_u8_t stress_done;
static sim_atomic_u32_t stress_frames;

/* The simulator side of the stress test: plot a moving pattern, so tiles
   keep going dark and lighting up, and step the clock. It runs until at
   least 50 frames have raced it. */
static THREAD_FUNC_DEFN(stress_plotter)
{
    (void)arg;
    for (int step = 0;
         step < STRESS_STEPS || sim_atomic_u32_get(&stress_frames) < 50;
         step++) {
        for (int i = 0; i < 2000; i++) {
            int x = (i * 37 + step * 11) % 1024;
            int y = (i * 53 + step * 7) % 1024;
            display_point(x, y, (i + step) % NLEVELS, 0);
        }
        display_age(VR17_STEP_US, 0);
    }
    sim_atomic_u8_put(&stress_done, 1);
    return THREAD_FUNC_RETURN(NULL);
}

/* Frames race the plotting; once both are quiet, one more frame must
   leave the painted frame exactly what the stamps say. */
static void test_frames_race_plotting_without_losing_points(void **state)
{
    sim_thread_t thread;

    (void)state;

    fake.quiet = true;
    sim_atomic_u8_init(&stress_done);
    sim_atomic_u32_init(&stress_frames);
    assert_int_equal(sim_thread_create(&thread, stress_plotter, NULL), 0);
    while (!sim_atomic_u8_get(&stress_done)) {
        fake.frame_fn(fake.frame_arg);
        (void)sim_atomic_u32_inc(&stress_frames);
    }
    sim_thread_join(thread, NULL);
    fake.frame_fn(fake.frame_arg);
    fake.quiet = false;

    uint32_t now = sim_atomic_u32_get(&now_step);
    int lit = 0;
    for (int y = 0; y < ypixels; y++) {
        for (int x = 0; x < xpixels; x++) {
            uint32_t s = sim_atomic_u32_get(
                &stamps[(size_t)y * xpixels + x]);
            uint32_t want = BLACK;

            if (s != 0 && step_age(now, STAMP_STEP(s)) < LIFETIME) {
                want = colors[0][STAMP_LEVEL(s)][shade((int)step_age(now, STAMP_STEP(s)))];
                lit++;
            }
            if (fake.frame[(size_t)y * xpixels + x] != NEVER_DRAWN || s != 0)
                assert_int_equal(fake.frame[(size_t)y * xpixels + x], want);
        }
    }
    assert_true(lit > 0);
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

    reopen(DIS_VR17, RES_HALF);

    /* Pen position is in scaled (window) pixels; radius 8 -> 4 pixels. */
    display_lp_radius(8);
    ws_lp_x = 50;
    ws_lp_y = 50;
    assert_int_equal(display_point(108, 100, 3, 0), 1);
    assert_int_equal(display_point(110, 100, 3, 0), 0);
    display_lp_radius(PEN_RADIUS);
}

/* --- Lines, polling, sync ------------------------------------------------ */

/* Assert that exactly the n points xy[] are lit. */
static void assert_lit_points(const int xy[][2], int n)
{
    for (int i = 0; i < n; i++)
        assert_int_not_equal(stamp_at(xy[i][0], xy[i][1]), 0);
    assert_int_equal(count_stamped(), n);
}

static void test_shallow_line_steps_in_x(void **state)
{
    (void)state;

    static const int expected[][2] = {{0, 0}, {1, 1}, {2, 1}, {3, 2}, {4, 2}};

    display_line(0, 0, 4, 2, 3);
    assert_lit_points(expected, 5);
}

static void test_steep_line_steps_in_y(void **state)
{
    (void)state;

    static const int expected[][2] = {{0, 0}, {0, 1}, {1, 2}, {1, 3}};

    display_line(0, 0, 1, 3, 3);
    assert_lit_points(expected, 4);
}

static void test_reversed_line_steps_backwards(void **state)
{
    (void)state;

    /* Not the forward line's mirror: the error term starts at the same
       half-step, so the y steps fall on different columns. */
    static const int expected[][2] = {{4, 2}, {3, 1}, {2, 1}, {1, 0}, {0, 0}};

    display_line(4, 2, 0, 0, 3);
    assert_lit_points(expected, 5);
}

static void test_zero_length_line_plots_one_point(void **state)
{
    (void)state;

    static const int expected[][2] = {{8, 9}};

    display_line(8, 9, 8, 9, 3);
    assert_lit_points(expected, 1);
}

static void test_line_off_the_display_plots_only_its_visible_part(void **state)
{
    (void)state;

    static const int expected[][2] = {{0, 5}, {1, 5}, {2, 5}, {3, 5}};

    /* Wholly off the display: nothing is plotted, and nothing is lit. */
    display_line(-9, 5, -2, 5, 3);
    display_line(1030, 0, 1030, 9, 3);
    assert_int_equal(count_stamped(), 0);
    assert_true(display_is_blank());

    /* One end off each edge in turn: only the pixels on the display. */
    display_line(-2, 5, 3, 5, 3);
    assert_lit_points(expected, 4);
    assert_false(display_is_blank());

    reopen(DIS_VR17, RES_FULL);
    display_line(1020, 1023, 1027, 1023, 3);  /* off the right */
    display_line(0, 1021, 0, 1026, 3);        /* off the top */
    display_line(9, -3, 9, 1, 3);             /* off the bottom */
    assert_int_equal(count_stamped(), 4 + 3 + 2);
    assert_int_not_equal(stamp_at(1023, 1023), 0);
    assert_int_not_equal(stamp_at(0, 1023), 0);
    assert_int_not_equal(stamp_at(9, 0), 0);
}

static void test_half_resolution_line_is_stepped_in_pixels(void **state)
{
    (void)state;

    /* The ends are scaled first, so the line is the full-resolution
       line from (1, 1) to (5, 3), and each pixel is plotted once: not
       brightened, as plotting each pixel twice used to do. */
    static const int expected[][2] = {{1, 1}, {2, 2}, {3, 2}, {4, 3}, {5, 3}};

    reopen(DIS_VR17, RES_HALF);
    display_line(2, 2, 10, 6, 3);
    assert_lit_points(expected, 5);
    for (int i = 0; i < 5; i++)
        assert_int_equal(stamp_at(expected[i][0], expected[i][1]), STAMP(0, 3, 0));
}

static void test_line_is_drawn_by_the_next_frame(void **state)
{
    (void)state;

    /* Across a tile boundary: both tiles are drawn. */
    display_line(30, 0, 33, 0, 5);
    assert_int_equal(run_frame(), 2);
    for (int x = 30; x <= 33; x++)
        assert_int_equal(pixel_at(x, 0), colors[0][5][shade(0)]);
    assert_int_equal(pixel_at(34, 0), BLACK);
    assert_int_equal(run_frame(), 0);
}

static void test_refreshed_line_brightens_and_settles(void **state)
{
    (void)state;

    /* Lines follow the same brighten rule as points: redrawn, a line
       goes one level up and stays there, so frames have nothing more
       to draw. */
    display_line(0, 0, 9, 0, 3);
    run_frame();
    display_line(0, 0, 9, 0, 3);
    assert_int_equal(STAMP_LEVEL(stamp_at(5, 0)), 4);
    assert_int_equal(run_frame(), 1);
    display_line(0, 0, 9, 0, 3);
    assert_int_equal(STAMP_LEVEL(stamp_at(5, 0)), 4);
    assert_int_equal(run_frame(), 0);

    /* A step later the redraw restamps it at the new step. */
    display_age(VR17_STEP_US, 0);
    display_line(0, 0, 9, 0, 3);
    assert_int_equal(stamp_at(9, 0), STAMP(1, 4, 0));
}

static void test_age_polls_once_per_call_that_steps(void **state)
{
    (void)state;

    /* Polling follows simulated time: once for each call that completes
       a step, however the time is split between calls. */
    clear_calls();
    for (int i = 0; i < 25; i++)
        display_age(DELAY_UNIT, 0);
    assert_int_equal(count_calls(CALL_POLL), 1);

    clear_calls();
    for (int i = 0; i < 50; i++)
        display_age(VR17_STEP_US, 0);
    assert_int_equal(count_calls(CALL_POLL), 50);

    clear_calls();
    display_age(10 * VR17_STEP_US, 0);
    assert_int_equal(count_calls(CALL_POLL), 1);
    assert_int_equal(fake.calls[0].poll_maxus, 0);
}

static void test_age_reports_change_only_while_lit(void **state)
{
    (void)state;

    assert_int_equal(display_age(VR17_STEP_US, 0), 0);
    display_point(1, 1, 3, 0);
    assert_int_equal(display_age(VR17_STEP_US / 2, 0), 0);
    assert_int_equal(display_age(VR17_STEP_US / 2, 0), 1);
    display_age((LIFETIME - 1) * VR17_STEP_US, 0);
    assert_true(display_is_blank());
    assert_int_equal(display_age(VR17_STEP_US, 0), 0);
}

static void test_sync_polls_and_beep_forwards(void **state)
{
    (void)state;

    clear_calls();
    display_sync();
    display_beep();
    display_reset();
    assert_int_equal(fake.ncalls, 2);
    assert_int_equal(fake.calls[0].kind, CALL_POLL);
    assert_int_equal(fake.calls[0].poll_maxus, 0);
    assert_int_equal(fake.calls[1].kind, CALL_BEEP);
}

static void test_close_stops_frames_before_shutdown(void **state)
{
    (void)state;

    display_point(1, 1, 3, 0);
    clear_calls();
    display_close(&other_device);
    assert_int_equal(fake.ncalls, 0);
    assert_true(initialized);

    display_close(&test_device);
    assert_int_equal(fake.ncalls, 2);
    assert_int_equal(fake.calls[0].kind, CALL_FRAME_FN);
    assert_false(fake.calls[0].fn_set);
    assert_int_equal(fake.calls[1].kind, CALL_SHUTDOWN);
    assert_false(initialized);
    assert_null(stamps);
    assert_null(fake.frame_fn);

    /* Closing again is a no-op. */
    display_close(&test_device);
    assert_int_equal(fake.ncalls, 2);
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
    assert_int_equal(count_calls(CALL_POLL), 1);
    assert_int_equal(fake.calls[0].poll_maxus, 0);

    /* Not enough simulated time for the next check (period 1125 us). */
    clear_calls();
    display_age(DELAY_UNIT, 1);
    assert_int_equal(count_calls(CALL_POLL), 0);

    /* 1250 us simulated in 250 us real: sleep (poll) the 1000 us excess.
       The earlier 250 us call counts toward the next check. (2250 us in
       all, short of a step, so there is no step poll.) */
    fake.elapsed_value = 250;
    clear_calls();
    display_age(1000, 1);
    assert_int_equal(count_calls(CALL_POLL), 1);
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
    assert_int_equal(STAMP_LEVEL(stamp_at(5, 5)), 3);
    display_close(NULL);
}

static void test_failed_frame_callback_fails_init(void **state)
{
    (void)state;

    reset_fake();
    fake.fail_frame_fn = true;
    assert_int_equal(display_init(DIS_VR17, RES_FULL, &test_device), 0);
    assert_false(initialized);
    /* The window that was opened is shut again, and nothing is left. */
    assert_int_equal(count_calls(CALL_INIT), 1);
    assert_int_equal(count_calls(CALL_SHUTDOWN), 1);
    assert_null(stamps);
    assert_null(tile_dirty);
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
        DISPLAY_TEST(test_init_installs_frame_callback),
        DISPLAY_TEST(test_init_derives_decay_timing_from_half_life),
        DISPLAY_TEST(test_init_builds_color_table_for_every_age_and_level),
        DISPLAY_TEST(test_color_table_dims_with_age_and_level),
        DISPLAY_TEST(test_reinit_same_type_succeeds_other_type_fails),
        DISPLAY_TEST(test_two_color_display_builds_second_table),
        DISPLAY_TEST(test_stamp_packs_step_level_and_color),
        DISPLAY_TEST(test_step_age_wraps_and_treats_future_stamps_as_new),
        DISPLAY_TEST(test_step_clock_advances_on_simulated_time),
        DISPLAY_TEST(test_shared_state_uses_atomic_wrappers),
        DISPLAY_TEST(test_step_clock_wraps_at_24_bits),
        DISPLAY_TEST(test_point_is_drawn_by_the_next_frame),
        DISPLAY_TEST(test_point_decays_one_step_per_step_clock),
        DISPLAY_TEST(test_age_below_one_step_accumulates),
        DISPLAY_TEST(test_points_age_together_on_the_step_clock),
        DISPLAY_TEST(test_one_age_call_can_pass_several_steps),
        DISPLAY_TEST(test_replot_restarts_decay_from_newest_age),
        DISPLAY_TEST(test_recent_replot_stays_brightened),
        DISPLAY_TEST(test_identical_replot_draws_nothing),
        DISPLAY_TEST(test_dim_replot_overwrites_bright_point),
        DISPLAY_TEST(test_points_off_screen_are_ignored),
        DISPLAY_TEST(test_corners_land_in_the_corner_tiles),
        DISPLAY_TEST(test_half_resolution_scales_coordinates),
        DISPLAY_TEST(test_quarter_resolution_divides_coordinates),
        DISPLAY_TEST(test_second_color_uses_second_table),
        DISPLAY_TEST(test_close_with_lit_points_then_reinit_starts_fresh),
        DISPLAY_TEST(test_only_tiles_with_changes_are_drawn),
        DISPLAY_TEST(test_dark_tiles_leave_the_active_list),
        DISPLAY_TEST(test_edge_tiles_are_clipped),
        DISPLAY_TEST(test_stopped_simulator_freezes_the_display),
        DISPLAY_TEST(test_repaint_redraws_every_tile),
        DISPLAY_TEST(test_frame_clears_stamps_of_dark_pixels_only),
        DISPLAY_TEST(test_frame_collects_a_tiles_lit_points),
        DISPLAY_TEST(test_list_positions_are_relative_to_their_tile),
        DISPLAY_TEST(test_step_tick_ages_the_list_without_rescanning),
        DISPLAY_TEST(test_expired_points_leave_the_list_and_clear_their_stamps),
        DISPLAY_TEST(test_replot_after_collection_survives_expiry),
        DISPLAY_TEST(test_expired_high_bit_stamp_is_cleared),
        DISPLAY_TEST(test_full_tile_lists_every_pixel),
        DISPLAY_TEST(test_list_paints_what_the_stamps_say),
        DISPLAY_TEST(test_dark_tile_releases_its_list),
        DISPLAY_TEST(test_close_frees_the_lists_and_reinit_starts_empty),
        DISPLAY_TEST(test_backend_that_plots_is_plotted_to),
        DISPLAY_TEST(test_backend_that_cannot_plot_is_drawn_to),
        DISPLAY_TEST(test_plot_groups_points_by_color),
        DISPLAY_TEST(test_plot_separates_points_of_different_shades),
        DISPLAY_TEST(test_plot_separates_the_two_beam_colors),
        DISPLAY_TEST(test_plot_of_a_full_tile_places_every_point_once),
        DISPLAY_TEST(test_dark_tile_is_plotted_empty_to_erase_it),
        DISPLAY_TEST(test_bucketing_leaves_its_scratch_counts_clear),
        DISPLAY_TEST(test_plotted_frame_matches_drawn_frame),
        DISPLAY_TEST(test_frames_race_plotting_without_losing_points),
        DISPLAY_TEST(test_light_pen_hits_within_radius),
        DISPLAY_TEST(test_light_pen_absent_never_hits),
        DISPLAY_TEST(test_light_pen_radius_is_scaled),
        DISPLAY_TEST(test_shallow_line_steps_in_x),
        DISPLAY_TEST(test_steep_line_steps_in_y),
        DISPLAY_TEST(test_reversed_line_steps_backwards),
        DISPLAY_TEST(test_zero_length_line_plots_one_point),
        DISPLAY_TEST(test_line_off_the_display_plots_only_its_visible_part),
        DISPLAY_TEST(test_half_resolution_line_is_stepped_in_pixels),
        DISPLAY_TEST(test_line_is_drawn_by_the_next_frame),
        DISPLAY_TEST(test_refreshed_line_brightens_and_settles),
        DISPLAY_TEST(test_age_polls_once_per_call_that_steps),
        DISPLAY_TEST(test_age_reports_change_only_while_lit),
        DISPLAY_TEST(test_sync_polls_and_beep_forwards),
        DISPLAY_TEST(test_close_stops_frames_before_shutdown),
        DISPLAY_TEST(test_slowdown_polls_and_sleeps_off_excess_time),
        DISPLAY_TEST(test_spacewar_keys_hold_switches_while_down),
        DISPLAY_TEST(test_test_switch_keys_toggle_on_key_up),
        cmocka_unit_test_teardown(test_first_use_initializes_default_type30, teardown_display),
        cmocka_unit_test(test_failed_frame_callback_fails_init),
        cmocka_unit_test(test_failed_init_disables_display_for_good),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
