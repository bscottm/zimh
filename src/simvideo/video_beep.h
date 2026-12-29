/* video_beep.h: the console beep as a sample-by-sample state machine */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Pure beep logic for the video layer: no SDL. The SDL audio adapter in
 * sim_video.c owns the audio device; its callback asks vid_beep_fill() for
 * every buffer of samples, and the SDL thread calls vid_beep_request()
 * (with the audio device locked) when a simulator beeps. A simulator
 * never waits for a beep to finish.
 *
 * States:
 *
 *   IDLE  -- request -->  START  -->  TONE  -- end, none pending -->  DONE
 *                           ^          |                               |
 *                           |   end, more pending                      v
 *                           +-- GAP <--+                              IDLE
 *
 * - IDLE: no beep; output is silence and the adapter may pause audio.
 * - START: a beep was requested; the next sample starts its tone.
 * - TONE: playing the tone. Requests made meanwhile are counted, up to a
 *   limit, and each one plays after the current tone.
 * - GAP: silence between two consecutive beeps, so they sound as two.
 * - DONE: the last tone ended; the rest of the buffer is silence, then
 *   IDLE. A request in DONE starts a new beep at once.
 */

#ifndef VIDEO_BEEP_H_
#    define VIDEO_BEEP_H_ 1

#    include <stdbool.h>
#    include <stddef.h>
#    include <stdint.h>

typedef enum vid_beep_state {
    VID_BEEP_IDLE,
    VID_BEEP_START,
    VID_BEEP_TONE,
    VID_BEEP_GAP,
    VID_BEEP_DONE
} vid_beep_state_t;

typedef struct vid_beep {
    vid_beep_state_t state;
    const int16_t *tone;  /* the tone's samples, owned by the caller */
    size_t tone_len;      /* samples in tone */
    size_t gap_len;       /* samples of silence between beeps */
    size_t pos;           /* position in the tone or the gap */
    unsigned pending;     /* beeps requested after the current one */
    unsigned max_pending; /* requests beyond this are dropped */
} vid_beep_t;

/* Set b up, idle, to play tone with gap_len samples between beeps. */
void vid_beep_init(vid_beep_t *b, const int16_t *tone, size_t tone_len, size_t gap_len, unsigned max_pending);

/* Ask for one beep. Returns true if b was idle, so the adapter must
   start (unpause) audio output. */
bool vid_beep_request(vid_beep_t *b);

/* Write the next n samples to out, silence included. */
void vid_beep_fill(vid_beep_t *b, int16_t *out, size_t n);

/* True if nothing is playing or about to play. */
bool vid_beep_is_idle(const vid_beep_t *b);

/* The name of state s, for debug output. */
const char *vid_beep_state_name(vid_beep_state_t s);

/* The number of samples in ms milliseconds at rate samples per second. */
size_t vid_beep_samples(int ms, int rate);

/* Fill out[0..n) with a sine tone of freq Hz at rate samples per second
   and peak amplitude. */
void vid_beep_make_tone(int16_t *out, size_t n, int freq, int rate, int amplitude);

#endif
