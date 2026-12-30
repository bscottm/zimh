/*
 * simh sim_video support for XY display simulator
 * Mark Pizzolato <mark@infocomm.com>
 * January 2016
 * Originally based on the (since removed) win32.c module by Phil Budne
 */

/*
 * Copyright (c) 2016, Mark Pizzolato
 *
 * Permission is hereby granted, free of charge, to any person obtaining a
 * copy of this software and associated documentation files (the "Software"),
 * to deal in the Software without restriction, including without limitation
 * the rights to use, copy, modify, merge, publish, distribute, sublicense,
 * and/or sell copies of the Software, and to permit persons to whom the
 * Software is furnished to do so, subject to the following conditions:
 *
 * The above copyright notice and this permission notice shall be included in
 * all copies or substantial portions of the Software.
 *
 * THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
 * IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
 * FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
 * THE AUTHORS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
 * IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
 * CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.
 *
 * Except as contained in this notice, the names of the authors shall
 * not be used in advertising or otherwise to promote the sale, use or
 * other dealings in this Software without prior written authorization
 * from the authors.
 */

/*
 * BUGS:
 * Does not allow you to close display window;
 * would need to tear down both system, and system independent data.
 *
 */

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "display.h"
#include "sim_types.h"
#include "sim_video.h"
#include "ws.h"

/*
 * light pen location
 * see ws.h for full description
 */
int ws_lp_x = -1;
int ws_lp_y = -1;

/* A device simulator can optionally set the vid_display_kb_event_process
 * routine pointer to the address of a routine.
 * Simulator code which uses the display library which processes window
 * keyboard data with code in display/sim_ws.c can use this routine to
 * explicitly get access to keyboard events that arrive in the display
 * window.  This routine should return 0 if it has handled the event that
 * was passed, and non zero if it didn't handle it.  If the routine address
 * is not set or a non zero return value occurs, then the keyboard event
 * will be processed by the display library which may then be handled as
 * console character input if the device console code is implemented to
 * accept this.
 */
int (*vid_display_kb_event_process)(SIM_KEY_EVENT *kev) = NULL;

static int xpixels, ypixels;
static VID_DISPLAY *window = NULL;      /* the display's window, when open */
static ws_frame_fn frame_fn;            /* display.c's frame callback */
typedef struct cursor {
    uint8_t *data;
    uint8_t *mask;
    int width;
    int height;
    int hot_x;
    int hot_y;
    } CURSOR;

static CURSOR *arrow_cursor;
static CURSOR *cross_cursor;


