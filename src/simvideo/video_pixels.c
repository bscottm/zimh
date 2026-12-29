/* video_pixels.c: frame buffer drawing, clipping, blending, dirty rectangles */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "video_pixels.h"

/* a * b / 255, rounded down, for a and b in [0, 255]. Exact when either
   is 0 or 255. Rounding down (as SDL's software renderer does) lets a
   frame faded again and again with translucent black reach black;
   rounding to nearest would leave it stuck at a dim gray. */
static uint32_t mul255(uint32_t a, uint32_t b)
{
    return a * b / 255;
}

static uint32_t min255(uint32_t v)
{
    return v > 255 ? 255 : v;
}

/* Channel c (0 = blue, 8 = green, 16 = red, 24 = alpha) of pixel p. */
static uint32_t channel(uint32_t p, int c)
{
    return (p >> c) & 0xff;
}

uint32_t vid_blend_pixel(uint32_t dst, uint32_t src, vid_blend_t mode)
{
    uint32_t sa = channel(src, 24), da = channel(dst, 24);
    uint32_t out_a, out = 0;
    int c;

    switch (mode) {
    case VID_BLEND_BLEND:
        out_a = min255(sa + mul255(da, 255 - sa));
        for (c = 0; c < 24; c += 8)
            out |= min255(mul255(channel(src, c), sa) + mul255(channel(dst, c), 255 - sa)) << c;
        break;
    case VID_BLEND_ADD:
        out_a = da;
        for (c = 0; c < 24; c += 8)
            out |= min255(mul255(channel(src, c), sa) + channel(dst, c)) << c;
        break;
    case VID_BLEND_MOD:
        out_a = da;
        for (c = 0; c < 24; c += 8)
            out |= mul255(channel(src, c), channel(dst, c)) << c;
        break;
    case VID_BLEND_NONE:
    default:
        return src;
    }
    return out | (out_a << 24);
}

bool vid_rect_is_empty(vid_rect_t r)
{
    return r.w <= 0 || r.h <= 0;
}

void vid_rect_union(vid_rect_t *acc, vid_rect_t r)
{
    int x1, y1;

    if (vid_rect_is_empty(r))
        return;
    if (vid_rect_is_empty(*acc)) {
        *acc = r;
        return;
    }
    x1 = (acc->x + acc->w > r.x + r.w) ? acc->x + acc->w : r.x + r.w;
    y1 = (acc->y + acc->h > r.y + r.h) ? acc->y + acc->h : r.y + r.h;
    if (r.x < acc->x)
        acc->x = r.x;
    if (r.y < acc->y)
        acc->y = r.y;
    acc->w = x1 - acc->x;
    acc->h = y1 - acc->y;
}

/* Clip the span [*start, *start + *len) to [0, limit); *skip is how far
   the span's start moved. Returns false if nothing is left. Computed in 64
   bits so no input can overflow. */
static bool clip_span(int limit, int *start, int *len, int *skip)
{
    int64_t lo = *start, hi = (int64_t)*start + *len;

    if (lo < 0)
        lo = 0;
    if (hi > limit)
        hi = limit;
    if (*len <= 0 || hi <= lo)
        return false;
    *skip = (int)(lo - *start);
    *start = (int)lo;
    *len = (int)(hi - lo);
    return true;
}

bool vid_clip_draw(int frame_w, int frame_h, vid_rect_t *r, int *src_x, int *src_y)
{
    return clip_span(frame_w, &r->x, &r->w, src_x) && clip_span(frame_h, &r->y, &r->h, src_y);
}

void vid_blit(uint32_t *frame, int frame_w, vid_rect_t r, const uint32_t *src, int src_pitch, vid_blend_t mode)
{
    int x, y;

    for (y = 0; y < r.h; y++) {
        uint32_t *dst = frame + (size_t)(r.y + y) * frame_w + r.x;
        const uint32_t *row = src + (size_t)y * src_pitch;

        if (mode == VID_BLEND_NONE)
            memcpy(dst, row, (size_t)r.w * sizeof(*dst));
        else
            for (x = 0; x < r.w; x++)
                dst[x] = vid_blend_pixel(dst[x], row[x], mode);
    }
}

void vid_fill(uint32_t *pixels, size_t count, uint32_t color)
{
    size_t i;

    for (i = 0; i < count; i++)
        pixels[i] = color;
}
