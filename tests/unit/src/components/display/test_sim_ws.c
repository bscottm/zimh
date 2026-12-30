/* test_sim_ws.c: unit tests for the display library's sim_video backend */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * sim_ws.c sits between display.c and sim_video. These tests replace both
 * neighbours with fakes: sim_video calls are recorded and mouse and
 * keyboard events come from scripted queues, and the display.c entry
 * points record the keys they are given. sim_ws.c is included directly so
 * the tests can reach its static cursor and key helpers.
 *
 * The real sim_video is linked in too (SCP needs it), so the sim_video
 * names sim_ws.c uses are renamed to fakes for this file only.
 */

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#include "test_cmocka.h"

#define vid_beep fake_vid_beep
#define vid_close_window fake_vid_close_window
#define vid_draw_window fake_vid_draw_window
#define vid_is_gpu_frame_window fake_vid_is_gpu_frame_window
#define vid_map_rgb fake_vid_map_rgb
#define vid_open_window fake_vid_open_window
#define vid_plot_window fake_vid_plot_window
#define vid_poll_kb fake_vid_poll_kb
#define vid_poll_mouse fake_vid_poll_mouse
#define vid_refresh_window fake_vid_refresh_window
#define vid_set_cursor_window fake_vid_set_cursor_window
#define vid_set_cursor_position_window fake_vid_set_cursor_position_window
#define vid_set_frame_callback fake_vid_set_frame_callback
#define vid_take_target_lost fake_vid_take_target_lost

#include "sim_ws.c"

/* --- Fake sim_video and display.c ------------------------------------ */

#define MAX_EVENTS 64
#define MAX_PIXELS 64

static struct {
    t_stat open_status;
    t_stat frame_status;
    int opens, closes, draws, refreshes, beeps;
    VID_DISPLAY *window; /* the one handed out by vid_open_window() */
    DEVICE *open_dptr;
    const char *open_title;
    uint32_t open_w, open_h;
    int open_flags;
    int32_t draw_x, draw_y, draw_w, draw_h;
    uint32_t frame[MAX_PIXELS]; /* what was drawn, top row first */
    VID_FRAME_CALLBACK frame_cb;
    void *frame_arg;
    uint32_t frame_period;
    int frame_calls;
    bool wrong_window; /* a call named a window other than the open one */
    int cursors;
    uint32_t cursor_w, cursor_h, cursor_hot_x, cursor_hot_y;
    int positions;
    int32_t pos_x, pos_y;
    SIM_MOUSE_EVENT mice[MAX_EVENTS];
    int nmice, next_mouse;
    SIM_KEY_EVENT keys[MAX_EVENTS];
    int nkeys, next_key;
    int keydowns, keyups;
    int last_down, last_up;
    int hook_calls;
    int hook_result;
    bool gpu;                           /* what vid_is_gpu_frame_window() says */
    int plots;                          /* vid_plot_window() calls, and the latest one's arguments */
    int32_t plot_x, plot_y, plot_w, plot_h;
    uint32_t plot_black;
    int plot_shift, plot_nruns, plot_npos;
    VID_PLOT_RUN plot_runs[8];
    uint16_t plot_pos[16];
    bool target_lost;                   /* what vid_take_target_lost() reports, once */
    int repaints;                       /* display_repaint() calls */
    int repaints_before_frame;          /* repaints seen when draw_green() last ran */
} fake;

uchar_t display_last_char;
uchar_t display_lp_sw;
uchar_t display_tablet;

/* Note a call made on a window that is not the open one. */
static void check_window(VID_DISPLAY *vptr)
{
    if (vptr == NULL || vptr != fake.window)
        fake.wrong_window = true;
}

t_stat vid_open_window(VID_DISPLAY **vptr, DEVICE *dptr, const char *title, uint32_t width, uint32_t height,
                       int flags)
{
    fake.opens++;
    fake.open_dptr = dptr;
    fake.open_title = title;
    fake.open_w = width;
    fake.open_h = height;
    fake.open_flags = flags;
    assert_true(width * height <= MAX_PIXELS);
    for (int i = 0; i < MAX_PIXELS; i++)
        fake.frame[i] = 0; /* not yet drawn */
    if (fake.open_status != SCPE_OK) {
        *vptr = NULL;
        return fake.open_status;
    }
    /* The handle is opaque; sim_ws.c frees it after closing. */
    *vptr = fake.window = (VID_DISPLAY *)malloc(16);
    return SCPE_OK;
}

