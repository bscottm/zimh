/*
 * $Id: display.c,v 1.56 2004/02/03 21:44:34 phil Exp - revised by DAG $
 * Simulator and host O/S independent XY display simulator
 * Phil Budne <phil@ultimate.com>
 * September 2003
 *
 * with changes by Douglas A. Gwyn, 05 Feb. 2004
 *
 * started from PDP-8/E simulator vc8e.c;
 *  This PDP8 Emulator was written by Douglas W. Jones at the
 *  University of Iowa.  It is distributed as freeware, of
 *  uncertain function and uncertain utility.
 */

/*
 * Copyright (c) 2003-2018 Philip L. Budne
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

#include <math.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>

#include "display.h"
#include "sim_atomic.h"
#include "sim_types.h"
#include "ws.h"
#include "xalloc.h"

/*
 * The user may select (at compile time) how big a window is used to
 * emulate the display.  Using smaller windows saves memory and screen space.
 *
 * Type 30 has 1024x1024 addressing, but only 512x512 visible points.
 * VR14 has only 1024x768 visible points; VR17 has 1024x1024 visible points.
 * VT11 supports 4096x4096 addressing, clipping to the lowest 1024x1024 region.
 * VR48 has 1024x1024 visible points in the main display area and 128x1024
 * visible points in a menu area on the right-hand side (1152x1024 total).
 * VT48 supports 8192x8192 (signed) main-area addressing, clipping to a
 * 1024x1024 window which can be located anywhere within that region.
 * (XXX -- That is what the VT11/VT48 manuals say; however, evidence suggests
 * that the VT11 may actually support 8192x8192 (signed) addressing too.)
 */

/* Define the default display type (if display_init() not called) */
#ifndef DISPLAY_TYPE
#define DISPLAY_TYPE DIS_TYPE30
#endif /* DISPLAY_TYPE not defined */

/* select a default resolution if display_init() not called */
/* XXX keep in struct display? */
#ifndef PIX_SCALE
#define PIX_SCALE RES_HALF
#endif /* PIX_SCALE not defined */

/* select a default light-pen hit radius if display_init() not called */
#ifndef PEN_RADIUS
#define PEN_RADIUS 4
#endif /* PEN_RADIUS not defined */

/*
 * note: displays can have up to two different colors (eg VR20)
 * each color can be made up of any number of phosphors
 * with different colors and decay characteristics (eg Type 30)
 */

#define ELEMENTS(X) (sizeof(X)/sizeof(X[0]))

struct phosphor {
    double red, green, blue;
    double level;           /* decay level (0.5 for half life) */
    double t_level;         /* seconds to decay to level */
};

struct color {
    struct phosphor *phosphors;
    int nphosphors;
    int half_life;          /* for refresh calc */
};

struct display {
    enum display_type type;
    const char *name;
    struct color *color0, *color1;
    short xpoints, ypoints;
};

/*
 * original phosphor constants from Raphael Nabet's XMame 0.72.1 PDP-1 sim.
 *
 * http://bitsavers.trailing-edge.com/components/rca/hb-3/1963_HB-3_CRT_Storage_Tube_and_Monoscope_Section.pdf
 * pdf p374 says 16ADP7 used P7 phosphor.
 * pdf pp28-32 describe P7 phosphor (spectra, buildup, persistence)
 *
 * https://www.youtube.com/watch?v=hZumwXS4fJo
 * "3RP7A CRT - P7 Phosphor Persistence" shows colors/persistence
 */
static struct phosphor p7[] = {
    {0.11, 0.11, 1.0,  0.5, 0.05},  /* fast blue */
    {1.0,  1.0,  0.11, 0.5, 0.20}   /* slow yellow/green */
};
static struct color color_p7 = { p7, ELEMENTS(p7), 125000 };

/* green phosphor for VR14, VR17, VR20 */
static struct phosphor p29[] = {{0.0260, 1.0, 0.00121, 0.5, 0.025}};
struct color color_p29 = { p29, ELEMENTS(p29), 25000 };

/* green phosphor for Tek 611 */
static struct phosphor p31[] = {{0.0, 1.0, 0.77, 0.5, .1}};
struct color color_p31 = { p31, ELEMENTS(p31), 100000 };

/* green phosphor for III */
static struct phosphor p39[] = {{0.2, 1.0, 0.0, 0.5, 0.01}};
struct color color_p39 = { p39, ELEMENTS(p39), 20000 };

/* orange phosphor for LINC */
static struct phosphor p19[] = {{1.0, 0.7, 0.0, 0.1, 0.22}};
struct color color_p19 = { p19, ELEMENTS(p19), 20000 };

static struct phosphor p40[] = {
    /* P40 blue-white spot with yellow-green decay (.045s to 10%?) */
    {0.4, 0.2, 0.924, 0.5, 0.0135},
    {0.5, 0.7, 0.076, 0.5, 0.065}
};
static struct color color_p40 = { p40, ELEMENTS(p40), 20000 };

/* "red" -- until real VR20 phosphor type/number/constants known */
static struct phosphor pred[] = { {1.0, 0.37, 0.37, 0.5, 0.10} };
static struct color color_red = { pred, ELEMENTS(pred), 100000 };

static struct display displays[] = {
   /*
     * TX-0
     *
     * Unknown manufacturer
     *
     * 12" tube,
     * maximum dot size ???
     * 50us point plot time (20,000 points/sec)
     * P7 Phosphor??? Two phosphor layers:
     * fast blue (.05s half life), and slow green (.2s half life)
     */
    { DIS_TX0, "MIT TX-0", &color_p7, NULL, 512, 512 },


    /*
     * Type 30
     * PDP-1/4/5/8/9/10 "Precision CRT" display system
     *
     * Raytheon 16ADP7A CRT?
     * web searches for 16ADP7 finds useful information!!
     * 16" tube, 14 3/8" square raster
     * maximum dot size .015"
     * 50us point plot time (20,000 points/sec)
     * P7 Phosphor??? Two phosphor layers:
     * fast blue (.05s half life), and slow green (.2s half life)
     * 360 lb
     * 7A at 115+-10V 60Hz
     */
    { DIS_TYPE30, "Type 30", &color_p7, NULL, 1024, 1024 },

    /*
     * VR14
     * used w/ GT40/44, AX08, VC8E
     *
     * Viewable area 6.75" x 9"
     * 12" diagonal
     * brightness >= 30 fL
     * dot size .02" (20 mils)
     * settle time:
     *  full screen 18us to +/-1 spot diameter
     *  .1" change 1us to +/-.5 spot diameter
     * weight 75lb
     */
    { DIS_VR14, "VR14", &color_p29, NULL, 1024, 768 },

