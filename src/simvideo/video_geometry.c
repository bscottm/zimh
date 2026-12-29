/* video_geometry.c: window fitting, letterboxing and mouse mapping */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <stdbool.h>
#include <stdint.h>

#include "video_geometry.h"

/* Clamp v into [lo, hi]; lo wins if the range is empty. */
static int clamp_int(int v, int lo, int hi)
{
    if (v > hi)
        v = hi;
    if (v < lo)
        v = lo;
    return v;
}

/* Treat a negative decoration size (an unknown or failed query) as 0. */
static int border_size(int b)
{
    return b < 0 ? 0 : b;
}

vid_fit_t vid_fit_window(int native_w, int native_h, vid_rect_t current, vid_borders_t borders, vid_rect_t usable)
{
    vid_fit_t fit = {current, false, false};

    if (native_w <= 0 || native_h <= 0 || usable.w <= 0 || usable.h <= 0)
        return fit;

    int top = border_size(borders.top);
    int left = border_size(borders.left);
    int bottom = border_size(borders.bottom);
    int right = border_size(borders.right);

    /* Room for the client area once the decorations are accounted for. */
    int avail_w = usable.w - left - right;
    int avail_h = usable.h - top - bottom;
    if (avail_w < 1)
        avail_w = 1;
    if (avail_h < 1)
        avail_h = 1;

    int w = native_w;
    int h = native_h;
    if (w > avail_w || h > avail_h) {
        /* Scale by the tighter ratio, avail_w/native_w or avail_h/native_h,
           compared exactly in 64-bit integers. */
        if ((int64_t)avail_w * native_h <= (int64_t)avail_h * native_w) {
            w = avail_w;
            h = (int)((int64_t)avail_w * native_h / native_w);
        } else {
            h = avail_h;
            w = (int)((int64_t)avail_h * native_w / native_h);
        }
        if (w < 1)
            w = 1;
        if (h < 1)
            h = 1;
        fit.shrunk = true;
    }

    int min_x = usable.x + left;
    int min_y = usable.y + top;
    if (fit.shrunk) {
        fit.client.x = min_x + (avail_w - w) / 2;
        fit.client.y = min_y + (avail_h - h) / 2;
    } else {
        int max_x = usable.x + usable.w - right - w;
        int max_y = usable.y + usable.h - bottom - h;
        fit.client.x = clamp_int(current.x, min_x, max_x);
        fit.client.y = clamp_int(current.y, min_y, max_y);
    }
    fit.client.w = w;
    fit.client.h = h;
    fit.moved = fit.client.x != current.x || fit.client.y != current.y;
    return fit;
}

int vid_fit_percent(const vid_fit_t *fit, int native_w)
{
    if (!fit->shrunk || native_w <= 0)
        return 100;
    return (int)((int64_t)fit->client.w * 100 / native_w);
}

vid_rect_t vid_letterbox(int native_w, int native_h, int out_w, int out_h, bool stretch)
{
    vid_rect_t r = {0, 0, out_w, out_h};

    if (stretch || native_w <= 0 || native_h <= 0 || out_w <= 0 || out_h <= 0)
        return r;

    /* out_h/native_h < out_w/native_w: height-limited, bars left and
       right; otherwise width-limited, bars top and bottom. */
    if ((int64_t)out_h * native_w < (int64_t)out_w * native_h) {
        r.w = (int)((int64_t)native_w * out_h / native_h);
        r.x = (out_w - r.w) / 2;
    } else {
        r.h = (int)((int64_t)native_h * out_w / native_w);
        r.y = (out_h - r.h) / 2;
    }
    return r;
}

/* True if every size in the view is positive. */
static bool view_is_valid(const vid_view_t *v)
{
    return v->native_w > 0 && v->native_h > 0 && v->window_w > 0 && v->window_h > 0 && v->output_w > 0 &&
           v->output_h > 0;
}

/* Floor division for a possibly negative numerator, positive divisor. */
static int64_t floor_div(int64_t num, int64_t den)
{
    int64_t q = num / den;
    if ((num % den != 0) && (num < 0))
        q--;
    return q;
}

/* Map one axis from a window point to the native pixel under the point's
   center: ((w + 1/2) * output / window - box_pos) * native / box_len.
   Sampling the center, rather than the leading edge, makes this the
   exact inverse of axis_to_window() whenever a native pixel spans at
   least one point. */
static int axis_to_native(int w, int window, int output, int box_pos, int box_len, int native)
{
    if (box_len <= 0)
        return 0;
    int64_t num = ((2 * (int64_t)w + 1) * output - (int64_t)2 * box_pos * window) * native;
    int64_t n = floor_div(num, (int64_t)2 * window * box_len);
    if (n < 0)
        n = 0;
    if (n > native - 1)
        n = native - 1;
    return (int)n;
}

/* Map one axis from a native pixel index to the window point of its
   center: (box_pos + (n + 1/2) * box_len / native) * window / output. */
static int axis_to_window(int n, int window, int output, int box_pos, int box_len, int native)
{
    n = clamp_int(n, 0, native - 1);
    int64_t num = ((int64_t)2 * box_pos * native + (int64_t)(2 * (int64_t)n + 1) * box_len) * window;
    int64_t den = (int64_t)2 * native * output;
    return (int)floor_div(num, den);
}

void vid_window_to_native(const vid_view_t *view, int wx, int wy, int *nx, int *ny)
{
    if (!view_is_valid(view)) {
        *nx = wx;
        *ny = wy;
        return;
    }
    vid_rect_t box = vid_letterbox(view->native_w, view->native_h, view->output_w, view->output_h, view->stretch);
    *nx = axis_to_native(wx, view->window_w, view->output_w, box.x, box.w, view->native_w);
    *ny = axis_to_native(wy, view->window_h, view->output_h, box.y, box.h, view->native_h);
}

void vid_native_to_window(const vid_view_t *view, int nx, int ny, int *wx, int *wy)
{
    if (!view_is_valid(view)) {
        *wx = nx;
        *wy = ny;
        return;
    }
    vid_rect_t box = vid_letterbox(view->native_w, view->native_h, view->output_w, view->output_h, view->stretch);
    *wx = axis_to_window(nx, view->window_w, view->output_w, box.x, box.w, view->native_w);
    *wy = axis_to_window(ny, view->window_h, view->output_h, box.y, box.h, view->native_h);
}