t_stat vid_close_window(VID_DISPLAY *vptr)
{
    check_window(vptr);
    fake.closes++;
    fake.frame_cb = NULL; /* closing a window drops its callback */
    fake.window = NULL;
    return SCPE_OK;
}

/* An easily decoded pixel: opaque, then 8 bits each of red, green, blue. */
uint32_t vid_map_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return 0xff000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

void vid_draw_window(VID_DISPLAY *vptr, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t *buf)
{
    check_window(vptr);
    fake.draws++;
    fake.draw_x = x;
    fake.draw_y = y;
    fake.draw_w = w;
    fake.draw_h = h;
    assert_true(x >= 0 && y >= 0 && x + w <= (int32_t)fake.open_w && y + h <= (int32_t)fake.open_h);
    for (int32_t row = 0; row < h; row++)
        memcpy(&fake.frame[(y + row) * fake.open_w + x], &buf[row * w], w * sizeof(*buf));
}

void vid_refresh_window(VID_DISPLAY *vptr)
{
    check_window(vptr);
    fake.refreshes++;
}

bool vid_is_gpu_frame_window(VID_DISPLAY *vptr)
{
    check_window(vptr);
    return fake.gpu;
}

void vid_plot_window(VID_DISPLAY *vptr, int32_t x, int32_t y, int32_t w, int32_t h, uint32_t black, int pos_shift,
                     int32_t nruns, const VID_PLOT_RUN *runs, const uint16_t *pos)
{
    int npos = 0;

    check_window(vptr);
    fake.plots++;
    fake.plot_x = x;
    fake.plot_y = y;
    fake.plot_w = w;
    fake.plot_h = h;
    fake.plot_black = black;
    fake.plot_shift = pos_shift;
    fake.plot_nruns = nruns;
    assert_true(nruns >= 0 && nruns <= 8);
    for (int r = 0; r < nruns; r++) {
        fake.plot_runs[r] = runs[r];
        npos += runs[r].n;
    }
    assert_true(npos <= 16);
    if (npos > 0)
        memcpy(fake.plot_pos, pos, (size_t)npos * sizeof(*pos));
    fake.plot_npos = npos;
}

bool vid_take_target_lost(VID_DISPLAY *vptr)
{
    bool lost = fake.target_lost;

    check_window(vptr);
    fake.target_lost = false;
    return lost;
}

void display_repaint(void)
{
    fake.repaints++;
}

t_stat vid_set_frame_callback(VID_DISPLAY *vptr, uint32_t period_ms, VID_FRAME_CALLBACK callback, void *arg)
{
    check_window(vptr);
    fake.frame_calls++;
    if (fake.frame_status != SCPE_OK)
        return fake.frame_status;
    fake.frame_cb = callback;
    fake.frame_arg = arg;
    fake.frame_period = period_ms;
    return SCPE_OK;
}

void vid_beep(void)
{
    fake.beeps++;
}

t_stat vid_set_cursor_window(VID_DISPLAY *vptr, bool visible, uint32_t width, uint32_t height, uint8_t *data,
                             uint8_t *mask, uint32_t hot_x, uint32_t hot_y)
{
    check_window(vptr);
    assert_true(visible);
    assert_non_null(data);
    assert_non_null(mask);
    fake.cursors++;
    fake.cursor_w = width;
    fake.cursor_h = height;
    fake.cursor_hot_x = hot_x;
    fake.cursor_hot_y = hot_y;
    return SCPE_OK;
}

void vid_set_cursor_position_window(VID_DISPLAY *vptr, int32_t x, int32_t y)
{
    check_window(vptr);
    fake.positions++;
    fake.pos_x = x;
    fake.pos_y = y;
}

t_stat vid_poll_mouse(SIM_MOUSE_EVENT *ev)
{
    if (fake.next_mouse == fake.nmice)
        return SCPE_EOF;
    *ev = fake.mice[fake.next_mouse++];
    return SCPE_OK;
}

t_stat vid_poll_kb(SIM_KEY_EVENT *ev)
{
    if (fake.next_key == fake.nkeys)
        return SCPE_EOF;
    *ev = fake.keys[fake.next_key++];
    return SCPE_OK;
}

void display_keydown(int k)
{
    fake.keydowns++;
    fake.last_down = k;
}