    /*
     * VR17
     * used w/ GT40/44, AX08, VC8E
     *
     * Viewable area 9.25" x 9.25"
     * 17" diagonal
     * dot size .02" (20 mils)
     * brightness >= 25 fL
     * phosphor: P39 doped for IR light pen use
     * light pen: Type 375
     * weight 85lb
     */
    { DIS_VR17, "VR17", &color_p29, NULL, 1024, 1024 },

    /*
     * VR20
     * on VC8E
     * Two colors!!
     */
    { DIS_VR20, "VR20", &color_p29, &color_red, 1024, 1024 },

    /*
     * VR48
     * (on VT48 in VS60)
     * from Douglas A. Gwyn 23 Nov. 2003
     *
     * Viewable area 12" x 12", plus 1.5" x 12" menu area on right-hand side
     * 21" diagonal
     * dot size <= .01" (10 mils)
     * brightness >= 31 fL
     * phosphor: P40 (blue-white fluorescence with yellow-green phosphorescence)
     * light pen: Type 377A (with tip switch)
     * driving circuitry separate
     * (normally under table on which CRT is mounted)
     */
    { DIS_VR48, "VR48", &color_p40, NULL, 1024+VR48_GUTTER+128, 1024 },

    /*
     * Type 340 Display system
     * on PDP-1/4/6/7/9/10
     *
     * Raytheon 16ADP7A CRT, same as Type 30
     * 1024x1024
     * 9 3/8" raster (.01" dot pitch)
     * 0,0 at lower left
     * 8 intensity levels
     */
    { DIS_TYPE340, "Type 340", &color_p7, NULL, 1024, 1024 },

    /*
     * NG display
     * on PDP-11/45
     *
     * Tektronix 611
     * 512x512, out of 800x600
     * 0,0 at middle
     */
    { DIS_NG, "NG Display", &color_p31, NULL, 512, 512 },

    /*
     * III display
     * on PDP-10
     */
    { DIS_III, "III Display", &color_p39, NULL, 1024, 1024 },

    /*
     * LINC display
     * 512x511 addressable points.
     * The horizontal position is a 9-bit unsigned value, but the
     * vertical is a one's complement signed 9-bit value with
     * both +0 and -0 referring to the same position.
     */
    { DIS_LINC, "LINC Display", &color_p19, NULL, 512, 511 },

    /*
     * Imlac display
     * 1024x1024 addressable points.
     * P31 phosphor according to "Heads-Up Display for Flight
     * Simulator for Advanced Aircraft"
     */
    { DIS_IMLAC, "Imlac Display", &color_p31, NULL, 1024, 1024 },

    /*
     * TT2500 display
     * 512x512 addressable points.
     * P31 phosphor according to "Heads-Up Display for Flight
     * Simulator for Advanced Aircraft"
     */
    { DIS_TT2500, "TT2500 Display", &color_p31, NULL, 512, 512 }
};

/*
 * Unit time (in microseconds) in which the decay step (refresh_interval)
 * is measured.  display_init() checks that a step is at least one unit.
 */
#define DELAY_UNIT 250

/* levels to display in first half-life; determines refresh rate */
#ifndef LEVELS_PER_HALFLIFE
#define LEVELS_PER_HALFLIFE 4
#endif

/* after 5 half lives (.5**5) remaining intensity is 3% of original */
#ifndef HALF_LIVES_TO_DISPLAY
#define HALF_LIVES_TO_DISPLAY 5
#endif

/*
 * refresh_rate is number of times per (simulated) second a pixel is
 * aged to next lowest intensity level.
 *
 * refresh_rate = ((1e6*LEVELS_PER_HALFLIFE)/PHOSPHOR_HALF_LIFE)
 * refresh_interval = 1e6/DELAY_UNIT/refresh_rate
 *          = PHOSPHOR_HALF_LIFE/LEVELS_PER_HALF_LIFE
 * intensities = (HALF_LIVES_TO_DISPLAY*PHOSPHOR_HALF_LIFE)/refresh_interval
 *         = HALF_LIVES_TO_DISPLAY*LEVELS_PER_HALFLIFE
 *
 * See also comments on display_age()
 *
 * Try to keep LEVELS_PER_HALFLIFE*HALF_LIVES_TO_DISPLAY*NLEVELS <= 192
 * to run on 8-bit (256 color) displays!
 */

/*
 * number of aging periods to display a point for
 */
#define NTTL (HALF_LIVES_TO_DISPLAY*LEVELS_PER_HALFLIFE)

/*
 * maximum (initial) TTL for a point.
 * TTL's are stored 1-based
 * (a stored TTL of zero means the point is off)
 */
#define MAXTTL NTTL

/*
 * number of drawing intensity levels
 */
#define NLEVELS (DISPLAY_INT_MAX-DISPLAY_INT_MIN+1)

#define MAXLEVEL (NLEVELS-1)

/*
 * Display Device Implementation
 *
 * All points age together on one step clock, driven by simulated time:
 * display_age() advances it every refresh_interval DELAY_UNITs, and
 * each step moves every lit point to the next (logarithmically) lower
 * intensity in the colors[] table. A stopped simulator freezes the
 * display.
 *
 * Two threads share the work. The simulator thread only stamps pixels:
 * display_point() stores one packed 32-bit stamp per pixel (the step it
 * was lit on, its level and color) and marks the pixel's 32x32 tile
 * dirty. The window system's thread runs display_frame() every
 * FRAME_MS: it picks up dirty tiles, and whenever the step clock has
 * moved it recomputes every active (partly lit) tile from the stamps
 * and draws it with ws_draw(). A tile that has gone dark leaves the
 * active list. Nothing is queued per point, so plotting is a store and
 * aging costs nothing on the simulator thread.
 *
 * Stamps are rounded to the step clock, so a point plotted late in a
 * step dims at the same moment as one plotted early in it.
 *
 * Because display_frame() samples the stamps at arbitrary moments rather
 * than in step with the simulator, anything that changes from one
 * refresh to the next shows as flicker. Two rules keep a steadily
 * refreshed display solid: a new point holds full brightness for two
 * steps (see AGE_SHADE), and a point brightened by being redrawn stays
 * brightened (see intensify()).
 */

/* Pixel stamp layout; 0 is a dark pixel. */
#define STEP_BITS   24
#define STEP_MASK   ((1u << STEP_BITS) - 1)
#define STAMP_LIT   0x80u
#define STAMP(STEP, LEVEL, COLOR) \
    (((uint32_t)(STEP) << 8) | STAMP_LIT | ((uint32_t)(LEVEL) << 1) | (uint32_t)(COLOR))
#define STAMP_STEP(S)   ((S) >> 8)
#define STAMP_LEVEL(S)  (((S) >> 1) & 0x3f)
#define STAMP_COLOR(S)  ((S) & 1)

