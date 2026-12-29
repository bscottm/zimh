/* video_frame.c: frame pacing and step clocks for the video event loop */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <limits.h>
#include <stdbool.h>
#include <stdint.h>

#include "video_frame.h"

bool vid_ms_reached(uint32_t deadline, uint32_t now)
{
    return (int32_t)(now - deadline) >= 0;
}

uint32_t vid_ms_until(uint32_t deadline, uint32_t now)
{
    return vid_ms_reached(deadline, now) ? 0 : deadline - now;
}

void vid_clock_start(vid_clock_t *c, uint32_t period_ms, uint32_t now)
{
    c->period_ms = period_ms;
    c->next_ms = now + period_ms;
}

bool vid_clock_tick(vid_clock_t *c, uint32_t now)
{
    if (!vid_ms_reached(c->next_ms, now))
        return false;
    c->next_ms += c->period_ms;
    if (vid_ms_reached(c->next_ms, now)) /* missed more than one */
        c->next_ms = now + c->period_ms;
    return true;
}

uint32_t vid_clock_wait(const vid_clock_t *c, uint32_t now)
{
    return vid_ms_until(c->next_ms, now);
}

void vid_sleep_until(int *sleep, uint32_t wait_ms)
{
    int wait = (wait_ms > INT_MAX) ? INT_MAX : (int)wait_ms;

    if (*sleep < 0 || wait < *sleep)
        *sleep = wait;
}