void display_keyup(int k)
{
    fake.keyups++;
    fake.last_up = k;
}

/* Queue a mouse event at window position (x, y). */
static void push_mouse(int32_t x, int32_t y, bool button)
{
    assert_true(fake.nmice < MAX_EVENTS);
    SIM_MOUSE_EVENT *ev = &fake.mice[fake.nmice++];
    memset(ev, 0, sizeof(*ev));
    ev->x_pos = x;
    ev->y_pos = y;
    ev->b1_state = button;
}

/* Queue a key event. */
static void push_key(uint32_t key, uint32_t state)
{
    assert_true(fake.nkeys < MAX_EVENTS);
    SIM_KEY_EVENT *ev = &fake.keys[fake.nkeys++];
    memset(ev, 0, sizeof(*ev));
    ev->key = key;
    ev->state = state;
}

/* Deliver one key event through ws_poll(). */
static void press(uint32_t key, uint32_t state)
{
    push_key(key, state);
    ws_poll(0);
}

/* A display.c keyboard hook that reports fake.hook_result. */
static int fake_hook(SIM_KEY_EVENT *kev)
{
    (void)kev;
    fake.hook_calls++;
    return fake.hook_result;
}

/* --- Fixtures --------------------------------------------------------- */

#define XP 4
#define YP 3
#define BLACK 0xff000000u
#define GREEN 0xff00ff00u

static DEVICE test_device;

static void set_gpu_request(const char *value);

static void reset_fake(void)
{
    memset(&fake, 0, sizeof(fake));
    set_gpu_request(NULL);
    fake.open_status = SCPE_OK;
    display_last_char = 0;
    display_lp_sw = 0;
    display_tablet = 0;
    ws_lp_x = ws_lp_y = -1;
    vid_display_kb_event_process = NULL;
}

static int setup_open(void **state)
{
    (void)state;
    reset_fake();
    assert_true(ws_init("VR17", XP, YP, &test_device));
    return 0;
}

static int teardown_open(void **state)
{
    (void)state;
    /* Release the modifier keys so key_to_ascii()'s state is clean. */
    push_key(SIM_KEY_SHIFT_L, SIM_KEYPRESS_UP);
    push_key(SIM_KEY_CTRL_L, SIM_KEYPRESS_UP);
    ws_poll(0);
    ws_poll(0);
    if (window)
        ws_shutdown();
    assert_false(fake.wrong_window);
    return 0;
}

/* A display.c frame function: draw a green pixel at window (1, 2). */
static int frames_run;

static void draw_green(void *arg)
{
    static const uint32_t green = GREEN;

    frames_run++;
    fake.repaints_before_frame = fake.repaints;
    assert_ptr_equal(arg, &frames_run);
    ws_draw(1, 2, 1, 1, &green);
}

/* --- Opening and closing ---------------------------------------------- */

static void test_init_opens_a_window_of_the_display_size(void **state)
{
    (void)state;

    assert_int_equal(fake.opens, 1);
    assert_ptr_equal(fake.open_dptr, &test_device);
    assert_string_equal(fake.open_title, "VR17");
    assert_int_equal(fake.open_w, XP);
    assert_int_equal(fake.open_h, YP);
    assert_int_equal(fake.open_flags, 0);
    /* The arrow cursor, hot spot at its tip. */
    assert_int_equal(fake.cursors, 1);
    assert_int_equal(fake.cursor_w, 16);
    assert_int_equal(fake.cursor_h, 16);
    assert_int_equal(fake.cursor_hot_x, 0);
    assert_int_equal(fake.cursor_hot_y, 0);
}

static void test_new_window_is_cleared_and_shown(void **state)
{
    (void)state;

    /* Every pixel is painted black, and the result presented. */
    for (int i = 0; i < XP * YP; i++)
        assert_int_equal(fake.frame[i], BLACK);
    assert_int_equal(fake.refreshes, 1);
    assert_int_equal(fake.draw_w, XP); /* the last row */
    assert_int_equal(fake.draw_y, YP - 1);
}