/*
 * Steps a point stays visible, and the colors[..][] entry for each age
 * (entry 0 is black). A point shows at full brightness for its first two
 * steps, ages 0 and 1, then dims one entry per step down to entry 1 at
 * age NTTL - 1.
 *
 * Why two steps: many programs refresh about once per step. An Imlac
 * syncs its display list to 40 Hz, which is the 25 ms step of a P31
 * display. The refresh and the step clock both run on simulated time,
 * but they drift against each other, so the step clock often passes
 * just before the refresh. For that moment the whole screen is one step
 * old. With only age 0 at full brightness, every frame drawn then showed
 * the whole screen one level dimmer (about 84% for P31), and the screen
 * pulsed visibly: SSV showed 4 to 9 such frames a second. The old delta
 * queue showed the newest color for two steps as an accident of its TTL
 * counting; that hid this, and is kept here on purpose.
 */
#define LIFETIME NTTL
#define AGE_SHADE(AGE) (NTTL - ((AGE) > 0 ? (AGE) : 1))

#define TILE_SHIFT  5
#define TILE_SIZE   (1 << TILE_SHIFT)

/* How often the window system runs display_frame(). */
#define FRAME_MS    10

/* Shared between the simulator thread and display_frame(). */
static sim_atomic_u32_t *stamps;     /* per-pixel stamps, top row first */
static sim_atomic_u8_t *tile_dirty;  /* per tile, set when a stamp changes */
static sim_atomic_u32_t now_step;    /* the step clock */

/* Simulator thread only. */
static int step_elapsed;                /* simulated us into the current step */
static bool any_lit;                    /* anything plotted since init */
static uint32_t last_lit_step;          /* the step of the latest plot */

/*
 * The lit points of one active tile, as display_frame() last read them
 * from the stamps. Aging and painting walk this list instead of the
 * tile's 1,024 stamps, most of which are dark. pos[i] is the point's
 * tile-local position, (y << TILE_SHIFT) | x, and stamp[i] the stamp
 * read there. Both arrays are allocated, with room for a whole tile, when
 * the tile first has a point, and freed when it leaves the active list.
 */
struct tile_points {
    uint16_t *pos;
    uint32_t *stamp;
    int n;
};

/* display_frame() only. */
static struct tile_points *tile_pts;    /* per tile, see struct tile_points */
static bool use_plot;                   /* send tiles with ws_plot(), not ws_draw() */
static int xtiles, ytiles;
static int *active;                     /* tiles with lit pixels, dense */
static int nactive;
static int *active_slot;                /* per tile, its index in active[] or -1 */
static bool *tile_stale;                /* per tile, dirty since last drawn */
static uint32_t drawn_step;             /* now_step when tiles were last drawn */
static uint32_t tile_pixels[TILE_SIZE * TILE_SIZE];

static int initialized = 0;
static struct DEVICE *device = NULL;  /* Current display device. */

/*
 * global set by O/S display level to indicate "light pen tip switch activated"
 * (This is used only by the VS60 emulation, also by vttest to change patterns)
 */
uchar_t display_lp_sw = 0;

/*
 * global set by DR11-C simulation when DR device enabled; deactivates
 * light pen and instead reports mouse coordinates as Talos digitizer
 * data via DR11-C
 */
uchar_t display_tablet = 0;

/*
 * can be changed with display_lp_radius()
 */
static long scaled_pen_radius_squared;

/* run-time -- set by display_init() */
static int xpoints, ypoints;
static int xpixels, ypixels;
static int refresh_rate;
static int refresh_interval;
static enum display_type display_type;
static int scale;

/*
 * relative brightness for each display level
 * (all but last must be less than 1.0)
 */
static float level_scale[NLEVELS];

/*
 * table of window system pixels for painting each age level,
 * intensity level and beam color; age 0 is black (point turned off)
 */
static uint32_t colors[2][NLEVELS][NTTL];

void
display_lp_radius(int r)
{
    r /= scale;
    scaled_pen_radius_squared = r * r;
}

/*
 * Steps from stamp_step to now, modulo the 24-bit clock. A stamp made
 * after the caller read now (display_frame() races the simulator
 * thread) looks like a huge age; it counts as brand new.
 */
static uint32_t
step_age(uint32_t now, uint32_t stamp_step)
{
    uint32_t age = (now - stamp_step) & STEP_MASK;

    return (age > STEP_MASK / 2) ? 0 : age;
}

/*
 * Return true if the display is blank: nothing plotted has any light
 * left. Simulator thread.
 */
int
display_is_blank(void)
{
    uint32_t now = sim_atomic_u32_get_explicit(
        &now_step, SIM_ATOMIC_RELAXED);

    return !any_lit || step_age(now, last_lit_step) >= LIFETIME;
}

/* Mark the tile holding screen pixel (x, y) for display_frame(). The
   release store publishes the stamp written before it. */
static void
mark_dirty(int x, int y)
{
    int tile = (y >> TILE_SHIFT) * xtiles + (x >> TILE_SHIFT);

    sim_atomic_u8_put_explicit(&tile_dirty[tile], 1, SIM_ATOMIC_RELEASE);
}

/* Add a tile to the active list, if it is not there already. */
static void
activate_tile(int tile)
{
    if (active_slot[tile] >= 0)
        return;
    active_slot[tile] = nactive;
    active[nactive++] = tile;
}

/* Free a tile's point list. It is empty again, and allocated on demand. */
static void
tile_release(int tile)
{
    struct tile_points *tp = &tile_pts[tile];

    free(tp->pos);
    free(tp->stamp);
    tp->pos = NULL;
    tp->stamp = NULL;
    tp->n = 0;
}

/* Remove the tile at active[slot] by moving the last one into its place. */
static void
deactivate_slot(int slot)
{
    int tile = active[slot];
    int last = active[--nactive];

    active[slot] = last;
    active_slot[last] = slot;
    active_slot[tile] = -1;
    tile_release(tile);
}

/* The screen rectangle of a tile; those on the right and bottom edges are clipped. */
static void
tile_rect(int tile, int *x0, int *y0, int *w, int *h)
{
    *x0 = (tile % xtiles) << TILE_SHIFT;
    *y0 = (tile / xtiles) << TILE_SHIFT;
    *w = (xpixels - *x0 < TILE_SIZE) ? xpixels - *x0 : TILE_SIZE;
    *h = (ypixels - *y0 < TILE_SIZE) ? ypixels - *y0 : TILE_SIZE;
}

/*
 * Rebuild a tile's point list from the stamps: one scan of its pixels,
 * in order, top row first. Done when the simulator thread has changed
 * the tile, since only a plot can add a point to it; the list is stale
 * for nothing else. The arrays are allocated at the first point found,
 * so a repaint that touches every tile allocates only for the lit ones.
 */
