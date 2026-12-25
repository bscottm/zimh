// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

/*
 * Unit tests for the simulator event min-heap (src/simevents/minheap.c).
 *
 * The heap is a plain, single-threaded data structure: callers provide any
 * locking. Every test therefore exercises it directly with synthetic events
 * whose UNIT pointers are only used as identities.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "test_cmocka.h"

#include "sim_defs.h"
#include "simevents/coschedule.h"
#include "simevents/sim_wallclock.h"

#define NUM_TEST_UNITS 16

static UNIT test_units[NUM_TEST_UNITS];

/* Build an event for test_units[unit_idx] that is due at the given time. */
static SIM_UNIT_EVENT make_event(size_t unit_idx, int64_t due_time)
{
    SIM_UNIT_EVENT ev = {0};

    ev.unit = &test_units[unit_idx];
    ev.due_time = due_time;
    return ev;
}

/* Insert the event, asserting that the heap accepted it. */
static void insert_ok(SIM_EVENT_HEAP *h, size_t unit_idx, int64_t due_time)
{
    SIM_UNIT_EVENT ev = make_event(unit_idx, due_time);

    assert_true(sim_event_insert(h, &ev));
}

/* Pop the root and assert that it belongs to the expected unit. */
static void pop_expect(SIM_EVENT_HEAP *h, size_t unit_idx, int64_t due_time)
{
    SIM_UNIT_EVENT ev;

    assert_ptr_equal(sim_pop_event(h, &ev), &ev);
    assert_ptr_equal(ev.unit, &test_units[unit_idx]);
    assert_true(ev.due_time == due_time);
}

/* Reset the identity units so each test starts from a known state. */
static int setup_units(void **state)
{
    (void)state;

    memset(test_units, 0, sizeof(test_units));
    return 0;
}

/* A new heap is empty and reports the requested capacity. */
static void test_new_heap_is_empty(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(4);
    SIM_UNIT_EVENT ev;

    (void)state;

    assert_non_null(h);
    assert_int_equal(h->capacity, 4);
    assert_int_equal(sim_event_count(h), 0);
    assert_null(sim_pending_event(h));
    assert_null(sim_pop_event(h, &ev));
    sim_dispose_event_heap(h);
}

/* Disposing of a NULL heap is a harmless no-op. */
static void test_dispose_null_is_harmless(void **state)
{
    (void)state;

    sim_dispose_event_heap(NULL);
}

/* Events come back in due-time order regardless of insertion order. */
static void test_pop_orders_by_due_time(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(8);

    (void)state;

    insert_ok(h, 0, 5);
    insert_ok(h, 1, 1);
    insert_ok(h, 2, 3);
    insert_ok(h, 3, 4);
    insert_ok(h, 4, 2);
    assert_int_equal(sim_event_count(h), 5);

    pop_expect(h, 1, 1);
    pop_expect(h, 4, 2);
    pop_expect(h, 2, 3);
    pop_expect(h, 3, 4);
    pop_expect(h, 0, 5);
    assert_int_equal(sim_event_count(h), 0);
    sim_dispose_event_heap(h);
}

/* Events with equal due times fire in insertion (FIFO) order. */
static void test_equal_due_times_pop_fifo(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(8);
    size_t i;

    (void)state;

    for (i = 0; i < 8; i++)
        insert_ok(h, i, 7);
    for (i = 0; i < 8; i++)
        pop_expect(h, i, 7);
    sim_dispose_event_heap(h);
}

/* Peeking at the root reports the minimum without removing it. */
static void test_pending_event_peeks_without_removing(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(4);
    const SIM_UNIT_EVENT *ev;

    (void)state;

    insert_ok(h, 0, 9);
    insert_ok(h, 1, 2);
    ev = sim_pending_event(h);
    assert_non_null(ev);
    assert_ptr_equal(ev->unit, &test_units[1]);
    assert_int_equal(sim_event_count(h), 2);
    sim_dispose_event_heap(h);
}

/* Keys are exact integers: two due times one apart past 2^53, which a double
 * would round to the same value (and then pop in insertion order), still pop
 * earliest first. */
