/* video_frame.h: frame pacing and step clocks for the video event loop */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Pure timing arithmetic for the SDL event loop: no SDL. Times are
 * millisecond tick counts (SDL_GetTicks()) that wrap around every 49.7
 * days; every comparison here is wraparound-safe for intervals shorter
 * than 24.8 days.
 *
 * The loop sleeps until the earliest deadline among its windows:
 *
 * - Frame pacing: a refreshed window is presented at once if its last
 *   present was at least a frame period ago, otherwise when the period
 *   is up. Refreshes in between fold into that one present, so a
 *   simulator refreshing thousands of times a second costs one present
 *   per frame.
 * - Step clocks: a window with a frame callback has the callback run
 *   every period on the SDL thread.
 */

#ifndef VIDEO_FRAME_H_
#    define VIDEO_FRAME_H_ 1

#    include <stdbool.h>
#    include <stdint.h>

/* The shortest time between two presents of one window: 60 per second. */
#    define VID_FRAME_PERIOD_MS 16u

/* True once now has reached deadline. */
bool vid_ms_reached(uint32_t deadline, uint32_t now);

/* Milliseconds from now until deadline; 0 if it has been reached. */
uint32_t vid_ms_until(uint32_t deadline, uint32_t now);

/* A deadline that repeats every period_ms. */
typedef struct vid_clock {
    uint32_t period_ms;
    uint32_t next_ms; /* the next deadline */
} vid_clock_t;

/* Start c with its first deadline one period after now. */
void vid_clock_start(vid_clock_t *c, uint32_t period_ms, uint32_t now);

/*
 * If c's deadline has been reached, move it on by one period and return
 * true. A clock more than a period behind (the loop was busy, or the
 * machine slept) skips the missed deadlines rather than firing in a
 * burst: its next deadline becomes one period after now.
 */
bool vid_clock_tick(vid_clock_t *c, uint32_t now);

/* Milliseconds from now until c's deadline; 0 if it has been reached. */
uint32_t vid_clock_wait(const vid_clock_t *c, uint32_t now);

/*
 * Fold a deadline that is wait_ms away into the loop's sleep time *sleep,
 * where -1 means "no deadline: sleep until an event arrives". Keeps the
 * shorter of the two.
 */
void vid_sleep_until(int *sleep, uint32_t wait_ms);

#endif