static void
tile_collect(int tile)
{
    struct tile_points *tp = &tile_pts[tile];
    int x0, y0, w, h;
    int x, y;

    tile_rect(tile, &x0, &y0, &w, &h);
    tp->n = 0;
    for (y = 0; y < h; y++) {
        sim_atomic_u32_t *row =
            stamps + (size_t)(y0 + y) * (size_t)xpixels + x0;

        for (x = 0; x < w; x++) {
            uint32_t s = sim_atomic_u32_get_explicit(
                &row[x], SIM_ATOMIC_RELAXED);

            if (s == 0)
                continue;
            if (tp->pos == NULL) {
                tp->pos = xmalloc(TILE_SIZE * TILE_SIZE * sizeof(*tp->pos));
                tp->stamp = xmalloc(TILE_SIZE * TILE_SIZE * sizeof(*tp->stamp));
            }
            tp->pos[tp->n] = (uint16_t)((y << TILE_SHIFT) | x);
            tp->stamp[tp->n++] = s;
        }
    }
}

/*
 * Drop the points of a tile that have lived LIFETIME steps by step now,
 * keeping the others in order. A dropped point has its stamp cleared
 * (unless the simulator thread has just replaced it; the plot marked the
 * tile, so the next frame collects the new stamp), so an idle display's
 * stamps cannot alias when the step clock wraps. Touches no dark pixels.
 */
static void
tile_age(int tile, uint32_t now)
{
    struct tile_points *tp = &tile_pts[tile];
    sim_atomic_u32_t *origin;
    int x0, y0, w, h;
    int i, kept = 0;

    tile_rect(tile, &x0, &y0, &w, &h);
    origin = stamps + (size_t)y0 * (size_t)xpixels + x0;
    for (i = 0; i < tp->n; i++) {
        uint32_t s = tp->stamp[i];
        int p = tp->pos[i];

        if (step_age(now, STAMP_STEP(s)) >= LIFETIME) {
            sim_atomic_u32_t *at =
                origin + (size_t)(p >> TILE_SHIFT) * (size_t)xpixels
                + (p & (TILE_SIZE - 1));
            uint32_t expected = s;

            sim_atomic_u32_cas_explicit(
                at, &expected, 0, SIM_ATOMIC_RELAXED, SIM_ATOMIC_RELAXED);
            continue;
        }
        tp->pos[kept] = tp->pos[i];
        tp->stamp[kept++] = tp->stamp[i];
    }
    tp->n = kept;
}

/*
 * Paint a tile as step now sees it: black, with each listed point in the
 * color for its age, level and beam color. This is the CPU rasterizer
 * sink of the point list; the list has been aged already.
 */
static void
tile_paint(int tile, uint32_t now)
{
    struct tile_points *tp = &tile_pts[tile];
    uint32_t black = colors[0][0][0];
    int x0, y0, w, h;
    int i;

    tile_rect(tile, &x0, &y0, &w, &h);
    for (i = 0; i < w * h; i++)
        tile_pixels[i] = black;
    for (i = 0; i < tp->n; i++) {
        uint32_t s = tp->stamp[i];
        int x = tp->pos[i] & (TILE_SIZE - 1);
        int y = tp->pos[i] >> TILE_SHIFT;

        tile_pixels[y * w + x] =
            colors[STAMP_COLOR(s)][STAMP_LEVEL(s)][AGE_SHADE(step_age(now, STAMP_STEP(s)))];
    }
    ws_draw(x0, y0, w, h, tile_pixels);
}

/*
 * Scratch for tile_bucket(). A color key names one colors[][][] entry:
 * ((beam color * NLEVELS) + level) * NTTL + shade. key_count[] is all
 * zero between calls, so a tile pays only for the keys it uses.
 */
#define NKEYS (2 * NLEVELS * NTTL)
#define TILE_POINTS (TILE_SIZE * TILE_SIZE)
_Static_assert(NKEYS <= UINT16_MAX, "color keys must fit in 16 bits");
_Static_assert(TILE_POINTS <= UINT16_MAX, "tile counts must fit in 16 bits");

static uint16_t key_count[NKEYS];
static uint16_t point_key[TILE_POINTS];     /* the key of each listed point */
static uint16_t run_key[TILE_POINTS];       /* the key of each run */
static struct ws_run plot_runs[TILE_POINTS];
static uint16_t plot_pos[TILE_POINTS];

/*
 * Group a tile's listed points by color with a counting sort. Fills
 * plot_runs[] with one run per distinct color, in the order each color
 * is first met in the list, and plot_pos[] with the points' positions,
 * run after run and in list order within a run, so a backend can set one
 * color per run instead of one per point. Returns the number of runs.
 * The list must have been aged to step now: a point's color is its
 * age's shade. Three passes over the points and one over the runs, and
 * never over the dark pixels or the unused colors.
 */
static int
tile_bucket(int tile, uint32_t now)
{
    const struct tile_points *tp = &tile_pts[tile];
    int nruns = 0, start = 0;
    int i;

    for (i = 0; i < tp->n; i++) {
        uint32_t s = tp->stamp[i];
        int color = STAMP_COLOR(s);
        int level = STAMP_LEVEL(s);
        int shade = AGE_SHADE(step_age(now, STAMP_STEP(s)));
        int key = (color * NLEVELS + level) * NTTL + shade;

        point_key[i] = (uint16_t)key;
        if (key_count[key]++ == 0) {
            run_key[nruns] = (uint16_t)key;
            plot_runs[nruns++].pixel = colors[color][level][shade];
        }
    }
    for (i = 0; i < nruns; i++) {
        plot_runs[i].n = key_count[run_key[i]];
        key_count[run_key[i]] = (uint16_t)start;    /* now its next slot */
        start += plot_runs[i].n;
    }
    for (i = 0; i < tp->n; i++)
        plot_pos[key_count[point_key[i]]++] = tp->pos[i];
    for (i = 0; i < nruns; i++)
        key_count[run_key[i]] = 0;
    return nruns;
}

/*
 * Plot a tile as step now sees it: the point plotter sink of the point
 * list, for a backend that can set a color's points in one call and
 * clear a tile without being sent its pixels (see ws_can_plot()). Its
 * picture is the one tile_paint() makes.
 */
static void
tile_plot(int tile, uint32_t now)
{
    struct ws_tile_plot plot;

    tile_rect(tile, &plot.x, &plot.y, &plot.w, &plot.h);
    plot.black = colors[0][0][0];
    plot.pos_shift = TILE_SHIFT;
    plot.nruns = tile_bucket(tile, now);
    plot.runs = plot_runs;
    plot.pos = plot_pos;
    ws_plot(&plot);
}