static void test_keys_past_2_53_stay_distinct(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(4);
    const int64_t big = (int64_t)1 << 53;

    (void)state;

    insert_ok(h, 0, big + 1);
    insert_ok(h, 1, big);
    pop_expect(h, 1, big);
    pop_expect(h, 0, big + 1);
    sim_dispose_event_heap(h);
}

/* Inserting into a full heap fails and leaves the contents untouched. */
static void test_insert_overflow_is_rejected(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(2);
    SIM_UNIT_EVENT extra = make_event(2, 1);

    (void)state;

    insert_ok(h, 0, 1);
    insert_ok(h, 1, 2);
    assert_false(sim_event_insert(h, &extra));
    assert_int_equal(sim_event_count(h), 2);
    pop_expect(h, 0, 1);
    pop_expect(h, 1, 2);
    sim_dispose_event_heap(h);
}

/* A capacity-one heap can be filled, drained and refilled. */
static void test_capacity_one_cycle(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(1);

    (void)state;

    insert_ok(h, 0, 1);
    pop_expect(h, 0, 1);
    insert_ok(h, 1, 2);
    pop_expect(h, 1, 2);
    sim_dispose_event_heap(h);
}

/* Cancelling the root removes the earliest event. */
static void test_cancel_root(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(4);
    SIM_UNIT_EVENT removed;

    (void)state;

    insert_ok(h, 0, 1);
    insert_ok(h, 1, 2);
    insert_ok(h, 2, 3);
    assert_true(sim_event_cancel(h, &test_units[0], &removed));
    assert_ptr_equal(removed.unit, &test_units[0]);
    assert_true(removed.due_time == 1);
    assert_int_equal(sim_event_count(h), 2);
    pop_expect(h, 1, 2);
    pop_expect(h, 2, 3);
    sim_dispose_event_heap(h);
}

/* Cancelling the last array element needs no reordering. */
static void test_cancel_last_element(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(4);

    (void)state;

    insert_ok(h, 0, 1);
    insert_ok(h, 1, 2);
    insert_ok(h, 2, 3);
    assert_true(sim_event_cancel(h, &test_units[2], NULL));
    pop_expect(h, 0, 1);
    pop_expect(h, 1, 2);
    assert_int_equal(sim_event_count(h), 0);
    sim_dispose_event_heap(h);
}

/* Cancelling the only event empties the heap. */
static void test_cancel_only_element(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(2);

    (void)state;

    insert_ok(h, 0, 1);
    assert_true(sim_event_cancel(h, &test_units[0], NULL));
    assert_int_equal(sim_event_count(h), 0);
    assert_null(sim_pending_event(h));
    sim_dispose_event_heap(h);
}

/* Cancelling a unit that has no event, or on an empty heap, reports false. */
static void test_cancel_absent_unit(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(4);
    SIM_UNIT_EVENT removed = make_event(9, 99);

    (void)state;

    assert_false(sim_event_cancel(h, &test_units[0], &removed));
    insert_ok(h, 1, 1);
    assert_false(sim_event_cancel(h, &test_units[0], &removed));
    assert_ptr_equal(removed.unit, &test_units[9]); /* untouched */
    assert_int_equal(sim_event_count(h), 1);
    sim_dispose_event_heap(h);
}

/* Removing an interior node whose replacement belongs above it sifts up.
 *
 * Insertion order 1,10,2,11,12,3,4 builds the array [1,10,2,11,12,3,4].
 * Cancelling 11 moves 4 into index 3, which is smaller than its new parent
 * (10), so it must rise.
 */
static void test_cancel_sifts_replacement_up(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(8);

    (void)state;

    insert_ok(h, 0, 1);
    insert_ok(h, 1, 10);
    insert_ok(h, 2, 2);
    insert_ok(h, 3, 11);
    insert_ok(h, 4, 12);
    insert_ok(h, 5, 3);
    insert_ok(h, 6, 4);
    assert_true(sim_event_cancel(h, &test_units[3], NULL));

    pop_expect(h, 0, 1);
    pop_expect(h, 2, 2);
    pop_expect(h, 5, 3);
    pop_expect(h, 6, 4);
    pop_expect(h, 1, 10);
    pop_expect(h, 4, 12);
    sim_dispose_event_heap(h);
}