static void test_failed_open_leaves_backend_closed(void **state)
{
    (void)state;

    ws_shutdown();
    reset_fake();
    fake.open_status = SCPE_IOERR;
    assert_false(ws_init("VR17", XP, YP, &test_device));
    assert_null(window);
    assert_int_equal(fake.cursors, 0);
    assert_int_equal(fake.draws, 0);

    /* Drawing on a closed backend, or asking it for frames, does nothing. */
    ws_draw(0, 0, 1, 1, &(uint32_t){GREEN});
    assert_int_equal(fake.draws, 0);
    assert_false(ws_set_frame_callback(10, draw_green, &frames_run));
    assert_true(ws_set_frame_callback(10, NULL, NULL));
    assert_int_equal(fake.frame_calls, 0);
}

static void test_shutdown_closes_the_window(void **state)
{
    (void)state;

    ws_shutdown();
    assert_int_equal(fake.closes, 1);
    assert_null(window);
    ws_draw(0, 0, 1, 1, &(uint32_t){GREEN});
    assert_int_equal(fake.draws, YP); /* only the rows that cleared it */
}

static void test_reopen_takes_the_new_size(void **state)
{
    (void)state;

    ws_shutdown();
    assert_true(ws_init("Type 30", 2, 2, NULL));
    assert_null(fake.open_dptr);
    assert_int_equal(fake.draw_w, 2);
    assert_int_equal(fake.draw_y, 1);
}

/* --- Colors, drawing and frames --------------------------------------- */

static void test_color_takes_high_byte_of_each_component(void **state)
{
    (void)state;

    assert_int_equal(ws_color_rgb(0xffff, 0x80ff, 0x00ff), 0xffff8000u);
    assert_int_equal(ws_color_rgb(0, 0, 0), BLACK);
}

static void test_draw_paints_window_coordinates(void **state)
{
    (void)state;

    /* A 2x2 block at the top right, rows top to bottom; no y flip here. */
    static const uint32_t block[] = {GREEN, 0xff0000ffu, 0xffff0000u, GREEN};

    ws_draw(XP - 2, 0, 2, 2, block);
    assert_int_equal(fake.frame[XP - 2], GREEN);
    assert_int_equal(fake.frame[XP - 1], 0xff0000ffu);
    assert_int_equal(fake.frame[XP + XP - 2], 0xffff0000u);
    assert_int_equal(fake.frame[XP + XP - 1], GREEN);
    assert_int_equal(fake.frame[2 * XP], BLACK);
}

/* Set or clear (NULL) the environment variable that asks for a GPU frame. */
static void set_gpu_request(const char *value)
{
#if defined(_WIN32)
    _putenv_s("ZIMH_DISPLAY_GPU", value ? value : "");
#else
    if (value)
        setenv("ZIMH_DISPLAY_GPU", value, 1);
    else
        unsetenv("ZIMH_DISPLAY_GPU");
#endif
}

/* Close the window and open it again, so ws_init() reads the request. */
static void reopen_window(void)
{
    ws_shutdown();
    assert_true(ws_init("VR17", XP, YP, &test_device));
}

static void test_a_gpu_frame_is_asked_for_only_when_requested(void **state)
{
    (void)state;

    assert_int_equal(fake.open_flags, 0);   /* setup opened it with no request */

    set_gpu_request("1");
    reopen_window();
    assert_int_equal(fake.open_flags, SIM_VID_GPU_FRAME);

    set_gpu_request("0");
    reopen_window();
    assert_int_equal(fake.open_flags, 0);

    set_gpu_request("");
    reopen_window();
    assert_int_equal(fake.open_flags, 0);

    set_gpu_request(NULL);
    reopen_window();
    assert_int_equal(fake.open_flags, 0);
}

static void test_plotting_is_offered_only_on_a_gpu_frame(void **state)
{
    (void)state;

    /* The video layer gave a frame buffer: tiles are sent as pixels. */
    fake.gpu = false;
    assert_false(ws_can_plot());

    fake.gpu = true;
    assert_true(ws_can_plot());

    ws_shutdown();
    assert_false(ws_can_plot());
}