/*
 * Redraw one tile for step now. If the simulator thread has changed the
 * tile since it was last drawn, rescan its stamps for points first;
 * otherwise age the points already listed. Then send the tile to the
 * backend, by plotting its points if the backend can, else as pixels.
 * Returns true if any point of the tile is still lit.
 */
static bool
draw_tile(int tile, uint32_t now, bool rescan)
{
    if (rescan)
        tile_collect(tile);
    tile_age(tile, now);
    if (use_plot)
        tile_plot(tile, now);
    else
        tile_paint(tile, now);
    return tile_pts[tile].n > 0;
}

/*
 * The frame callback, on the window system's thread: draw the tiles
 * that changed, and every active tile if the step clock moved.
 */
static void
display_frame(void *arg)
{
    uint32_t now = sim_atomic_u32_get_explicit(
        &now_step, SIM_ATOMIC_ACQUIRE);
    bool stepped = (now != drawn_step);
    int ntiles = xtiles * ytiles;
    int tile, i;

    (void)arg;
    for (tile = 0; tile < ntiles; tile++) {
        if (!sim_atomic_u8_get_explicit(&tile_dirty[tile], SIM_ATOMIC_RELAXED))
            continue;
        (void)sim_atomic_u8_exchange_explicit(&tile_dirty[tile], 0,
                                              SIM_ATOMIC_ACQUIRE);
        tile_stale[tile] = true;
        activate_tile(tile);
    }
    drawn_step = now;

    /* Backwards, so that a removal moves an already visited tile. */
    for (i = nactive - 1; i >= 0; i--) {
        tile = active[i];
        bool stale = tile_stale[tile];

        if (!stepped && !stale)
            continue;
        tile_stale[tile] = false;
        if (!draw_tile(tile, now, stale))
            deactivate_slot(i);
    }
}

/*
 * here to to dynamically adjust interval for examination
 * of elapsed vs. simulated time, and fritter away
 * any extra wall-clock time without eating CPU
 */

/*
 * more parameters!
 */

/*
 * upper bound for elapsed time between elapsed time checks.
 * if more than MAXELAPSED microseconds elapsed while simulating
 * delay_check simulated microseconds, decrease delay_check.
 */
#define MAXELAPSED 100000       /* 10Hz */

/*
 * lower bound for elapsed time between elapsed time checks.
 * if fewer than MINELAPSED microseconds elapsed while simulating
 * delay_check simulated microseconds, increase delay_check.
 */
#define MINELAPSED 50000        /* 20Hz */

/*
 * upper bound for delay (sleep/poll).
 * If difference between elapsed time and simulated time is
 * larger than MAXDELAY microseconds, decrease delay_check.
 *
 * since delay is elapsed time - simulated time, MAXDELAY
 * should be <= MAXELAPSED
 */
#ifndef MAXDELAY
#define MAXDELAY 100000         /* 100ms */
#endif /* MAXDELAY not defined */

/*
 * lower bound for delay (sleep/poll).
 * If difference between elapsed time and simulated time is
 * smaller than MINDELAY microseconds, increase delay_check.
 *
 * since delay is elapsed time - simulated time, MINDELAY
 * should be <= MINELAPSED
 */
#ifndef MINDELAY
#define MINDELAY 50000          /* 50ms */
#endif /* MINDELAY not defined */

/*
 * Initial amount of simulated time to elapse before polling.
 * Value is very low to ensure polling occurs on slow systems.
 * Fast systems should ramp up quickly.
 */
#ifndef INITIAL_DELAY_CHECK
#define INITIAL_DELAY_CHECK 1000    /* 1ms */
#endif /* INITIAL_DELAY_CHECK */

/*
 * gain factor (2**-GAINSHIFT) for adjustment of adjustment
 * of delay_check
 */
#ifndef GAINSHIFT
#define GAINSHIFT 3         /* gain=0.125 (12.5%) */
#endif /* GAINSHIFT not defined */

static void
display_delay(int t, int slowdown)
{
    /* how often (in simulated us) to poll/check for delay */
    static unsigned long delay_check = INITIAL_DELAY_CHECK;

    /* accumulated simulated time */
    static unsigned long sim_time = 0;
    unsigned long elapsed;
    long delay;

    sim_time += t;
    if (sim_time < delay_check)
        return;

    elapsed = os_elapsed();     /* read and reset elapsed timer */
    if (elapsed == (unsigned long)(~0L)) {/* first time thru? */
        slowdown = 0;           /* no adjustments */
        elapsed = sim_time;
        }

    /*
     * get delta between elapsed (real) time, and simulated time.
     * if simulated time running faster, we need to slow things down (delay)
     */
    if (slowdown)
        delay = sim_time - elapsed;
    else
        delay = 0;              /* just poll */

#ifdef DEBUG_DELAY2
    printf("sim %d elapsed %d delay %d\r\n", sim_time, elapsed, delay);
#endif

    /*
     * Try to keep the elapsed (real world) time between checks for
     * delay (and poll for window system events) bounded between
     * MAXELAPSED and MINELAPSED.  Also tries to keep
     * delay/poll time bounded between MAXDELAY and MINDELAY -- large
     * delays make the simulation spastic, while very small ones are
     * inefficient (too many system calls) and tend to be inaccurate
     * (operating systems have a certain granularity for time
     * measurement, and when you try to sleep/poll for very short
     * amounts of time, the noise will dominate).
     *
     * delay_check period may be adjusted often, and oscillate.  There
     * is no single "right value", the important things are to keep
     * the delay time and max poll intervals bounded, and responsive
     * to system load.
     */
    if (elapsed > MAXELAPSED || delay > MAXDELAY) {
        /* too much elapsed time passed, or delay too large; shrink interval */
        if (delay_check > 1) {
            delay_check -= delay_check>>GAINSHIFT;
#ifdef DEBUG_DELAY
            printf("reduced period to %d\r\n", delay_check);
#endif /* DEBUG_DELAY defined */
            }
        }
    else
        if ((elapsed < MINELAPSED) || (slowdown && (delay < MINDELAY))) {
            /* too little elapsed time passed, or delta very small */
            int gain = delay_check>>GAINSHIFT;

            if (gain == 0)
                gain = 1;           /* make sure some change made! */
            delay_check += gain;
#ifdef DEBUG_DELAY
            printf("increased period to %d\r\n", delay_check);
#endif /* DEBUG_DELAY defined */
            }
    if (delay < 0)
        delay = 0;
    /* else if delay < MINDELAY, clamp at MINDELAY??? */

    /* poll for window system events and/or delay */
    ws_poll(delay);

    sim_time = 0;                  /* reset simulated time clock */

    /*
     * delay (poll/sleep) time included in next "elapsed" period
     * (clock not reset after a delay)
     */
} /* display_delay */