/* Removing an interior node whose replacement belongs below it sifts down.
 *
 * Insertion order 1,2,3,4,5,6,7,8 builds [1,2,3,4,5,6,7,8]. Cancelling 2
 * moves 8 into index 1; it must sink below 4 and 5.
 */
static void test_cancel_sifts_replacement_down(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(8);
    size_t i;

    (void)state;

    for (i = 0; i < 8; i++)
        insert_ok(h, i, (int64_t)(i + 1));
    assert_true(sim_event_cancel(h, &test_units[1], NULL));

    pop_expect(h, 0, 1);
    for (i = 2; i < 8; i++)
        pop_expect(h, i, (int64_t)(i + 1));
    sim_dispose_event_heap(h);
}

/* A cancelled unit can be scheduled again. */
static void test_cancel_then_reinsert(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(4);

    (void)state;

    insert_ok(h, 0, 5);
    insert_ok(h, 1, 6);
    assert_true(sim_event_cancel(h, &test_units[0], NULL));
    insert_ok(h, 0, 1);
    pop_expect(h, 0, 1);
    pop_expect(h, 1, 6);
    sim_dispose_event_heap(h);
}

/* Small deterministic pseudo-random generator for the property test. */
static uint32_t next_random(uint32_t *seed)
{
    *seed = *seed * 1664525u + 1013904223u;
    return *seed >> 8;
}

/* Randomly interleave inserts and cancels, then check the drain order is
 * non-decreasing and that exactly the surviving units remain. */
static void test_random_cancel_preserves_order(void **state)
{
    uint32_t seed = 12345;
    int round;

    (void)state;

    for (round = 0; round < 200; round++) {
        SIM_EVENT_HEAP *h = sim_event_heap(NUM_TEST_UNITS);
        bool present[NUM_TEST_UNITS] = {false};
        size_t live = 0, i;
        SIM_UNIT_EVENT ev;
        int64_t prev = -1;

        for (i = 0; i < NUM_TEST_UNITS; i++) {
            insert_ok(h, i, (int64_t)(next_random(&seed) % 50));
            present[i] = true;
            live++;
        }
        for (i = 0; i < NUM_TEST_UNITS; i++) {
            if (next_random(&seed) % 2 == 0) {
                assert_true(sim_event_cancel(h, &test_units[i], NULL));
                present[i] = false;
                live--;
            }
        }
        assert_int_equal(sim_event_count(h), live);
        while (sim_pop_event(h, &ev) != NULL) {
            size_t idx = (size_t)(ev.unit - test_units);

            assert_true(present[idx]);
            present[idx] = false;
            assert_true(ev.due_time >= prev);
            prev = ev.due_time;
            live--;
        }
        assert_int_equal(live, 0);
        sim_dispose_event_heap(h);
    }
}

/* Find copies the event out without disturbing the heap. */
static void test_find_copies_event(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(4);
    SIM_UNIT_EVENT found = make_event(9, 99);

    (void)state;

    assert_false(sim_event_find(h, &test_units[1], &found));
    insert_ok(h, 0, 3);
    insert_ok(h, 1, 1);
    insert_ok(h, 2, 2);
    assert_true(sim_event_find(h, &test_units[2], &found));
    assert_ptr_equal(found.unit, &test_units[2]);
    assert_true(found.due_time == 2);
    assert_false(sim_event_find(h, &test_units[3], &found));
    assert_int_equal(sim_event_count(h), 3);
    sim_dispose_event_heap(h);
}

/* The sorted copy is in firing order, honors the limit and leaves the heap
 * intact. */
static void test_sorted_copy(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(8);
    SIM_UNIT_EVENT out[8];

    (void)state;

    assert_int_equal(sim_event_sorted(h, out, 8), 0);
    insert_ok(h, 0, 4);
    insert_ok(h, 1, 2);
    insert_ok(h, 2, 3);
    insert_ok(h, 3, 1);

    assert_int_equal(sim_event_sorted(h, out, 8), 4);
    assert_true(out[0].due_time == 1);
    assert_true(out[1].due_time == 2);
    assert_true(out[2].due_time == 3);
    assert_true(out[3].due_time == 4);

    assert_int_equal(sim_event_sorted(h, out, 2), 2);
    assert_true(out[0].due_time == 1);
    assert_true(out[1].due_time == 2);

    assert_int_equal(sim_event_count(h), 4);
    pop_expect(h, 3, 1);
    sim_dispose_event_heap(h);
}