static  int
map_key(int k)
{
    switch (k) {
        case SIM_KEY_0:                   return '0';
        case SIM_KEY_1:                   return '1';
        case SIM_KEY_2:                   return '2';
        case SIM_KEY_3:                   return '3';
        case SIM_KEY_4:                   return '4';
        case SIM_KEY_5:                   return '5';
        case SIM_KEY_6:                   return '6';
        case SIM_KEY_7:                   return '7';
        case SIM_KEY_8:                   return '8';
        case SIM_KEY_9:                   return '9';
        case SIM_KEY_A:                   return 'a';
        case SIM_KEY_B:                   return 'b';
        case SIM_KEY_C:                   return 'c';
        case SIM_KEY_D:                   return 'd';
        case SIM_KEY_E:                   return 'e';
        case SIM_KEY_F:                   return 'f';
        case SIM_KEY_G:                   return 'g';
        case SIM_KEY_H:                   return 'h';
        case SIM_KEY_I:                   return 'i';
        case SIM_KEY_J:                   return 'j';
        case SIM_KEY_K:                   return 'k';
        case SIM_KEY_L:                   return 'l';
        case SIM_KEY_M:                   return 'm';
        case SIM_KEY_N:                   return 'n';
        case SIM_KEY_O:                   return 'o';
        case SIM_KEY_P:                   return 'p';
        case SIM_KEY_Q:                   return 'q';
        case SIM_KEY_R:                   return 'r';
        case SIM_KEY_S:                   return 's';
        case SIM_KEY_T:                   return 't';
        case SIM_KEY_U:                   return 'u';
        case SIM_KEY_V:                   return 'v';
        case SIM_KEY_W:                   return 'w';
        case SIM_KEY_X:                   return 'x';
        case SIM_KEY_Y:                   return 'y';
        case SIM_KEY_Z:                   return 'z';
        case SIM_KEY_BACKQUOTE:           return '`';
        case SIM_KEY_MINUS:               return '-';
        case SIM_KEY_EQUALS:              return '=';
        case SIM_KEY_LEFT_BRACKET:        return '[';
        case SIM_KEY_RIGHT_BRACKET:       return ']';
        case SIM_KEY_SEMICOLON:           return ';';
        case SIM_KEY_SINGLE_QUOTE:        return '\'';
        case SIM_KEY_BACKSLASH:           return '\\';
        case SIM_KEY_LEFT_BACKSLASH:      return '\\';
        case SIM_KEY_COMMA:               return ',';
        case SIM_KEY_PERIOD:              return '.';
        case SIM_KEY_SLASH:               return '/';
        case SIM_KEY_BACKSPACE:           return '\b';
        case SIM_KEY_TAB:                 return '\t';
        case SIM_KEY_ENTER:               return '\r';
        case SIM_KEY_SPACE:               return ' ';
        }
    return k;
}


static void
key_to_ascii (SIM_KEY_EVENT *kev)
{
    static bool k_ctrl, k_shift;

#define MODKEY(L, R, mod)   \
    case L: case R: mod = (kev->state != SIM_KEYPRESS_UP); break;
#define MODIFIER_KEYS       \
    MODKEY(SIM_KEY_CTRL_L,   SIM_KEY_CTRL_R,     k_ctrl)    \
    MODKEY(SIM_KEY_SHIFT_L,  SIM_KEY_SHIFT_R,    k_shift)
#define SPCLKEY(K, LC, UC)  \
    case K:                                                 \
        if (kev->state != SIM_KEYPRESS_UP)                  \
            display_last_char = (uchar_t)(k_shift ? UC : LC);\
        break;
#define SPECIAL_CHAR_KEYS   \
    SPCLKEY(SIM_KEY_BACKQUOTE,      '`',  '~')              \
    SPCLKEY(SIM_KEY_MINUS,          '-',  '_')              \
    SPCLKEY(SIM_KEY_EQUALS,         '=',  '+')              \
    SPCLKEY(SIM_KEY_LEFT_BRACKET,   '[',  '{')              \
    SPCLKEY(SIM_KEY_RIGHT_BRACKET,  ']',  '}')              \
    SPCLKEY(SIM_KEY_SEMICOLON,      ';',  ':')              \
    SPCLKEY(SIM_KEY_SINGLE_QUOTE,   '\'', '"')              \
    SPCLKEY(SIM_KEY_BACKSLASH,      '\\', '|')              \
    SPCLKEY(SIM_KEY_LEFT_BACKSLASH, '\\', '|')              \
    SPCLKEY(SIM_KEY_COMMA,          ',',  '<')              \
    SPCLKEY(SIM_KEY_PERIOD,         '.',  '>')              \
    SPCLKEY(SIM_KEY_SLASH,          '/',  '?')              \
    SPCLKEY(SIM_KEY_ESC,            '\033', '\033')         \
    SPCLKEY(SIM_KEY_BACKSPACE,      '\177', '\177')       \
    SPCLKEY(SIM_KEY_TAB,            '\t', '\t')             \
    SPCLKEY(SIM_KEY_ENTER,          '\r', '\r')             \
    SPCLKEY(SIM_KEY_SPACE,          ' ', ' ')

    switch (kev->key) {
        MODIFIER_KEYS
        SPECIAL_CHAR_KEYS
        case SIM_KEY_0: case SIM_KEY_1: case SIM_KEY_2: case SIM_KEY_3: case SIM_KEY_4:
        case SIM_KEY_5: case SIM_KEY_6: case SIM_KEY_7: case SIM_KEY_8: case SIM_KEY_9:
            if (kev->state != SIM_KEYPRESS_UP)
                display_last_char = (uchar_t)('0' + (kev->key - SIM_KEY_0));
            break;
        case SIM_KEY_A: case SIM_KEY_B: case SIM_KEY_C: case SIM_KEY_D: case SIM_KEY_E:
        case SIM_KEY_F: case SIM_KEY_G: case SIM_KEY_H: case SIM_KEY_I: case SIM_KEY_J:
        case SIM_KEY_K: case SIM_KEY_L: case SIM_KEY_M: case SIM_KEY_N: case SIM_KEY_O:
        case SIM_KEY_P: case SIM_KEY_Q: case SIM_KEY_R: case SIM_KEY_S: case SIM_KEY_T:
        case SIM_KEY_U: case SIM_KEY_V: case SIM_KEY_W: case SIM_KEY_X: case SIM_KEY_Y:
        case SIM_KEY_Z:
            if (kev->state != SIM_KEYPRESS_UP)
                display_last_char = (uchar_t)((kev->key - SIM_KEY_A) +
                                        (k_ctrl ? 1 : (k_shift ? 'A' : 'a')));
            break;
        }
}