/*
 * here periodically from simulator to age pixels: advance the step
 * clock by t simulated microseconds. Each step also polls the window
 * system for input. The drawing happens in display_frame().
 *
 * returns true if the clock stepped while something was lit.
 */

int
display_age(int t,          /* simulated us since last call */
        int slowdown)       /* slowdown to simulated speed */
{
    int step_us = refresh_interval * DELAY_UNIT;
    int changed = 0;

    if (!initialized && !display_init(DISPLAY_TYPE, PIX_SCALE, NULL))
        return 0;

    if (slowdown)
        display_delay(t, slowdown);

    step_elapsed += t;
    if (step_elapsed < step_us)
        return 0;

    do {
        uint32_t now = sim_atomic_u32_get_explicit(
            &now_step, SIM_ATOMIC_RELAXED);

        if (!display_is_blank())
            changed = 1;
        sim_atomic_u32_put_explicit(
            &now_step, ((now + 1) & STEP_MASK),
            SIM_ATOMIC_RELEASE);
        step_elapsed -= step_us;
    } while (step_elapsed >= step_us);

    ws_poll(0);
    return changed;
} /* display_age */

/* here from window system: draw every tile again on the next frame */
void
display_repaint(void) {
    int tile;

    for (tile = 0; tile < xtiles * ytiles; tile++)
        sim_atomic_u8_put_explicit(&tile_dirty[tile], 1, SIM_ATOMIC_RELEASE);
}

/* True if pixel (x, y) is on the display. */
static bool
in_frame(int x, int y)
{
    return x >= 0 && x < xpixels && y >= 0 && y < ypixels;
}

/* Scale a display coordinate to pixels for the display's scale. */
static int
to_pixel(int v)
{
    if (scale == 2)
        return v >> 1;      /* the common case */
    return scale > 1 ? v / scale : v;
}

/*
 * Stamp pixel (x, sy) for a plot at step now: the per-pixel work shared
 * by intensify() and display_line(). sy is in screen order (top row
 * first), and the caller has checked that the pixel is on the display.
 * The caller also records the plot in any_lit and last_lit_step.
 */
static inline void
stamp_pixel(int x, int sy, uint32_t now, int level, int color)
{
    sim_atomic_u32_t *sp = stamps + (size_t)sy * (size_t)xpixels + x;
    uint32_t old = sim_atomic_u32_get_explicit(
        sp, SIM_ATOMIC_RELAXED);
    uint32_t stamp;

    /*
     * A point plotted again "recently" (within 7 steps, the old TTL >=
     * 2/3 of MAXTTL), in the same color and at the same or a brighter
     * level, is drawn one level brighter.
     *
     * A point already brightened from this level (stored level == level
     * + 1) also stays brightened. The original rule bumped only when the
     * new level was >= the stored one, so a point refreshed at level L
     * alternated L, L+1, L, L+1 on every refresh. The old code synced the
     * window to the simulator thread, which always sampled the same phase
     * of that cycle and hid it. display_frame() samples at arbitrary
     * moments, so it showed a random mix of the two levels, visible as
     * flicker on the VT11, and every plot changed its stamp and dirtied
     * its tile. With this rule a refreshed point settles at L+1 and its
     * stamp changes only once per step.
     */
    if (old != 0 &&
        step_age(now, STAMP_STEP(old)) <= MAXTTL - MAXTTL*2/3 &&
        (int)STAMP_COLOR(old) == color &&
        level < MAXLEVEL &&
        (level >= (int)STAMP_LEVEL(old) || (int)STAMP_LEVEL(old) == level + 1))
        level++;

    /*
     * this allows a dim beam to suck light out of
     * a recently drawn bright spot!!
     */
    stamp = STAMP(now, level, color);   /* save color even if monochrome */
    if (stamp != old) {
        sim_atomic_u32_put_explicit(
            sp, stamp, SIM_ATOMIC_RELAXED);
        mark_dirty(x, sy);
    }
}

/* Plot pixel (x, y), (0,0) at the lower left; off-display pixels are
   ignored. */
static int
intensify(int x,            /* 0..xpixels */
      int y,                /* 0..ypixels */
      int level,            /* 0..MAXLEVEL */
      int color)            /* for VR20! 0 or 1 */
{
    uint32_t now;

    if (!in_frame(x, y))
        return 0;           /* limit to display */

    now = sim_atomic_u32_get_explicit(&now_step, SIM_ATOMIC_RELAXED);
    stamp_pixel(x, ypixels - 1 - y, now, level, color);
    any_lit = true;
    last_lit_step = now;
    return 0;               /* no bleeding for now */
}

int
display_point(int x,        /* 0..xpixels (unscaled) */
          int y,            /* 0..ypixels (unscaled) */
          int level,        /* DISPLAY_INT_xxx */
          int color)        /* for VR20! 0 or 1 */
{
    long lx, ly;

    if (!initialized && !display_init(DISPLAY_TYPE, PIX_SCALE, NULL))
        return 0;

    /* scale x and y to the displayed number of pixels */
    x = to_pixel(x);
    y = to_pixel(y);

#if DISPLAY_INT_MIN > 0
    level -= DISPLAY_INT_MIN;       /* make zero based */
#endif
    intensify(x, y, level, color);
    /* no bleeding for now (used to recurse for neighbor points) */

    if (ws_lp_x == -1 || ws_lp_y == -1)
        return 0;

    lx = x - ws_lp_x;
    ly = y - ws_lp_y;
    return lx*lx + ly*ly <= scaled_pen_radius_squared;
} /* display_point */

#define ABS(_X) ((_X) >= 0 ? (_X) : -(_X))
#define SIGN(_X) ((_X) >= 0 ? 1 : -1)

/*
 * Draw a line from (x1, y1) to (x2, y2), both ends included, with
 * Bresenham's algorithm, in color 0. Lines do not test the light pen.
 *
 * This is the fast path for vector displays. The ends are scaled to
 * pixels once, and the step clock is read once, and then each pixel is
 * stamped directly with stamp_pixel(). The line used to pass every point
 * through display_point(), which scaled, range-checked and re-read the
 * step clock for each one; at reduced resolution it also plotted each
 * pixel several times. A line whose ends are both on the display lies
 * on it, so only a line with an end off the display checks its pixels.
 *
 * Because the ends are scaled first, a line at reduced resolution is
 * stepped in pixels rather than in display coordinates, and may differ
 * by a pixel from the old path. At full resolution the pixels are the
 * same.
 */
