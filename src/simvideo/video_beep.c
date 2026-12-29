/* video_beep.c: the console beep as a sample-by-sample state machine */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "video_beep.h"

void vid_beep_init(vid_beep_t *b, const int16_t *tone, size_t tone_len, size_t gap_len, unsigned max_pending)
{
    memset(b, 0, sizeof(*b));
    b->state = VID_BEEP_IDLE;
    b->tone = tone;
    b->tone_len = tone_len;
    b->gap_len = gap_len;
    b->max_pending = max_pending;
}

bool vid_beep_request(vid_beep_t *b)
{
    switch (b->state) {
    case VID_BEEP_IDLE:
        b->state = VID_BEEP_START;
        return true;
    case VID_BEEP_DONE: /* audio still running: just go again */
        b->state = VID_BEEP_START;
        return false;
    default:
        if (b->pending < b->max_pending)
            b->pending++;
        return false;
    }
}

/* Copy up to *n samples from src (or silence if src is NULL) out of a
   segment of seg_len samples, from position b->pos. Advances out, n and
   b->pos. Returns true when the segment is finished. */
static bool play_segment(vid_beep_t *b, const int16_t *src, size_t seg_len, int16_t **out, size_t *n)
{
    size_t k = seg_len - b->pos;

    if (k > *n)
        k = *n;
    if (src != NULL)
        memcpy(*out, src + b->pos, k * sizeof(**out));
    else
        memset(*out, 0, k * sizeof(**out));
    *out += k;
    *n -= k;
    b->pos += k;
    return b->pos == seg_len;
}

void vid_beep_fill(vid_beep_t *b, int16_t *out, size_t n)
{
    while (n > 0) {
        switch (b->state) {
        case VID_BEEP_START:
            b->pos = 0;
            b->state = VID_BEEP_TONE;
            break;
        case VID_BEEP_TONE:
            if (play_segment(b, b->tone, b->tone_len, &out, &n)) {
                b->pos = 0;
                if (b->pending > 0) {
                    b->pending--;
                    b->state = VID_BEEP_GAP;
                } else
                    b->state = VID_BEEP_DONE;
            }
            break;
        case VID_BEEP_GAP:
            if (play_segment(b, NULL, b->gap_len, &out, &n))
                b->state = VID_BEEP_START;
            break;
        case VID_BEEP_DONE:
            b->state = VID_BEEP_IDLE;
            /* FALLTHROUGH */
        case VID_BEEP_IDLE:
        default:
            memset(out, 0, n * sizeof(*out));
            return;
        }
    }
}

bool vid_beep_is_idle(const vid_beep_t *b)
{
    return b->state == VID_BEEP_IDLE;
}

const char *vid_beep_state_name(vid_beep_state_t s)
{
    static const char *const names[] = {"IDLE", "START", "TONE", "GAP", "DONE"};

    return ((unsigned)s < sizeof(names) / sizeof(names[0])) ? names[s] : "?";
}

size_t vid_beep_samples(int ms, int rate)
{
    if (ms <= 0 || rate <= 0)
        return 0;
    return (size_t)(((int64_t)rate * ms) / 1000);
}

void vid_beep_make_tone(int16_t *out, size_t n, int freq, int rate, int amplitude)
{
    const double two_pi = 6.28318530717958647692;
    size_t i;

    for (i = 0; i < n; i++)
        out[i] = (int16_t)lround(amplitude * sin(two_pi * freq * (double)i / rate));
}
