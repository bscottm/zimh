/* video_pixels.h: frame buffer drawing, clipping, blending, dirty rectangles */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Pure frame buffer operations for the video layer: no SDL, no simulator
 * types. Each video window keeps one persistent ARGB8888 frame buffer.
 * Simulator threads draw rectangles into it (clipped to the frame, and
 * blended in software for windows with an alpha mode), and the union of
 * everything drawn since the last upload is the dirty rectangle that the
 * SDL thread copies to the window's texture.
 *
 * Pixels are 32-bit values 0xAARRGGBB, whatever the host byte order.
 */

#ifndef VIDEO_PIXELS_H_
#    define VIDEO_PIXELS_H_ 1

#    include <stdbool.h>
#    include <stddef.h>
#    include <stdint.h>

#    include "video_geometry.h"

/* How a drawn pixel combines with the frame's pixel; the same formulas
   as SDL's blend modes of the same names. */
typedef enum vid_blend {
    VID_BLEND_NONE,  /* dst = src */
    VID_BLEND_BLEND, /* dst = src * srcA + dst * (1 - srcA), alpha too */
    VID_BLEND_ADD,   /* dst = src * srcA + dst, alpha kept */
    VID_BLEND_MOD    /* dst = src * dst, alpha kept */
} vid_blend_t;

/* Opaque black: what a frame holds before anything is drawn. */
#    define VID_PIXEL_BLACK 0xff000000u

/* Combine one source pixel with one frame pixel. */
uint32_t vid_blend_pixel(uint32_t dst, uint32_t src, vid_blend_t mode);

/* True if r covers no pixels. */
bool vid_rect_is_empty(vid_rect_t r);

/* Grow *acc to also cover r. An empty *acc becomes r; an empty r leaves
 *acc alone. */
void vid_rect_union(vid_rect_t *acc, vid_rect_t r);

/*
 * Clip a rectangle drawn at *r into a frame_w x frame_h frame. On return
 * *r is the part inside the frame, and (*src_x, *src_y) is where that part
 * starts in the drawn rectangle's own pixels. Returns false, with *r
 * unspecified, if nothing of it is inside the frame.
 */
bool vid_clip_draw(int frame_w, int frame_h, vid_rect_t *r, int *src_x, int *src_y);

/*
 * Draw src into frame at r, which must lie inside the frame (see
 * vid_clip_draw()). frame is frame_w pixels wide; src points at the pixel
 * that lands on r's top-left corner, and its rows are src_pitch pixels
 * apart.
 */
void vid_blit(uint32_t *frame, int frame_w, vid_rect_t r, const uint32_t *src, int src_pitch, vid_blend_t mode);

/* Fill count pixels with color. */
void vid_fill(uint32_t *pixels, size_t count, uint32_t color);

#endif