void
display_line(int x1,        /* 0..xpixels (unscaled) */
          int y1,           /* 0..ypixels (unscaled) */
          int x2,           /* 0..xpixels (unscaled) */
          int y2,           /* 0..ypixels (unscaled) */
          int level)        /* DISPLAY_INT_xxx */
{
    int dx, dy, ix, iy, err;
    bool inside, plotted = false;
    uint32_t now;

    if (!initialized && !display_init(DISPLAY_TYPE, PIX_SCALE, NULL))
        return;

    x1 = to_pixel(x1);
    y1 = to_pixel(y1);
    x2 = to_pixel(x2);
    y2 = to_pixel(y2);
#if DISPLAY_INT_MIN > 0
    level -= DISPLAY_INT_MIN;       /* make zero based */
#endif

    now = sim_atomic_u32_get_explicit(&now_step, SIM_ATOMIC_RELAXED);
    inside = in_frame(x1, y1) && in_frame(x2, y2);
    dx = x2 - x1;
    dy = y2 - y1;
    ix = SIGN(dx);
    iy = SIGN(dy);
    dx = ABS(dx);
    dy = ABS(dy);

    if (dx > dy) {                  /* shallow: one pixel per column */
        for (err = dy / 2;; x1 += ix) {
            if (inside || in_frame(x1, y1)) {
                stamp_pixel(x1, ypixels - 1 - y1, now, level, 0);
                plotted = true;
            }
            if (x1 == x2)
                break;
            if (err > 0) {
                y1 += iy;
                err -= dx;
            }
            err += dy;
        }
    } else {                        /* steep: one pixel per row */
        for (err = dx / 2;; y1 += iy) {
            if (inside || in_frame(x1, y1)) {
                stamp_pixel(x1, ypixels - 1 - y1, now, level, 0);
                plotted = true;
            }
            if (y1 == y2)
                break;
            if (err > 0) {
                x1 += ix;
                err -= dy;
            }
            err += dx;
        }
    }

    if (plotted) {
        any_lit = true;
        last_lit_step = now;
    }
} /* display_line */

/*
 * calculate decay color table for a phosphor mixture
 * must be called AFTER refresh_rate initialized!
 */
static void
phosphor_init(struct phosphor *phosphors, int nphosphors, int color)
{
    int ttl;
    int level;
    uint32_t black = ws_color_rgb(0, 0, 0);

    for (level = 0; level < NLEVELS; level++)
        colors[color][level][0] = black;

    /* for each display ttl level; newest to oldest */
    for (ttl = NTTL-1; ttl > 0; ttl--) {
        struct phosphor *pp;
        double rr, rg, rb;  /* real values */

        /* fractional seconds */
        double t = ((double)(NTTL-1-ttl))/refresh_rate;

        int ilevel;         /* intensity levels */
        int p;

        /* sum over all phosphors in mixture */
        rr = rg = rb = 0.0;
        for (pp = phosphors, p = 0; p < nphosphors; pp++, p++) {
            double decay = pow(pp->level, t/pp->t_level);

            rr += decay * pp->red;
            rg += decay * pp->green;
            rb += decay * pp->blue;
            }

        /* scale for brightness for each intensity level */
        for (ilevel = MAXLEVEL; ilevel >= 0; ilevel--) {
             int r, g, b;

             /*
              * convert to 16-bit integer; clamp at 16 bits.
              * this allows the sum of brightness factors across phosphors
              * for each of R G and B to be greater than 1.0
              */

             r = (int)(rr * level_scale[ilevel] * 0xffff);
             if (r > 0xffff) r = 0xffff;

             g = (int)(rg * level_scale[ilevel] * 0xffff);
             if (g > 0xffff) g = 0xffff;

             b = (int)(rb * level_scale[ilevel] * 0xffff);
             if (b > 0xffff) b = 0xffff;

             colors[color][ilevel][ttl] = ws_color_rgb(r, g, b);
        } /* for each intensity level */
    } /* for each TTL */
} /* phosphor_init */

static struct display *
find_type(enum display_type type)
{
    size_t i;
    struct display *dp;

    for (i = 0, dp = displays; i < ELEMENTS(displays); i++, dp++)
        if (dp->type == type)
            return dp;
    return NULL;
}

/* Free the stamps and tile tables (any of them may be NULL). */
static void
free_tiles(void)
{
    if (tile_pts != NULL) {
        for (int tile = 0; tile < xtiles * ytiles; tile++)
            tile_release(tile);
    }
    free(tile_pts);
    tile_pts = NULL;
    free(stamps);
    free(tile_dirty);
    free(active);
    free(active_slot);
    free(tile_stale);
    stamps = NULL;
    tile_dirty = NULL;
    active = active_slot = NULL;
    tile_stale = NULL;
    nactive = 0;
}

/*
 * Allocate dark stamps and empty tile tables for xpixels by ypixels,
 * and restart the step clock. Returns false if out of memory.
 */
static bool
alloc_tiles(void)
{
    size_t npixels = (size_t)xpixels * (size_t)ypixels;
    size_t ntiles;
    size_t i;

    xtiles = (xpixels + TILE_SIZE - 1) / TILE_SIZE;
    ytiles = (ypixels + TILE_SIZE - 1) / TILE_SIZE;
    ntiles = (size_t)xtiles * (size_t)ytiles;

    stamps = calloc(npixels, sizeof(*stamps));
    tile_dirty = calloc(ntiles, sizeof(*tile_dirty));
    active = calloc(ntiles, sizeof(*active));
    active_slot = calloc(ntiles, sizeof(*active_slot));
    tile_stale = calloc(ntiles, sizeof(*tile_stale));
    tile_pts = calloc(ntiles, sizeof(*tile_pts));
    if (!stamps || !tile_dirty || !active || !active_slot || !tile_stale || !tile_pts) {
        free_tiles();
        return false;
        }
    for (i = 0; i < npixels; i++)
        sim_atomic_u32_init(&stamps[i]);
    for (i = 0; i < ntiles; i++) {
        sim_atomic_u8_init(&tile_dirty[i]);
        active_slot[i] = -1;
        }
    nactive = 0;
    sim_atomic_u32_put(&now_step, 0);
    drawn_step = 0;
    step_elapsed = 0;
    any_lit = false;
    last_lit_step = 0;
    return true;
}