/* Show the cursor; does nothing if it could not be made. */
static void
ws_show_cursor(const CURSOR *cursor)
{
    if (cursor && window)
        vid_set_cursor_window (window, 1, cursor->width, cursor->height, cursor->data,
                               cursor->mask, cursor->hot_x, cursor->hot_y);
}

void
ws_poll(int maxus)
{
    SIM_MOUSE_EVENT mev;
    SIM_KEY_EVENT kev;

    if (maxus > 1000)
        sim_os_ms_sleep (maxus/1000);

    if (SCPE_OK == vid_poll_mouse (&mev)) {
        uchar_t old_lp_sw = display_lp_sw;

        if ((display_lp_sw = mev.b1_state)) {
            ws_lp_x = mev.x_pos;
            ws_lp_y = (ypixels - 1) - mev.y_pos; /* range 0 - (ypixels-1) */
            if (!old_lp_sw && !display_tablet)
                ws_show_cursor (cross_cursor);
            }
        else {
            ws_lp_x = ws_lp_y = -1;
            if (old_lp_sw && !display_tablet)
                ws_show_cursor (arrow_cursor);
            }
        if (window)
            vid_set_cursor_position_window (window, mev.x_pos, mev.y_pos);
        }
    if (SCPE_OK == vid_poll_kb (&kev)) {
        if ((vid_display_kb_event_process == NULL) ||
            (vid_display_kb_event_process (&kev) != 0)) {
            switch (kev.state) {
                case SIM_KEYPRESS_DOWN:
                case SIM_KEYPRESS_REPEAT:
                    display_keydown(map_key(kev.key));
                    break;
                case SIM_KEYPRESS_UP:
                    display_keyup(map_key(kev.key));
                    break;
                }
            key_to_ascii (&kev);
            }
        }
}

/* XPM */
static const char *arrow[] = {
  /* width height num_colors chars_per_pixel */
  "    16    16        3            1",
  /* colors */
  "X c #000000",    /* black */
  ". c #ffffff",    /* white */
  "  c None",
  /* pixels */
  "X               ",
  "XX              ",
  "X.X             ",
  "X..X            ",
  "X...X           ",
  "X....X          ",
  "X.....X         ",
  "X......X        ",
  "X.......X       ",
  "X........X      ",
  "X.....XXXXX     ",
  "X..X..X         ",
  "X.X X..X        ",
  "XX   X..X       ",
  "X     X..X      ",
  "       XX       ",
};

