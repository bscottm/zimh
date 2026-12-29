/* video_geometry.h: window fitting, letterboxing and mouse mapping */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Pure window-geometry arithmetic for the video layer: no SDL, no
 * simulator types. The SDL adapter in sim_video.c gathers the inputs
 * (window position and size, decoration sizes, the screen's usable
 * bounds, the renderer's output size) and applies the results.
 *
 * Three coordinate systems are involved:
 *
 * - native: the simulator's frame buffer, native_w x native_h pixels.
 * - window: SDL window coordinates (points), used by mouse events and
 *   mouse warps.
 * - output: renderer pixels. Equal to window coordinates except on HiDPI
 *   displays, where one point covers several pixels.
 *
 * The frame is drawn into the letterbox: the largest rectangle with the
 * native aspect ratio centered in the output (or the whole output when the
 * simulator asks to stretch).
 */

#ifndef VIDEO_GEOMETRY_H_
#    define VIDEO_GEOMETRY_H_ 1

#    include <stdbool.h>

/* A rectangle: top-left corner, width and height. */
typedef struct vid_rect {
    int x, y;
    int w, h;
} vid_rect_t;

/* Window decoration (title bar, frame) sizes around the client area. */
typedef struct vid_borders {
    int top, left, bottom, right;
} vid_borders_t;

/* Where and how large a window's client area should be. */
typedef struct vid_fit {
    vid_rect_t client; /* client area: position and size */
    bool shrunk;       /* client is smaller than the native frame */
    bool moved;        /* client position differs from the current one */
} vid_fit_t;

/* How a native frame is shown in a window, for coordinate mapping. */
typedef struct vid_view {
    int native_w, native_h; /* frame buffer size */
    int window_w, window_h; /* window client size, in points */
    int output_w, output_h; /* renderer output size, in pixels */
    bool stretch;           /* fill the output, ignoring aspect */
} vid_view_t;

/*
 * Fit a window whose client area shows a native_w x native_h frame onto
 * the usable area of a screen (the screen minus task bars, docks and menu
 * bars, as reported by the window system), including the window's
 * decorations.
 *
 * current is the client area's current position (its size is ignored;
 * the client is sized from the native frame). borders are the decoration
 * sizes; negative values are treated as zero.
 *
 * - The client is never larger than the native frame (no upscaling).
 * - If the frame plus decorations does not fit, the client is shrunk,
 *   preserving the native aspect ratio (the longer dimension may be up to
 *   one pixel short of exact), and centered in the usable area.
 * - Otherwise the client keeps its native size and is moved only as far
 *   as needed to bring the whole window, decorations included, inside
 *   the usable area.
 *
 * Invalid input (a non-positive native size or usable area) returns the
 * current rectangle unchanged with shrunk and moved false. The client
 * size is always at least 1x1; if the decorations alone exceed the
 * usable area, the 1x1 client cannot be kept inside it.
 */
vid_fit_t vid_fit_window(int native_w, int native_h, vid_rect_t current, vid_borders_t borders, vid_rect_t usable);

/* Client width as a whole percentage of the native width (rounded down);
   100 when the client is not shrunk or native_w is not positive. */
int vid_fit_percent(const vid_fit_t *fit, int native_w);

/*
 * The rectangle, in output pixels, that a native_w x native_h frame is
 * drawn into within an out_w x out_h output: the largest rectangle with
 * the native aspect ratio, centered, or the whole output if stretch is
 * true. Sizes are truncated toward zero. Any non-positive size gives the
 * whole output.
 */
vid_rect_t vid_letterbox(int native_w, int native_h, int out_w, int out_h, bool stretch);

/*
 * Map a window position (points, as in mouse events) to the native pixel
 * under the center of that point. Positions in the letterbox bars or outside the window clamp
 * to the nearest edge pixel. A view with any non-positive size maps the
 * position unchanged.
 */
void vid_window_to_native(const vid_view_t *view, int wx, int wy, int *nx, int *ny);

/*
 * Map a native pixel to the window position (points) of its center, for
 * mouse warps. Native coordinates outside the frame are clamped to it
 * first. The inverse of vid_window_to_native() up to rounding: when the
 * letterbox is at least as large as the frame, mapping the result back
 * gives the same native pixel; when it is smaller, one window point
 * covers several native pixels and mapping back gives one of the pixels
 * under that point. A view with any non-positive size maps the position
 * unchanged.
 */
void vid_native_to_window(const vid_view_t *view, int nx, int ny, int *wx, int *wy);

#endif /* VIDEO_GEOMETRY_H_ */