int
display_init(enum display_type type, int sf, struct DEVICE *dptr)
{
    static int init_failed = 0;
    struct display *dp;
    int half_life;
    int i;

    if (initialized) {
        /* cannot change type once started */
        /* XXX say something???? */
        return type == display_type;
        }

    if (init_failed)
        return 0;               /* avoid thrashing */

    init_failed = 1;            /* assume the worst */
    dp = find_type(type);
    if (!dp) {
        fprintf(stderr, "Unknown display type %d\r\n", (int)type);
        goto failed;
        }

    display_type = type;
    scale = sf;

    xpoints = dp->xpoints;
    ypoints = dp->ypoints;

    /* increase scale factor if won't fit on desktop? */
    xpixels = xpoints / scale;
    ypixels = ypoints / scale;

    /* set default pen radius now that scale is set */
    display_lp_radius(PEN_RADIUS);

    /*
     * use function to calculate from looking at avg (max?)
     * of phosphor half lives???
     */
#define COLOR_HALF_LIFE(C) ((C)->half_life)

    half_life = COLOR_HALF_LIFE(dp->color0);
    if (dp->color1) {
        if (dp->color1->half_life > half_life)
            half_life = COLOR_HALF_LIFE(dp->color1);
        }

    /* before phosphor_init; */
    refresh_rate = (1000000*LEVELS_PER_HALFLIFE)/half_life;
    refresh_interval = 1000000/DELAY_UNIT/refresh_rate;

    /*
     * sanity check refresh_interval
     * calculating/selecting DELAY_UNIT at runtime might avoid this!
     */

    /* must be non-zero; interval of 1 means all pixels will age at once! */
    if (refresh_interval < 1) {
        /* decrease DELAY_UNIT? */
        fprintf(stderr, "NOTE! refresh_interval too small: %d\r\n",
                        refresh_interval);

        /* dunno if this is a good idea, but might be better than dying */
        refresh_interval = 1;
        }

    /*
     * before phosphor_init;
     * set up relative brightness of display intensity levels
     * (could differ for different hardware)
     *
     * linear for now.  boost factor insures low intensities are visible
     */
#define BOOST 5
    for (i = 0; i < NLEVELS; i++)
        level_scale[i] = ((float)i+1+BOOST)/(NLEVELS+BOOST);

    if (!alloc_tiles())
        goto failed;

    if (!ws_init(dp->name, xpixels, ypixels, dptr))
        goto failed;
    use_plot = ws_can_plot();

    phosphor_init(dp->color0->phosphors, dp->color0->nphosphors, 0);

    if (dp->color1)
        phosphor_init(dp->color1->phosphors, dp->color1->nphosphors, 1);

    if (!ws_set_frame_callback(FRAME_MS, display_frame, NULL)) {
        ws_shutdown();
        goto failed;
        }

    initialized = 1;
    init_failed = 0;            /* hey, we made it! */
    device = dptr;
    return 1;

 failed:
    free_tiles();
    fprintf(stderr, "Display initialization failed\r\n");
    return 0;
}

void
display_close(struct DEVICE *dptr)
{
    if (!initialized)
        return;

    if (device != dptr)
        return;

    /* Stop display_frame() before freeing what it uses. */
    ws_set_frame_callback(FRAME_MS, NULL, NULL);
    ws_shutdown();
    free_tiles();

    initialized = 0;
    device = NULL;
}

void
display_reset(void)
{
    /* XXX tear down window? just clear it? */
}

/* Collect window system input now (display_frame() does the drawing). */
void
display_sync(void)
{
    ws_poll (0);
}

void
display_beep(void)
{
    ws_beep();
}

int
display_xpoints(void)
{
    return xpoints;
}

int
display_ypoints(void)
{
    return ypoints;
}

int
display_scale(void)
{
    return scale;
}

/*
 * handle keyboard events
 *
 * data switches: bit toggled on key up, all cleared on space
 * enough for PDP-1/4/7/9/15 (for munching squares!):
 * 123 456 789 qwe rty uio
 *
 * second set of 18 for PDP-6/10, IBM7xxx (shifted versions of above):
 * !@# $%^ &*( QWE RTY UIO
 *
 */
unsigned long spacewar_switches = 0;

uchar_t display_last_char;

/* here from window system */
void
display_keydown(int k)
{
    switch (k) {
/* handle spacewar switches: see display.h for copious commentary */
#define SWSW(LC,UC,BIT,POS36,FUNC36) \
    case LC: case UC: spacewar_switches |= BIT; return;
    SPACEWAR_SWITCHES
#undef SWSW
    default: return;
    }
}

/* here from window system */
void
display_keyup(int k)
{
    unsigned long test_switches, test_switches2;

    cpu_get_switches(&test_switches, &test_switches2);
    switch (k) {
/* handle spacewar switches: see display.h for copious commentary */
#define SWSW(LC,UC,BIT,POS36,NAME36) \
    case LC: case UC: spacewar_switches &= ~BIT; return;

    SPACEWAR_SWITCHES
#undef SWSW

    case '1': test_switches ^= 1<<17; break;
    case '2': test_switches ^= 1<<16; break;
    case '3': test_switches ^= 1<<15; break;

    case '4': test_switches ^= 1<<14; break;
    case '5': test_switches ^= 1<<13; break;
    case '6': test_switches ^= 1<<12; break;

    case '7': test_switches ^= 1<<11; break;
    case '8': test_switches ^= 1<<10; break;
    case '9': test_switches ^= 1<<9; break;

    case 'q': test_switches ^= 1<<8; break;
    case 'w': test_switches ^= 1<<7; break;
    case 'e': test_switches ^= 1<<6; break;

    case 'r': test_switches ^= 1<<5; break;
    case 't': test_switches ^= 1<<4; break;
    case 'y': test_switches ^= 1<<3; break;

    case 'u': test_switches ^= 1<<2; break;
    case 'i': test_switches ^= 1<<1; break;
    case 'o': test_switches ^= 1; break;

    /* second set of 18 switches */
    case '!': test_switches2 ^= 1<<17; break;
    case '@': test_switches2 ^= 1<<16; break;
    case '#': test_switches2 ^= 1<<15; break;

    case '$': test_switches2 ^= 1<<14; break;
    case '%': test_switches2 ^= 1<<13; break;
    case '^': test_switches2 ^= 1<<12; break;

    case '&': test_switches2 ^= 1<<11; break;
    case '*': test_switches2 ^= 1<<10; break;
    case '(': test_switches2 ^= 1<<9; break;

    case 'Q': test_switches2 ^= 1<<8; break;
    case 'W': test_switches2 ^= 1<<7; break;
    case 'E': test_switches2 ^= 1<<6; break;

    case 'R': test_switches2 ^= 1<<5; break;
    case 'T': test_switches2 ^= 1<<4; break;
    case 'Y': test_switches2 ^= 1<<3; break;

    case 'U': test_switches2 ^= 1<<2; break;
    case 'I': test_switches2 ^= 1<<1; break;
    case 'O': test_switches2 ^= 1; break;

    case ' ': test_switches = test_switches2 = 0; break;
    default: return;
    }
    cpu_set_switches(test_switches, test_switches2);
}