/* A sorted copy of zero events copies nothing, even from a full heap. */
static void test_sorted_copy_with_zero_limit(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(2);
    SIM_UNIT_EVENT out[1];

    (void)state;

    insert_ok(h, 0, 1);
    assert_int_equal(sim_event_sorted(h, out, 0), 0);
    sim_dispose_event_heap(h);
}

/* When the limit is reached, an earlier event found later in the array
 * displaces the last one kept.
 *
 * Inserting 1, 5, 2 builds the array [1,5,2]: with a limit of two, 5 is kept
 * first and must then be dropped in favor of 2.
 */
static void test_sorted_copy_displaces_later_event(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(4);
    SIM_UNIT_EVENT out[2];

    (void)state;

    insert_ok(h, 0, 1);
    insert_ok(h, 1, 5);
    insert_ok(h, 2, 2);

    assert_int_equal(sim_event_sorted(h, out, 2), 2);
    assert_true(out[0].due_time == 1);
    assert_true(out[1].due_time == 2);
    sim_dispose_event_heap(h);
}

/* Growing a full heap keeps its events and makes room for more. */
static void test_resize_grow_preserves_events(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(2);
    SIM_EVENT_HEAP *bigger;
    SIM_UNIT_EVENT extra = make_event(2, 1);

    (void)state;

    insert_ok(h, 0, 3);
    insert_ok(h, 1, 2);
    assert_false(sim_event_insert(h, &extra));

    bigger = sim_event_heap_resize(h, 8);
    assert_non_null(bigger);
    assert_int_equal(bigger->capacity, 8);
    assert_int_equal(sim_event_count(bigger), 2);
    assert_true(sim_event_insert(bigger, &extra));

    pop_expect(bigger, 2, 1);
    pop_expect(bigger, 1, 2);
    pop_expect(bigger, 0, 3);
    sim_dispose_event_heap(bigger);
}

/* Shrinking is allowed down to the current size but no further. */
static void test_resize_shrink_limits(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(8);
    SIM_EVENT_HEAP *smaller;

    (void)state;

    insert_ok(h, 0, 1);
    insert_ok(h, 1, 2);
    insert_ok(h, 2, 3);

    assert_null(sim_event_heap_resize(h, 2)); /* would drop events */
    assert_int_equal(h->capacity, 8);         /* h is still valid */
    assert_int_equal(sim_event_count(h), 3);

    smaller = sim_event_heap_resize(h, 3);
    assert_non_null(smaller);
    assert_int_equal(smaller->capacity, 3);
    pop_expect(smaller, 0, 1);
    pop_expect(smaller, 1, 2);
    pop_expect(smaller, 2, 3);
    sim_dispose_event_heap(smaller);
}

/* sim_event_heap_add creates the heap on first use and doubles it when full,
 * keeping equal-time events in insertion order. */
static void test_heap_add_creates_and_grows(void **state)
{
    SIM_EVENT_HEAP *h = NULL;

    (void)state;

    for (int i = 0; i < 9; i++) {
        SIM_UNIT_EVENT ev = make_event((size_t)i, 5);

        h = sim_event_heap_add(h, &ev, 2);
        assert_non_null(h);
    }
    assert_int_equal(sim_event_count(h), 9);
    assert_int_equal(h->capacity, 16); /* 2, then 4, 8, 16 */
    for (int i = 0; i < 9; i++)
        pop_expect(h, (size_t)i, 5);
    sim_dispose_event_heap(h);
}

/* Equal-time ordering survives a resize (the sequence counter is kept). */
static void test_resize_keeps_fifo_order(void **state)
{
    SIM_EVENT_HEAP *h = sim_event_heap(2);

    (void)state;

    insert_ok(h, 0, 4);
    insert_ok(h, 1, 4);
    h = sim_event_heap_resize(h, 4);
    assert_non_null(h);
    insert_ok(h, 2, 4);
    pop_expect(h, 0, 4);
    pop_expect(h, 1, 4);
    pop_expect(h, 2, 4);
    sim_dispose_event_heap(h);
}

/* ---- Coschedule queue (src/simevents/coschedule.c) ---- */

