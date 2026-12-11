// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#if !defined(SIMEVENTS_SIM_WALLCLOCK_H)
#    define SIMEVENTS_SIM_WALLCLOCK_H

#    include <stdbool.h>
#    include <stddef.h>
#    include <stdint.h>

#    include "sim_defs.h"

/* Simulator event min-heap, ordered by SIM_UNIT_EVENT::due_time.
 *
 * Events are stored by value. A pointer into the array is invalidated by any
 * insertion, removal or reordering, so lookups copy events out instead of
 * returning interior pointers.
 *
 * The heap holds at most one event per UNIT and is NOT thread-safe. Its only
 * user, wallclock.c, runs entirely on the simulator's main thread, so no
 * locking is needed. A caller that shared a heap between threads would have
 * to hold one lock across each compound operation (find then cancel, pop
 * until not due), which is why the lock would belong to the caller rather
 * than inside these functions.
 */
typedef struct sim_event_heap {
    size_t last;             /* Number of events in the heap */
    size_t capacity;         /* Total heap capacity */
    uint64_t next_seq;       /* Tie-breaker handed to the next insertion */
    SIM_UNIT_EVENT events[]; /* The actual events (flexible array) */
} SIM_EVENT_HEAP;

/* Create an empty event heap that can hold `capacity` events, which is the
 * number of UNITs that can have a pending wallclock event. The heap is a
 * small internal bookkeeping object, so allocation failure is fatal (xalloc)
 * and this never returns NULL. */
SIM_EVENT_HEAP *sim_event_heap(size_t capacity);

/* Dispose of the event heap. NULL is accepted and ignored. */
void sim_dispose_event_heap(SIM_EVENT_HEAP *h);

/* Resize the heap to hold `capacity` events, keeping its contents. The heap
 * may move, so the caller must use the returned pointer from then on.
 * Returns NULL, leaving `h` valid and unchanged, only if `capacity` is
 * smaller than the number of events currently held. Allocation failure is
 * fatal, as for sim_event_heap(). */
SIM_EVENT_HEAP *sim_event_heap_resize(SIM_EVENT_HEAP *h, size_t capacity);

/* Number of events currently in the heap. */
size_t sim_event_count(const SIM_EVENT_HEAP *h);

/* Insert a copy of `*ev`. Events with equal due times fire in insertion
 * order. Returns false, leaving the heap unchanged, when it is full. */
bool sim_event_insert(SIM_EVENT_HEAP *h, const SIM_UNIT_EVENT *ev);

/* Insert a copy of `*ev`, creating the heap first when `h` is NULL (with room
 * for `initial_capacity` events) and doubling it when it is full. The heap may
 * move, so the caller must use the returned pointer from then on. */
SIM_EVENT_HEAP *sim_event_heap_add(SIM_EVENT_HEAP *h, const SIM_UNIT_EVENT *ev, size_t initial_capacity);

/* The earliest event, or NULL when the heap is empty. The pointer is only
 * valid until the next heap modification. */
const SIM_UNIT_EVENT *sim_pending_event(const SIM_EVENT_HEAP *h);

/* Remove the earliest event, copying it to `*retval`. Returns `retval`, or
 * NULL if the heap is empty. */
const SIM_UNIT_EVENT *sim_pop_event(SIM_EVENT_HEAP *h, SIM_UNIT_EVENT *retval);

/* Remove the event belonging to `uptr`, if any. When `removed` is not NULL it
 * receives a copy of the removed event. Returns true if an event was removed.
 * Linear in the number of pending events, which is small. */
bool sim_event_cancel(SIM_EVENT_HEAP *h, const UNIT *uptr,
                      SIM_UNIT_EVENT *removed);

/* Copy the event belonging to `uptr` to `*out` without removing it. Returns
 * false if `uptr` has no pending event. */
bool sim_event_find(const SIM_EVENT_HEAP *h, const UNIT *uptr,
                    SIM_UNIT_EVENT *out);

/* Copy up to `max` events to `out` in firing order (for display) and return
 * the number copied. The heap is not modified. */
size_t sim_event_sorted(const SIM_EVENT_HEAP *h, SIM_UNIT_EVENT *out,
                        size_t max);

/* ---- Wallclock queue (wallclock.c) ----
 *
 * Long UNIT delays are held in a min-heap keyed by host wall-clock due time
 * instead of being converted to an instruction count up front. An internal
 * poll UNIT sits in the normal event queue, timed to the earliest due event.
 * When it fires, it moves every event that is due (or nearly due) onto the
 * normal queue with an instruction delay computed from the current execution
 * rate.
 *
 * Everything here runs on the simulator's main thread: scheduling and
 * cancelling assert it (aio_in_main_thread), and the poll UNIT is an ordinary
 * event. The heap is therefore never shared between threads and needs no
 * lock.
 */

/* Reset the wallclock queue to its startup state, discarding pending events
 * without activating them. Call only with the poll UNIT not queued. */
void sim_wallclock_init(void);

/* Wallclock queue shutdown: migrate pending events to the normal queue. */
void sim_wallclock_shutdown(void);

/* Show the queue. */
void sim_show_wallclock_queue(FILE *st, DEVICE *dptr, UNIT *uptr);

/* Delays of at most this many microseconds (or one host sleep interval, if
 * longer) are not queued: they are converted to an instruction count at
 * once. The queue delivers events by host time, so the instructions that
 * execute before one fires vary, and guest software that times 10-60 Hz
 * device clocks by counting instructions (diagnostics do) needs those to
 * stay deterministic. */
#    define SIM_WALLCLOCK_MIN_USEC_DEFAULT 100000.0
extern double sim_wallclock_min_usec;

/* Try to schedule `uptr` to fire after `usec_delay` microseconds of host time.
 *
 * Returns true if the wallclock queue took the event, with the status in
 * `*stat`. Returns false if the caller should activate the UNIT on the normal
 * instruction-count queue instead because the delay is too short to be worth
 * a host-time wait (see sim_wallclock_min_usec). */
bool sim_wallclock_schedule(UNIT *uptr, double usec_delay, t_stat *stat);

/* Copy the pending wallclock event for exactly `uptr` to `*ev`. Returns false
 * if it has none. */
bool sim_wallclock_find(const UNIT *uptr, SIM_UNIT_EVENT *ev);

/* Internal device that owns the poll UNIT; registered by sim_timer_init. */
extern DEVICE sim_wallclock_dev;

#endif
