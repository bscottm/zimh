// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Min-heap of simulator UNIT events, ordered by due time.
 *
 * See sim_wallclock.h for the contract: events are stored by value, there is
 * at most one event per UNIT, and the caller provides all locking.
 */

#include <stdlib.h>
#include <string.h>

#include "sim_wallclock.h"
#include "xalloc.h"

/* Index of the parent of node i. Only meaningful for i > 0. */
static inline size_t parent(size_t i)
{
    return (i - 1) / 2;
}

/* Index of the left child of node i. */
static inline size_t left(size_t i)
{
    return 2 * i + 1;
}

/* Index of the right child of node i. */
static inline size_t right(size_t i)
{
    return 2 * i + 2;
}

/* True if event a fires before event b. Equal due times fall back to the
 * insertion sequence number so that same-instant events keep FIFO order, as
 * they did in the old sorted list. */
static inline bool fires_before(const SIM_UNIT_EVENT *a, const SIM_UNIT_EVENT *b)
{
    if (a->due_time != b->due_time)
        return a->due_time < b->due_time;
    return a->seq < b->seq;
}

/* Swap two elements in the heap array. */
static void swap(SIM_UNIT_EVENT *a, SIM_UNIT_EVENT *b)
{
    SIM_UNIT_EVENT tmp = *a;

    *a = *b;
    *b = tmp;
}

/* Restore the heap property by moving the node at idx towards the leaves. */
static void sift_down(SIM_EVENT_HEAP *h, size_t idx)
{
    for (;;) {
        size_t smallest = idx;
        size_t l = left(idx);
        size_t r = right(idx);

        if (l < h->last && fires_before(&h->events[l], &h->events[smallest]))
            smallest = l;
        if (r < h->last && fires_before(&h->events[r], &h->events[smallest]))
            smallest = r;
        if (smallest == idx)
            return;

        swap(&h->events[idx], &h->events[smallest]);
        idx = smallest;
    }
}

/* Restore the heap property by moving the node at idx towards the root. */
static void sift_up(SIM_EVENT_HEAP *h, size_t idx)
{
    while (idx != 0 && fires_before(&h->events[idx], &h->events[parent(idx)])) {
        swap(&h->events[idx], &h->events[parent(idx)]);
        idx = parent(idx);
    }
}

/* Remove the node at idx: move the last node into its place, then sift it
 * whichever way it needs to go. The replacement can belong above idx (when
 * idx lies in a different subtree from the last node) as well as below it,
 * so both directions must be considered. */
static void remove_at(SIM_EVENT_HEAP *h, size_t idx)
{
    size_t last = --h->last;

    if (idx == last)
        return;

    h->events[idx] = h->events[last];
    if (idx != 0 && fires_before(&h->events[idx], &h->events[parent(idx)]))
        sift_up(h, idx);
    else
        sift_down(h, idx);
}

/* Find the array index of uptr's event. Returns false if there is none. */
static bool find_index(const SIM_EVENT_HEAP *h, const UNIT *uptr, size_t *idx)
{
    for (size_t i = 0; i < h->last; i++) {
        if (h->events[i].unit == uptr) {
            *idx = i;
            return true;
        }
    }
    return false;
}

SIM_EVENT_HEAP *sim_event_heap(size_t capacity)
{
    /* Flexible array is at the end, factor that into the allocation. */
    SIM_EVENT_HEAP *h = (SIM_EVENT_HEAP *)xcalloc(1, sizeof(SIM_EVENT_HEAP) + sizeof(SIM_UNIT_EVENT) * capacity);

    h->capacity = capacity;
    return h;
}

void sim_dispose_event_heap(SIM_EVENT_HEAP *h)
{
    free(h);
}

SIM_EVENT_HEAP *sim_event_heap_resize(SIM_EVENT_HEAP *h, size_t capacity)
{
    SIM_EVENT_HEAP *resized;

    if (capacity < h->last)
        return NULL;

    resized = (SIM_EVENT_HEAP *)xrealloc(h, sizeof(SIM_EVENT_HEAP) + sizeof(SIM_UNIT_EVENT) * capacity);
    resized->capacity = capacity;
    return resized;
}

size_t sim_event_count(const SIM_EVENT_HEAP *h)
{
    return h->last;
}

SIM_EVENT_HEAP *sim_event_heap_add(SIM_EVENT_HEAP *h, const SIM_UNIT_EVENT *ev, size_t initial_capacity)
{
    if (h == NULL)
        h = sim_event_heap(initial_capacity);

    if (!sim_event_insert(h, ev)) {
        /* Full. Doubling always leaves room, so the retry cannot fail. */
        h = sim_event_heap_resize(h, h->capacity * 2);
        (void)sim_event_insert(h, ev);
    }
    return h;
}

bool sim_event_insert(SIM_EVENT_HEAP *h, const SIM_UNIT_EVENT *ev)
{
    size_t i;

    if (h->last == h->capacity)
        return false;

    i = h->last++;
    h->events[i] = *ev;
    h->events[i].seq = h->next_seq++;
    sift_up(h, i);
    return true;
}

const SIM_UNIT_EVENT *sim_pending_event(const SIM_EVENT_HEAP *h)
{
    return (h->last > 0 ? &h->events[0] : NULL);
}

const SIM_UNIT_EVENT *sim_pop_event(SIM_EVENT_HEAP *h, SIM_UNIT_EVENT *retval)
{
    if (h->last == 0)
        return NULL;

    *retval = h->events[0];
    remove_at(h, 0);
    return retval;
}

bool sim_event_cancel(SIM_EVENT_HEAP *h, const UNIT *uptr, SIM_UNIT_EVENT *removed)
{
    size_t idx;

    if (!find_index(h, uptr, &idx))
        return false;

    if (removed != NULL)
        *removed = h->events[idx];
    remove_at(h, idx);
    return true;
}

bool sim_event_find(const SIM_EVENT_HEAP *h, const UNIT *uptr, SIM_UNIT_EVENT *out)
{
    size_t idx;

    if (!find_index(h, uptr, &idx))
        return false;

    *out = h->events[idx];
    return true;
}

size_t sim_event_sorted(const SIM_EVENT_HEAP *h, SIM_UNIT_EVENT *out, size_t max)
{
    size_t count = 0;

    /* Keep the `max` earliest events in `out`, ordered, by insertion sort.
     * The heap is small, so quadratic cost is irrelevant. */
    for (size_t i = 0; i < h->last && max > 0; i++) {
        const SIM_UNIT_EVENT *ev = &h->events[i];
        size_t pos = count;

        while (pos > 0 && fires_before(ev, &out[pos - 1]))
            pos--;
        if (pos >= max)
            continue; /* Later than everything already kept */

        if (count < max)
            count++;
        /* Shift the tail up one slot, dropping the last entry if full. */
        memmove(&out[pos + 1], &out[pos], (count - 1 - pos) * sizeof(SIM_UNIT_EVENT));
        out[pos] = *ev;
    }

    return count;
}