static void test_plot_hands_the_tile_and_its_runs_to_the_video_layer(void **state)
{
    (void)state;

    static const struct ws_run runs[] = {{GREEN, 2}, {0xffff0000u, 1}};
    /* Positions are (row << 2) | column. */
    static const uint16_t pos[] = {(0 << 2) | 0, (1 << 2) | 2, (0 << 2) | 1};
    struct ws_tile_plot plot = {.x = XP - 3, .y = 1, .w = 3, .h = 2, .black = BLACK, .pos_shift = 2,
                                .nruns = 2, .runs = runs, .pos = pos};

    ws_plot(&plot);

    assert_int_equal(fake.plots, 1);
    assert_int_equal(fake.plot_x, XP - 3);
    assert_int_equal(fake.plot_y, 1);
    assert_int_equal(fake.plot_w, 3);
    assert_int_equal(fake.plot_h, 2);
    assert_int_equal(fake.plot_black, BLACK);
    assert_int_equal(fake.plot_shift, 2);
    assert_int_equal(fake.plot_nruns, 2);
    assert_int_equal(fake.plot_runs[0].pixel, GREEN);
    assert_int_equal(fake.plot_runs[0].n, 2);
    assert_int_equal(fake.plot_runs[1].pixel, 0xffff0000u);
    assert_int_equal(fake.plot_runs[1].n, 1);
    assert_int_equal(fake.plot_npos, 3);
    assert_memory_equal(fake.plot_pos, pos, sizeof(pos));
}

static void test_plot_without_runs_still_reaches_the_video_layer(void **state)
{
    (void)state;

    /* A tile with nothing lit is cleared by a plot of no runs. */
    struct ws_tile_plot plot = {.x = 1, .y = 2, .w = 2, .h = 1, .black = BLACK, .pos_shift = 1,
                                .nruns = 0, .runs = NULL, .pos = NULL};

    ws_plot(&plot);
    assert_int_equal(fake.plots, 1);
    assert_int_equal(fake.plot_nruns, 0);
    assert_int_equal(fake.plot_npos, 0);
}

static void test_plot_without_a_window_is_ignored(void **state)
{
    (void)state;

    struct ws_tile_plot plot = {.x = 0, .y = 0, .w = 1, .h = 1, .black = BLACK, .pos_shift = 0};

    ws_shutdown();
    ws_plot(&plot);
    assert_int_equal(fake.plots, 0);
}

static void test_a_lost_target_repaints_before_the_frame_runs(void **state)
{
    (void)state;

    frames_run = 0;
    assert_true(ws_set_frame_callback(10, draw_green, &frames_run));

    fake.frame_cb(fake.window, fake.frame_arg);
    assert_int_equal(frames_run, 1);
    assert_int_equal(fake.repaints, 0);

    /* The video layer reports a lost target once; display.c is told to
       repaint every tile before it draws this frame. */
    fake.target_lost = true;
    fake.frame_cb(fake.window, fake.frame_arg);
    assert_int_equal(frames_run, 2);
    assert_int_equal(fake.repaints, 1);
    assert_int_equal(fake.repaints_before_frame, 1);

    fake.frame_cb(fake.window, fake.frame_arg);
    assert_int_equal(fake.repaints, 1);
}

static void test_frame_callback_runs_the_display_function(void **state)
{
    (void)state;

    frames_run = 0;
    assert_true(ws_set_frame_callback(10, draw_green, &frames_run));
    assert_int_equal(fake.frame_period, 10);
    assert_non_null(fake.frame_cb);

    /* What sim_video's SDL thread does each period. */
    fake.frame_cb(fake.window, fake.frame_arg);
    assert_int_equal(frames_run, 1);
    assert_int_equal(fake.frame[2 * XP + 1], GREEN);

    /* Removing it reaches sim_video before the function is forgotten. */
    assert_true(ws_set_frame_callback(10, NULL, NULL));
    assert_null(fake.frame_cb);
    assert_null(frame_fn);
}

static void test_frame_callback_failure_is_reported(void **state)
{
    (void)state;

    fake.frame_status = SCPE_ARG;
    assert_false(ws_set_frame_callback(10, draw_green, &frames_run));
    assert_null(frame_fn);
}

static void test_shutdown_forgets_the_frame_function(void **state)
{
    (void)state;

    assert_true(ws_set_frame_callback(10, draw_green, &frames_run));
    ws_shutdown();
    assert_null(fake.frame_cb);
    assert_null(frame_fn);
}

static void test_beep_forwards(void **state)
{
    (void)state;

    ws_beep();
    assert_int_equal(fake.beeps, 1);
}

/* --- Light pen ---------------------------------------------------------- */

static void test_poll_without_input_changes_nothing(void **state)
{
    (void)state;

    ws_poll(0);
    assert_int_equal(ws_lp_x, -1);
    assert_int_equal(ws_lp_y, -1);
    assert_int_equal(fake.positions, 0);
    assert_int_equal(fake.keydowns + fake.keyups, 0);
}