/* An empty queue answers every question without allocating. */
static void test_cosched_empty_queue(void **state)
{
    SIM_COSCHED q = {0};
    int32_t ticks;
    UNIT *due[2];

    (void)state;

    assert_int_equal(sim_cosched_count(&q), 0);
    assert_null(sim_cosched_head(&q));
    assert_false(sim_cosched_contains(&q, &test_units[0]));
    assert_false(sim_cosched_ticks_left(&q, &test_units[0], &ticks));
    assert_false(sim_cosched_remove(&q, &test_units[0]));
    assert_false(sim_cosched_has_due(&q));
    assert_int_equal(sim_cosched_take_due(&q, due, 2), 0);
    assert_int_equal(sim_cosched_snapshot(&q, (SIM_COSCHED_ENTRY[1]){0}, 1), 0);
}

/* A UNIT falls due on the tick it asked for. Zero and one both mean the next
 * tick, and the ticks left count down as ticks complete. */
static void test_cosched_counts_ticks(void **state)
{
    SIM_COSCHED q = {0};
    UNIT *due[4];
    int32_t ticks;

    (void)state;

    sim_cosched_add(&q, &test_units[0], 0);
    sim_cosched_add(&q, &test_units[1], 1);
    sim_cosched_add(&q, &test_units[2], 3);
    assert_true(sim_cosched_ticks_left(&q, &test_units[2], &ticks));
    assert_int_equal(ticks, 3);

    sim_cosched_advance(&q); /* tick 1 */
    assert_int_equal(sim_cosched_take_due(&q, due, 4), 2);
    assert_ptr_equal(due[0], &test_units[0]);
    assert_ptr_equal(due[1], &test_units[1]);
    assert_true(sim_cosched_ticks_left(&q, &test_units[2], &ticks));
    assert_int_equal(ticks, 2);

    sim_cosched_advance(&q); /* tick 2 */
    assert_int_equal(sim_cosched_take_due(&q, due, 4), 0);
    sim_cosched_advance(&q); /* tick 3 */
    assert_int_equal(sim_cosched_take_due(&q, due, 4), 1);
    assert_ptr_equal(due[0], &test_units[2]);
    assert_int_equal(sim_cosched_count(&q), 0);
    sim_dispose_event_heap(q.heap);
}

/* UNITs due on the same tick come out in the order they were added, and a
 * negative delay is treated as zero. */
static void test_cosched_same_tick_keeps_order(void **state)
{
    SIM_COSCHED q = {0};
    UNIT *due[4];

    (void)state;

    sim_cosched_add(&q, &test_units[2], 2);
    sim_cosched_add(&q, &test_units[0], 2);
    sim_cosched_add(&q, &test_units[1], -5);
    sim_cosched_advance(&q);
    assert_int_equal(sim_cosched_take_due(&q, due, 4), 1);
    assert_ptr_equal(due[0], &test_units[1]);
    sim_cosched_advance(&q);
    assert_int_equal(sim_cosched_take_due(&q, due, 4), 2);
    assert_ptr_equal(due[0], &test_units[2]);
    assert_ptr_equal(due[1], &test_units[0]);
    sim_dispose_event_heap(q.heap);
}

/* Taking due UNITs is bounded by the caller's room; the rest stay queued. A
 * UNIT added with no delay after the advance is already due, which is why the
 * clock takes the whole batch before it runs any of it. */
static void test_cosched_take_due_is_bounded(void **state)
{
    SIM_COSCHED q = {0};
    UNIT *due[2];

    (void)state;

    sim_cosched_add(&q, &test_units[0], 0);
    sim_cosched_add(&q, &test_units[1], 0);
    sim_cosched_add(&q, &test_units[2], 0);
    sim_cosched_advance(&q);
    assert_int_equal(sim_cosched_take_due(&q, due, 2), 2);
    assert_int_equal(sim_cosched_count(&q), 1);
    assert_true(sim_cosched_has_due(&q));

    sim_cosched_add(&q, &test_units[3], 0); /* "run" unit 0 again */
    assert_int_equal(sim_cosched_take_due(&q, due, 2), 2);
    assert_ptr_equal(due[0], &test_units[2]);
    assert_ptr_equal(due[1], &test_units[3]);
    sim_dispose_event_heap(q.heap);
}

