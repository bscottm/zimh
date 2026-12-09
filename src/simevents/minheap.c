// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <stdlib.h>

#include "sim_wallclock.h"

/* Utility functions */
static inline size_t parent(size_t i)
{
    return (i - 1) / 2;
}

static inline size_t left(size_t i)
{
    return 2 * i + 1;
}

static inline size_t right(size_t i)
{
    return 2 * i + 2;
}

/* Create a min‑heap with given capacity */
SIM_EVENT_HEAP *sim_event_heap(size_t capacity)
{
    /* Flexible array is at the end, factor that into the allocation. */
    SIM_EVENT_HEAP *h = (SIM_EVENT_HEAP *)calloc(1, sizeof(SIM_EVENT_HEAP) + sizeof(SIM_UNIT_EVENT) * capacity);

    if (h != NULL) {
        h->capacity = capacity;
        h->last = 0;
    }

    return h;
}

/* Swap two elements in the heap array */
static void swap(SIM_UNIT_EVENT *a, SIM_UNIT_EVENT *b) {
    SIM_UNIT_EVENT tmp = *a;
    *a = *b;
    *b = tmp;
}

/* Heapify-down: maintain min‑heap property from index i downwards. Unit events are ordered by due
 * time.
 */
static void heapifyDown(SIM_EVENT_HEAP *h, size_t idx) {
    size_t smallest = idx;
    size_t l = left(idx);
    size_t r = right(idx);

    if (l < h->last && h->events[l].due_time < h->events[smallest].due_time)
        smallest = l;
    if (r < h->last && h->events[r].due_time < h->events[smallest].due_time)
        smallest = r;

    if (smallest != idx) {
        swap(&h->events[idx], &h->events[smallest]);
        heapifyDown(h, smallest);
    }
}

/* Heapify-up: maintain min‑heap property from index idx upwards */
static void heapifyUp(SIM_EVENT_HEAP *h, size_t idx) {
    while (idx != 0 && h->events[parent(idx)].due_time > h->events[idx].due_time) {
        swap(&h->events[idx], &h->events[parent(idx)]);
        idx = parent(idx);
    }
}

/* Insert a new key into the heap */
void insertKey(SIM_EVENT_HEAP *h, SIM_UNIT_EVENT *ev) {
    if (h->last == h->capacity) {
        fprintf(stderr, "Heap overflow\n");
        return;
    }
    // Insert at the end
    size_t i = h->last++;
    h->events[i] = *ev;
    // Fix the min‑heap property if violated
    heapifyUp(h, i);
}

/* Get the minimum element (root of the heap) */
const SIM_UNIT_EVENT *sim_pending_event(SIM_EVENT_HEAP *h) {
    return (h->last > 0 ? &h->events[0] : NULL);
}

/* Extract the minimum element and re‑heapify. The root element's contents are copied into the retval pointer's object.
 *
 * Returns:
 * NULL -> Empty heap
 * Otherwise, it returns the retval pointer.
 */
const SIM_UNIT_EVENT *sim_pop_event(SIM_EVENT_HEAP *h, SIM_UNIT_EVENT *retval)
{
    if (h->last == 0)
        return NULL;

    *retval = h->events[0];

    if (h->last > 1) {
        h->events[0] = h->events[--h->last];
        heapifyDown(h, 0);
    } else {
        /* Last event in the heap, don't need to reorder. */
        h->last--;
    }

    return retval;
}

/* Free heap memory */
void sim_dispose_event_heap(SIM_EVENT_HEAP *h)
{
    free(h);
}