static void test_button_down_aims_light_pen_in_display_coordinates(void **state)
{
    (void)state;

    fake.cursors = 0;
    push_mouse(1, 0, true);
    ws_poll(0);
    assert_int_equal(display_lp_sw, 1);
    assert_int_equal(ws_lp_x, 1);
    assert_int_equal(ws_lp_y, YP - 1); /* window top row is display top */
    assert_int_equal(fake.positions, 1);
    assert_int_equal(fake.pos_x, 1);
    assert_int_equal(fake.pos_y, 0);
    /* The cross cursor, hot spot at its centre. */
    assert_int_equal(fake.cursors, 1);
    assert_int_equal(fake.cursor_hot_x, 7);
    assert_int_equal(fake.cursor_hot_y, 7);

    /* Moving with the button held keeps the cross. */
    push_mouse(2, 1, true);
    ws_poll(0);
    assert_int_equal(ws_lp_x, 2);
    assert_int_equal(ws_lp_y, YP - 2);
    assert_int_equal(fake.cursors, 1);
}

static void test_button_up_hides_light_pen(void **state)
{
    (void)state;

    push_mouse(1, 1, true);
    ws_poll(0);
    fake.cursors = 0;
    push_mouse(1, 1, false);
    ws_poll(0);
    assert_int_equal(display_lp_sw, 0);
    assert_int_equal(ws_lp_x, -1);
    assert_int_equal(ws_lp_y, -1);
    assert_int_equal(fake.cursors, 1);
    assert_int_equal(fake.cursor_hot_x, 0); /* back to the arrow */

    /* Moving with the button up keeps the arrow. */
    push_mouse(2, 2, false);
    ws_poll(0);
    assert_int_equal(fake.cursors, 1);
    assert_int_equal(fake.positions, 3);
}

static void test_tablet_mode_keeps_the_cursor(void **state)
{
    (void)state;

    display_tablet = 1;
    fake.cursors = 0;
    push_mouse(1, 1, true);
    push_mouse(1, 1, false);
    ws_poll(0);
    assert_int_equal(ws_lp_x, 1);
    ws_poll(0);
    assert_int_equal(ws_lp_x, -1);
    assert_int_equal(fake.cursors, 0);
}

/* --- Keyboard ------------------------------------------------------------ */

static void test_key_states_reach_display_switches(void **state)
{
    (void)state;

    press(SIM_KEY_A, SIM_KEYPRESS_DOWN);
    assert_int_equal(fake.last_down, 'a');
    press(SIM_KEY_A, SIM_KEYPRESS_REPEAT);
    assert_int_equal(fake.keydowns, 2);
    press(SIM_KEY_A, SIM_KEYPRESS_UP);
    assert_int_equal(fake.keyups, 1);
    assert_int_equal(fake.last_up, 'a');
}

static void test_keys_map_to_switch_characters(void **state)
{
    (void)state;

    static const struct {
        uint32_t key;
        int ch;
    } map[] = {
        {SIM_KEY_0, '0'},
        {SIM_KEY_9, '9'},
        {SIM_KEY_Z, 'z'},
        {SIM_KEY_BACKQUOTE, '`'},
        {SIM_KEY_MINUS, '-'},
        {SIM_KEY_EQUALS, '='},
        {SIM_KEY_LEFT_BRACKET, '['},
        {SIM_KEY_RIGHT_BRACKET, ']'},
        {SIM_KEY_SEMICOLON, ';'},
        {SIM_KEY_SINGLE_QUOTE, '\''},
        {SIM_KEY_BACKSLASH, '\\'},
        {SIM_KEY_LEFT_BACKSLASH, '\\'},
        {SIM_KEY_COMMA, ','},
        {SIM_KEY_PERIOD, '.'},
        {SIM_KEY_SLASH, '/'},
        {SIM_KEY_BACKSPACE, '\b'},
        {SIM_KEY_TAB, '\t'},
        {SIM_KEY_ENTER, '\r'},
        {SIM_KEY_SPACE, ' '},
        /* Keys without a character pass through as key codes. */
        {SIM_KEY_F1, SIM_KEY_F1},
        {SIM_KEY_ESC, SIM_KEY_ESC},
    };

    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++)
        assert_int_equal(map_key((int)map[i].key), map[i].ch);
}