/* Removal finds a UNIT anywhere, leaves the others' due ticks alone, and the
 * snapshot lists the queue in firing order with ticks left. */
static void test_cosched_remove_and_snapshot(void **state)
{
    SIM_COSCHED q = {0};
    SIM_COSCHED_ENTRY out[3];
    int32_t ticks;

    (void)state;

    sim_cosched_add(&q, &test_units[0], 5);
    sim_cosched_add(&q, &test_units[1], 2);
    sim_cosched_add(&q, &test_units[2], 8);
    assert_ptr_equal(sim_cosched_head(&q), &test_units[1]);
    assert_true(sim_cosched_contains(&q, &test_units[0]));

    assert_true(sim_cosched_remove(&q, &test_units[0]));
    assert_false(sim_cosched_contains(&q, &test_units[0]));
    assert_false(sim_cosched_remove(&q, &test_units[0]));
    assert_true(sim_cosched_ticks_left(&q, &test_units[2], &ticks));
    assert_int_equal(ticks, 8);

    assert_int_equal(sim_cosched_snapshot(&q, out, 3), 2);
    assert_ptr_equal(out[0].unit, &test_units[1]);
    assert_int_equal(out[0].ticks_left, 2);
    assert_ptr_equal(out[1].unit, &test_units[2]);
    assert_int_equal(out[1].ticks_left, 8);
    assert_int_equal(sim_cosched_snapshot(&q, out, 1), 1);

    /* A UNIT that is overdue reports no ticks left, never a negative count. */
    for (int i = 0; i < 4; i++)
        sim_cosched_advance(&q);
    assert_true(sim_cosched_ticks_left(&q, &test_units[1], &ticks));
    assert_int_equal(ticks, 0);
    sim_dispose_event_heap(q.heap);
}
int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test_setup(test_new_heap_is_empty, setup_units),
        cmocka_unit_test_setup(test_dispose_null_is_harmless, setup_units),
        cmocka_unit_test_setup(test_pop_orders_by_due_time, setup_units),
        cmocka_unit_test_setup(test_equal_due_times_pop_fifo, setup_units),
        cmocka_unit_test_setup(test_keys_past_2_53_stay_distinct, setup_units),
        cmocka_unit_test_setup(test_pending_event_peeks_without_removing, setup_units),
        cmocka_unit_test_setup(test_insert_overflow_is_rejected, setup_units),
        cmocka_unit_test_setup(test_capacity_one_cycle, setup_units),
        cmocka_unit_test_setup(test_cancel_root, setup_units),
        cmocka_unit_test_setup(test_cancel_last_element, setup_units),
        cmocka_unit_test_setup(test_cancel_only_element, setup_units),
        cmocka_unit_test_setup(test_cancel_absent_unit, setup_units),
        cmocka_unit_test_setup(test_cancel_sifts_replacement_up, setup_units),
        cmocka_unit_test_setup(test_cancel_sifts_replacement_down, setup_units),
        cmocka_unit_test_setup(test_cancel_then_reinsert, setup_units),
        cmocka_unit_test_setup(test_random_cancel_preserves_order, setup_units),
        cmocka_unit_test_setup(test_find_copies_event, setup_units),
        cmocka_unit_test_setup(test_sorted_copy, setup_units),
        cmocka_unit_test_setup(test_sorted_copy_with_zero_limit, setup_units),
        cmocka_unit_test_setup(test_sorted_copy_displaces_later_event, setup_units),
        cmocka_unit_test_setup(test_resize_grow_preserves_events, setup_units),
        cmocka_unit_test_setup(test_resize_shrink_limits, setup_units),
        cmocka_unit_test_setup(test_resize_keeps_fifo_order, setup_units),
        cmocka_unit_test_setup(test_heap_add_creates_and_grows, setup_units),
        cmocka_unit_test_setup(test_cosched_empty_queue, setup_units),
        cmocka_unit_test_setup(test_cosched_counts_ticks, setup_units),
        cmocka_unit_test_setup(test_cosched_same_tick_keeps_order, setup_units),
        cmocka_unit_test_setup(test_cosched_take_due_is_bounded, setup_units),
        cmocka_unit_test_setup(test_cosched_remove_and_snapshot, setup_units),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