/* XPM */
static const char *cross[] = {
  /* width height num_colors chars_per_pixel hot_x hot_y*/
  "    16    16        3            1          7     7",
  /* colors */
  "X c #000000",    /* black */
  ". c #ffffff",    /* white */
  "  c None",
  /* pixels */
  "      XXXX      ",
  "      X..X      ",
  "      X..X      ",
  "      X..X      ",
  "      X..X      ",
  "      X..X      ",
  "XXXXXXX..XXXXXXX",
  "X..............X",
  "X..............X",
  "XXXXXXX..XXXXXXX",
  "      X..X      ",
  "      X..X      ",
  "      X..X      ",
  "      X..X      ",
  "      X..X      ",
  "      XXXX      ",
  "7,7"
};

static CURSOR *ws_create_cursor(const char *image[])
{
int byte, bit, row, col;
uint8_t *data = NULL;
uint8_t *mask = NULL;
char black, white, transparent;
CURSOR *result = NULL;
int width, height, colors, cpp;
int hot_x = 0, hot_y = 0;

if (4 > sscanf(image[0], "%d %d %d %d %d %d",
               &width, &height, &colors, &cpp, &hot_x, &hot_y))
    return result;
if ((cpp != 1) || (0 != width%8) || (colors != 3))
    return result;
black = image[1][0];
white = image[2][0];
transparent = image[3][0];
data = (uint8_t *)calloc (1, (width / 8) * height);
mask = (uint8_t *)calloc (1, (width / 8) * height);
if (!data || !mask) {
    free (data);
    free (mask);
    return result;
    }
bit = 7;
byte = 0;
for (row=0; row<height; ++row) {
    for (col=0; col<width; ++col) {
        if (image[colors+1+row][col] == black) {
            data[byte] |= (1 << bit);
            mask[byte] |= (1 << bit);
            }
        else
            if (image[colors+1+row][col] == white) {
                mask[byte] |= (1 << bit);
                }
            else
                if (image[colors+1+row][col] != transparent) {
                    free (data);
                    free (mask);
                    return result;
                    }
        --bit;
        if (bit < 0) {
            ++byte;
            bit = 7;
            }
        }
    }
result = (CURSOR *)calloc (1, sizeof(*result));
if (result) {
    result->data = data;
    result->mask = mask;
    result->width = width;
    result->height = height;
    result->hot_x = hot_x;
    result->hot_y = hot_y;
    }
else {
    free (data);
    free (mask);
    }
return result;
}

static void ws_free_cursor (CURSOR *cursor)
{
if (!cursor)
    return;
free (cursor->data);
free (cursor->mask);
free (cursor);
}

/* Paint the whole window black, one row at a time. */
static bool
ws_clear(void)
{
    uint32_t *row = (uint32_t *)malloc ((size_t)xpixels * sizeof(*row));
    uint32_t black = vid_map_rgb (0x00, 0x00, 0x00);
    int x, y;

    if (!row)
        return false;
    for (x = 0; x < xpixels; x++)
        row[x] = black;
    for (y = 0; y < ypixels; y++)
        vid_draw_window (window, 0, y, xpixels, 1, row);
    free (row);
    vid_refresh_window (window);
    return true;
}

/*
 * True if the user asked for the window's frame to be kept on the GPU:
 * ZIMH_DISPLAY_GPU set to anything but empty or "0". Off by default
 * until the picture has been checked on every renderer.
 */
static bool
ws_gpu_requested(void)
{
    const char *value = getenv ("ZIMH_DISPLAY_GPU");

    return value != NULL && value[0] != '\0' && strcmp (value, "0") != 0;
}