static void test_letters_and_digits_set_last_char(void **state)
{
    (void)state;

    press(SIM_KEY_Q, SIM_KEYPRESS_DOWN);
    assert_int_equal(display_last_char, 'q');
    press(SIM_KEY_7, SIM_KEYPRESS_DOWN);
    assert_int_equal(display_last_char, '7');

    press(SIM_KEY_SHIFT_R, SIM_KEYPRESS_DOWN);
    press(SIM_KEY_Q, SIM_KEYPRESS_DOWN);
    assert_int_equal(display_last_char, 'Q');
    press(SIM_KEY_7, SIM_KEYPRESS_DOWN); /* digits ignore shift */
    assert_int_equal(display_last_char, '7');
    press(SIM_KEY_SHIFT_R, SIM_KEYPRESS_UP);

    press(SIM_KEY_CTRL_R, SIM_KEYPRESS_DOWN);
    press(SIM_KEY_C, SIM_KEYPRESS_DOWN);
    assert_int_equal(display_last_char, 3);
    press(SIM_KEY_CTRL_R, SIM_KEYPRESS_UP);

    press(SIM_KEY_C, SIM_KEYPRESS_DOWN);
    assert_int_equal(display_last_char, 'c');
}

static void test_key_up_leaves_last_char(void **state)
{
    (void)state;

    press(SIM_KEY_Q, SIM_KEYPRESS_DOWN);
    press(SIM_KEY_W, SIM_KEYPRESS_UP);
    press(SIM_KEY_SLASH, SIM_KEYPRESS_UP);
    press(SIM_KEY_3, SIM_KEYPRESS_UP);
    assert_int_equal(display_last_char, 'q');
}

static void test_special_keys_set_last_char(void **state)
{
    (void)state;

    // clang-format off
    static const struct {
        uint32_t key;
        char lc, uc;
    } map[] = {
        {SIM_KEY_BACKQUOTE, '`', '~'},
        {SIM_KEY_MINUS, '-', '_'},
        {SIM_KEY_EQUALS, '=', '+'},
        {SIM_KEY_LEFT_BRACKET, '[', '{'},
        {SIM_KEY_RIGHT_BRACKET, ']', '}'},
        {SIM_KEY_SEMICOLON, ';', ':'},
        {SIM_KEY_SINGLE_QUOTE, '\'', '"'},
        {SIM_KEY_BACKSLASH, '\\', '|'},
        {SIM_KEY_LEFT_BACKSLASH, '\\', '|'},
        {SIM_KEY_COMMA, ',', '<'},
        {SIM_KEY_PERIOD, '.', '>'},
        {SIM_KEY_SLASH, '/', '?'},
        {SIM_KEY_ESC, '\033', '\033'},
        {SIM_KEY_BACKSPACE, '\177', '\177'},
        {SIM_KEY_TAB, '\t', '\t'},
        {SIM_KEY_ENTER, '\r', '\r'},
        {SIM_KEY_SPACE, ' ', ' '},
    };
    // clang-format on

    for (size_t i = 0; i < sizeof(map) / sizeof(map[0]); i++) {
        display_last_char = 0;
        fake.nkeys = fake.next_key = 0;
        press(map[i].key, SIM_KEYPRESS_DOWN);
        assert_int_equal(display_last_char, (uchar_t)map[i].lc);
        fake.nkeys = fake.next_key = 0;
        press(SIM_KEY_SHIFT_L, SIM_KEYPRESS_DOWN);
        press(map[i].key, SIM_KEYPRESS_DOWN);
        assert_int_equal(display_last_char, (uchar_t)map[i].uc);
        press(SIM_KEY_SHIFT_L, SIM_KEYPRESS_UP);
    }
}

static void test_keyboard_hook_can_claim_keys(void **state)
{
    (void)state;

    vid_display_kb_event_process = fake_hook;
    fake.hook_result = 0;
    press(SIM_KEY_A, SIM_KEYPRESS_DOWN);
    assert_int_equal(fake.hook_calls, 1);
    assert_int_equal(fake.keydowns, 0);
    assert_int_equal(display_last_char, 0);

    /* A hook that declines the key lets the display have it. */
    fake.hook_result = 1;
    press(SIM_KEY_A, SIM_KEYPRESS_DOWN);
    assert_int_equal(fake.hook_calls, 2);
    assert_int_equal(fake.keydowns, 1);
    assert_int_equal(display_last_char, 'a');
    vid_display_kb_event_process = NULL;
}

