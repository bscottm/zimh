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
#include <string.h>

#include "test_cmocka.h"

#define vid_beep fake_vid_beep
#define vid_close fake_vid_close
#define vid_draw fake_vid_draw
#define vid_map_rgb fake_vid_map_rgb
#define vid_open fake_vid_open
#define vid_poll_kb fake_vid_poll_kb
#define vid_poll_mouse fake_vid_poll_mouse
#define vid_refresh fake_vid_refresh
#define vid_set_cursor fake_vid_set_cursor
#define vid_set_cursor_position fake_vid_set_cursor_position

#include "sim_ws.c"

/* --- Fake sim_video and display.c ------------------------------------ */

#define MAX_EVENTS 64

static struct {
    t_stat open_status;
    int opens, closes, draws, refreshes, beeps;
    DEVICE *open_dptr;
    const char *open_title;
    uint32_t open_w, open_h;
    int open_flags;
    int32_t draw_x, draw_y, draw_w, draw_h;
    uint32_t *draw_buf;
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
} fake;

uchar_t display_last_char;
uchar_t display_lp_sw;
uchar_t display_tablet;

t_stat vid_open(DEVICE *dptr, const char *title, uint32_t width, uint32_t height, int flags)
{
    fake.opens++;
    fake.open_dptr = dptr;
    fake.open_title = title;
    fake.open_w = width;
    fake.open_h = height;
    fake.open_flags = flags;
    return fake.open_status;
}

t_stat vid_close(void)
{
    fake.closes++;
    return SCPE_OK;
}

/* An easily decoded pixel: opaque, then 8 bits each of red, green, blue. */
uint32_t vid_map_rgb(uint8_t r, uint8_t g, uint8_t b)
{
    return 0xff000000u | ((uint32_t)r << 16) | ((uint32_t)g << 8) | b;
}

void vid_draw(int32_t x, int32_t y, int32_t w, int32_t h, uint32_t *buf)
{
    fake.draws++;
    fake.draw_x = x;
    fake.draw_y = y;
    fake.draw_w = w;
    fake.draw_h = h;
    fake.draw_buf = buf;
}

void vid_refresh(void)
{
    fake.refreshes++;
}

void vid_beep(void)
{
    fake.beeps++;
}

t_stat vid_set_cursor(bool visible, uint32_t width, uint32_t height, uint8_t *data, uint8_t *mask,
                      uint32_t hot_x, uint32_t hot_y)
{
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

void vid_set_cursor_position(int32_t x, int32_t y)
{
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

static void reset_fake(void)
{
    memset(&fake, 0, sizeof(fake));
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
    if (surface)
        ws_shutdown();
    return 0;
}

/* Present the frame and return the buffer handed to vid_draw(). */
static const uint32_t *synced_frame(void)
{
    fake.draws = 0;
    ws_sync();
    assert_int_equal(fake.draws, 1);
    return fake.draw_buf;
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

static void test_new_frame_is_black(void **state)
{
    (void)state;

    const uint32_t *frame = synced_frame();
    assert_int_equal(fake.draw_x, 0);
    assert_int_equal(fake.draw_y, 0);
    assert_int_equal(fake.draw_w, XP);
    assert_int_equal(fake.draw_h, YP);
    assert_int_equal(fake.refreshes, 1);
    for (int i = 0; i < XP * YP; i++)
        assert_int_equal(frame[i], BLACK);
}

static void test_failed_open_leaves_backend_closed(void **state)
{
    (void)state;

    ws_shutdown();
    reset_fake();
    fake.open_status = SCPE_IOERR;
    assert_false(ws_init("VR17", XP, YP, &test_device));
    assert_int_equal(fake.cursors, 0);

    /* Painting and syncing a closed backend are harmless no-ops. */
    ws_display_point(0, 0, GREEN);
    ws_sync();
    assert_int_equal(fake.draws, 0);
    assert_int_equal(fake.refreshes, 0);
}

static void test_shutdown_closes_window_and_frees_frame(void **state)
{
    (void)state;

    ws_shutdown();
    assert_int_equal(fake.closes, 1);
    assert_null(surface);
    ws_sync();
    assert_int_equal(fake.draws, 0);
}

static void test_reopen_takes_the_new_size(void **state)
{
    (void)state;

    ws_shutdown();
    assert_true(ws_init("Type 30", 2, 2, NULL));
    assert_null(fake.open_dptr);
    synced_frame();
    assert_int_equal(fake.draw_w, 2);
    assert_int_equal(fake.draw_h, 2);
}

/* --- Colors and points ------------------------------------------------- */

static void test_color_takes_high_byte_of_each_component(void **state)
{
    (void)state;

    assert_int_equal(ws_color_rgb(0xffff, 0x80ff, 0x00ff), 0xffff8000u);
    assert_int_equal(ws_color_rgb(0, 0, 0), BLACK);
}

static void test_point_origin_is_lower_left(void **state)
{
    (void)state;

    ws_display_point(1, 0, GREEN);
    ws_display_point(0, YP - 1, 0xff0000ffu);
    const uint32_t *frame = synced_frame();
    assert_int_equal(frame[(YP - 1) * XP + 1], GREEN);
    assert_int_equal(frame[0], 0xff0000ffu);
}

static void test_points_off_the_frame_are_dropped(void **state)
{
    (void)state;

    ws_display_point(-1, 0, GREEN);
    ws_display_point(XP, 0, GREEN);
    ws_display_point(0, -1, GREEN);
    ws_display_point(0, YP, GREEN);
    ws_display_point(XP, YP, GREEN);
    const uint32_t *frame = synced_frame();
    for (int i = 0; i < XP * YP; i++)
        assert_int_equal(frame[i], BLACK);
}

static void test_point_corners_land_in_the_frame(void **state)
{
    (void)state;

    ws_display_point(0, 0, GREEN);
    ws_display_point(XP - 1, YP - 1, GREEN);
    const uint32_t *frame = synced_frame();
    assert_int_equal(frame[(YP - 1) * XP], GREEN);
    assert_int_equal(frame[XP - 1], GREEN);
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
        OPEN_TEST(test_new_frame_is_black),
        OPEN_TEST(test_failed_open_leaves_backend_closed),
        OPEN_TEST(test_shutdown_closes_window_and_frees_frame),
        OPEN_TEST(test_reopen_takes_the_new_size),
        OPEN_TEST(test_color_takes_high_byte_of_each_component),
        OPEN_TEST(test_point_origin_is_lower_left),
        OPEN_TEST(test_points_off_the_frame_are_dropped),
        OPEN_TEST(test_point_corners_land_in_the_frame),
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