/* called from display layer on first display op */
bool
ws_init(const char *name, int xp, int yp, struct DEVICE *dptr)
{
    if (vid_open_window (&window, dptr, name, xp, yp,
                         ws_gpu_requested () ? SIM_VID_GPU_FRAME : 0) != SCPE_OK) {
        window = NULL;
        return false;
        }
    xpixels = xp;
    ypixels = yp;
    if (!ws_clear ()) {
        ws_shutdown ();
        return false;
        }
    arrow_cursor = ws_create_cursor (arrow);
    cross_cursor = ws_create_cursor (cross);
    ws_show_cursor (arrow_cursor);
    return true;
}

void
ws_shutdown(void)
{
    ws_free_cursor (arrow_cursor);
    ws_free_cursor (cross_cursor);
    arrow_cursor = cross_cursor = NULL;
    if (window) {
        vid_close_window (window);      /* synchronous: the window is gone */
        free (window);
        window = NULL;
        }
    frame_fn = NULL;
    xpixels = ypixels = 0;
}

/*
 * sim_video's frame callback signature, adapted to display.c's. A render
 * target that was reset has lost its picture, so display.c is told to
 * repaint every tile before it draws this frame.
 */
static void
ws_frame(VID_DISPLAY *vptr, void *arg)
{
    if (vid_take_target_lost (vptr))
        display_repaint ();
    if (frame_fn)
        frame_fn (arg);
}

bool
ws_set_frame_callback(int period_ms, ws_frame_fn fn, void *arg)
{
    t_stat r;

    if (!window)
        return fn == NULL;
    if (fn == NULL) {
        r = vid_set_frame_callback (window, (uint32_t)period_ms, NULL, NULL);
        frame_fn = NULL;                /* after: the callback has stopped */
        return r == SCPE_OK;
        }
    frame_fn = fn;
    r = vid_set_frame_callback (window, (uint32_t)period_ms, ws_frame, arg);
    if (r != SCPE_OK)
        frame_fn = NULL;
    return r == SCPE_OK;
}

void
ws_draw(int x, int y, int w, int h, const uint32_t *pixels)
{
    if (window)
        vid_draw_window (window, x, y, w, h, (uint32_t *)pixels);
}

/*
 * Plotting pays only when sim_video keeps the window's frame on the GPU:
 * a tile's points then go straight to a render target, and the frame
 * buffer and its texture upload are skipped. That was asked for at
 * ws_init(), and the video layer says here whether it was granted.
 */
bool
ws_can_plot(void)
{
    return window != NULL && vid_is_gpu_frame_window (window);
}

/*
 * Repaint one tile from its runs of points. The two structures carry
 * the same information, but belong to different layers, so the runs are
 * copied (a tile has few). Does nothing if the window is not open.
 */
void
ws_plot(const struct ws_tile_plot *tp)
{
    VID_PLOT_RUN *runs = NULL;
    int r;

    if (!window)
        return;
    if (tp->nruns > 0) {
        runs = (VID_PLOT_RUN *)malloc ((size_t)tp->nruns * sizeof(*runs));
        if (!runs)
            return;
        for (r = 0; r < tp->nruns; r++) {
            runs[r].pixel = tp->runs[r].pixel;
            runs[r].n = tp->runs[r].n;
            }
        }
    vid_plot_window (window, tp->x, tp->y, tp->w, tp->h, tp->black, tp->pos_shift,
                     tp->nruns, runs, tp->pos);
    free (runs);
}

uint32_t
ws_color_rgb(int r, int g, int b)
{
    return vid_map_rgb ((r >> 8) & 0xFF, (g >> 8) & 0xFF, (b >> 8) & 0xFF);
}

void
ws_beep(void) {
vid_beep ();
}

unsigned long
os_elapsed(void)
{
static int tnew;
unsigned long ret;
static uint32_t t[2];

t[tnew] = sim_os_msec();
if (t[!tnew] == 0)
    ret = ~0L;                      /* +INF */
else
    ret = (t[tnew] - t[!tnew]) * 1000;/* usecs */
tnew = !tnew;                       /* Ecclesiastes III */
return ret;
}