/* --- Cursors and timing -------------------------------------------------- */

static void test_cursor_images_decode_to_bits(void **state)
{
    (void)state;

    CURSOR *c = ws_create_cursor(arrow);
    assert_non_null(c);
    /* Row 0 "X    ...": black tip pixel. */
    assert_int_equal(c->data[0], 0x80);
    assert_int_equal(c->mask[0], 0x80);
    /* Row 2 "X.X  ...": black, white, black. */
    assert_int_equal(c->data[4], 0xa0);
    assert_int_equal(c->mask[4], 0xe0);
    ws_free_cursor(c);
    ws_free_cursor(NULL);
}

static void test_bad_cursor_images_are_refused(void **state)
{
    (void)state;

    static const char *no_header[] = {"16"};
    static const char *odd_width[] = {"12 1 3 1", "X c #000000", ". c #ffffff", "  c None", "X.X.X.X.X.X."};
    static const char *two_colors[] = {"8 1 2 1", "X c #000000", ". c #ffffff", "X......."};
    static const char *bad_pixel[] = {"8 1 3 1", "X c #000000", ". c #ffffff", "  c None", "X..?...."};

    assert_null(ws_create_cursor(no_header));
    assert_null(ws_create_cursor(odd_width));
    assert_null(ws_create_cursor(two_colors));
    assert_null(ws_create_cursor(bad_pixel));
}

static void test_elapsed_reports_microseconds_between_calls(void **state)
{
    (void)state;

    /* The first reading has nothing to compare with: "infinite". */
    assert_int_equal(os_elapsed(), ~0UL);
    unsigned long us = os_elapsed();
    assert_int_equal(us % 1000, 0);
    assert_true(us < 10000000UL);
}

static void test_poll_sleeps_for_long_waits(void **state)
{
    (void)state;

    uint32_t start = sim_os_msec();
    ws_poll(20000);
    assert_true(sim_os_msec() - start >= 15);
}

#define OPEN_TEST(fn) cmocka_unit_test_setup_teardown(fn, setup_open, teardown_open)

int main(void)
{
    const struct CMUnitTest tests[] = {
        /* Runs first: os_elapsed() has never been called. */
        cmocka_unit_test(test_elapsed_reports_microseconds_between_calls),
        OPEN_TEST(test_init_opens_a_window_of_the_display_size),
        OPEN_TEST(test_new_window_is_cleared_and_shown),
        OPEN_TEST(test_failed_open_leaves_backend_closed),
        OPEN_TEST(test_shutdown_closes_the_window),
        OPEN_TEST(test_reopen_takes_the_new_size),
        OPEN_TEST(test_color_takes_high_byte_of_each_component),
        OPEN_TEST(test_draw_paints_window_coordinates),
        OPEN_TEST(test_a_gpu_frame_is_asked_for_only_when_requested),
        OPEN_TEST(test_plotting_is_offered_only_on_a_gpu_frame),
        OPEN_TEST(test_plot_hands_the_tile_and_its_runs_to_the_video_layer),
        OPEN_TEST(test_plot_without_runs_still_reaches_the_video_layer),
        OPEN_TEST(test_plot_without_a_window_is_ignored),
        OPEN_TEST(test_a_lost_target_repaints_before_the_frame_runs),
        OPEN_TEST(test_frame_callback_runs_the_display_function),
        OPEN_TEST(test_frame_callback_failure_is_reported),
        OPEN_TEST(test_shutdown_forgets_the_frame_function),
        OPEN_TEST(test_beep_forwards),
        OPEN_TEST(test_poll_without_input_changes_nothing),
        OPEN_TEST(test_button_down_aims_light_pen_in_display_coordinates),
        OPEN_TEST(test_button_up_hides_light_pen),
        OPEN_TEST(test_tablet_mode_keeps_the_cursor),
        OPEN_TEST(test_key_states_reach_display_switches),
        OPEN_TEST(test_keys_map_to_switch_characters),
        OPEN_TEST(test_letters_and_digits_set_last_char),
        OPEN_TEST(test_key_up_leaves_last_char),
        OPEN_TEST(test_special_keys_set_last_char),
        OPEN_TEST(test_keyboard_hook_can_claim_keys),
        OPEN_TEST(test_cursor_images_decode_to_bits),
        OPEN_TEST(test_bad_cursor_images_are_refused),
        OPEN_TEST(test_poll_sleeps_for_long_waits),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
