/* test_sim_atomic.c: tests for fixed-width atomic wrappers */
// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "test_cmocka.h"

#include "sim_atomic.h"

#define TEST_FIXED_WIDTH(N, TYPE, INITIAL)                                                                             \
    do {                                                                                                               \
        sim_atomic_u##N##_t value;                                                                                     \
        const sim_atomic_u##N##_t *reader = &value;                                                                    \
        sim_atomic_u##N##_init(&value);                                                                                \
        assert_int_equal(sizeof(value), sizeof(TYPE));                                                                 \
        assert_int_equal(sim_atomic_u##N##_get(&value), 0);                                                            \
        sim_atomic_u##N##_put_explicit(&value, (TYPE)(INITIAL), SIM_ATOMIC_RELEASE);                                   \
        assert_true(sim_atomic_u##N##_get_explicit(reader, SIM_ATOMIC_RELAXED) == (TYPE)(INITIAL));                    \
        TYPE expected = (TYPE)(INITIAL);                                                                               \
        assert_true(                                                                                                   \
            sim_atomic_u##N##_cas_explicit(&value, &expected, (TYPE)0, SIM_ATOMIC_RELAXED, SIM_ATOMIC_RELAXED));       \
        assert_int_equal(sim_atomic_u##N##_get(&value), 0);                                                            \
        expected = (TYPE)1;                                                                                            \
        assert_false(sim_atomic_u##N##_cas(&value, &expected, (TYPE)2));                                               \
        assert_int_equal(expected, 0);                                                                                 \
        assert_int_equal(sim_atomic_u##N##_exchange_explicit(&value, (TYPE)3, SIM_ATOMIC_ACQUIRE), 0);                 \
        assert_int_equal(sim_atomic_u##N##_add(&value, 4), 7);                                                         \
        assert_int_equal(sim_atomic_u##N##_sub(&value, 2), 5);                                                         \
        assert_int_equal(sim_atomic_u##N##_inc(&value), 6);                                                            \
        assert_int_equal(sim_atomic_u##N##_dec(&value), 5);                                                            \
        assert_int_equal(sim_atomic_u##N##_fetch_or(&value, 2), 5);                                                    \
        assert_int_equal(sim_atomic_u##N##_get(&value), 7);                                                            \
        assert_int_equal(sim_atomic_u##N##_fetch_and(&value, 5), 7);                                                   \
        assert_int_equal(sim_atomic_u##N##_get(&value), 5);                                                            \
        sim_atomic_u##N##_destroy(&value);                                                                             \
        assert_true(sim_atomic_u##N##_get(&value) == (TYPE) ~(TYPE)0);                                                 \
    } while (0)

#define TEST_HIGH_BIT(N, TYPE, VALUE)                                                                                  \
    do {                                                                                                               \
        sim_atomic_u##N##_t value;                                                                                     \
        TYPE expected;                                                                                                 \
        sim_atomic_u##N##_init(&value);                                                                                \
        sim_atomic_u##N##_put(&value, (TYPE)(VALUE));                                                                  \
        assert_true(sim_atomic_u##N##_get(&value) == (TYPE)(VALUE));                                                   \
        expected = (TYPE)(VALUE);                                                                                      \
        assert_true(sim_atomic_u##N##_cas(&value, &expected, (TYPE)0));                                                \
        assert_int_equal(sim_atomic_u##N##_get(&value), 0);                                                            \
    } while (0)

static void test_fixed_width_wrappers(void **state)
{
    (void)state;

    TEST_FIXED_WIDTH(8, uint8_t, 0x80);
    TEST_FIXED_WIDTH(16, uint16_t, 0x80);
    TEST_FIXED_WIDTH(32, uint32_t, 0x80);
    TEST_FIXED_WIDTH(64, uint64_t, 0x80);
}

static void test_high_bit_values(void **state)
{
    (void)state;

    TEST_HIGH_BIT(8, uint8_t, UINT8_C(0x80));
    TEST_HIGH_BIT(16, uint16_t, UINT16_C(0x8000));
    TEST_HIGH_BIT(32, uint32_t, UINT32_C(0x80000000));
    TEST_HIGH_BIT(64, uint64_t, UINT64_C(0x8000000000000000));
}

static void test_bool_wrapper(void **state)
{
    sim_atomic_bool_t value;
    const sim_atomic_bool_t *reader = &value;
    bool expected;

    (void)state;

    sim_atomic_bool_init(&value);
    assert_false(sim_atomic_bool_get(&value));
    sim_atomic_bool_put_explicit(&value, true, SIM_ATOMIC_RELEASE);
    assert_true(sim_atomic_bool_get_explicit(reader, SIM_ATOMIC_RELAXED));

    expected = true;
    assert_true(sim_atomic_bool_cas_explicit(&value, &expected, false, SIM_ATOMIC_RELAXED, SIM_ATOMIC_RELAXED));
    assert_false(sim_atomic_bool_get(&value));

    expected = true;
    assert_false(sim_atomic_bool_cas(&value, &expected, true));
    assert_false(expected);

    assert_false(sim_atomic_bool_exchange_explicit(&value, true, SIM_ATOMIC_ACQUIRE));
    assert_true(sim_atomic_bool_get(&value));
    assert_true(sim_atomic_bool_exchange(&value, false));
    assert_false(sim_atomic_bool_get(&value));

    sim_atomic_bool_destroy(&value);
    assert_true(sim_atomic_bool_get(&value));
}

static void test_size_wrapper(void **state)
{
    sim_atomic_size_t value;
    const sim_atomic_size_t *reader = &value;
    size_t expected;
    const size_t high_bit = (size_t)1 << (sizeof(size_t) * 8 - 1);

    (void)state;

    sim_atomic_size_init(&value);
    assert_int_equal(sizeof(value), sizeof(size_t));
    assert_int_equal(sim_atomic_size_get(&value), 0);
    sim_atomic_size_put_explicit(&value, high_bit, SIM_ATOMIC_RELEASE);
    assert_int_equal(sim_atomic_size_get_explicit(reader, SIM_ATOMIC_RELAXED), high_bit);

    expected = high_bit;
    assert_true(sim_atomic_size_cas_explicit(&value, &expected, 0, SIM_ATOMIC_RELAXED, SIM_ATOMIC_RELAXED));
    assert_int_equal(sim_atomic_size_get(&value), 0);
    expected = 1;
    assert_false(sim_atomic_size_cas(&value, &expected, 2));
    assert_int_equal(expected, 0);

    assert_int_equal(sim_atomic_size_exchange_explicit(&value, 3, SIM_ATOMIC_ACQUIRE), 0);
    assert_int_equal(sim_atomic_size_add(&value, 4), 7);
    assert_int_equal(sim_atomic_size_sub(&value, 2), 5);
    assert_int_equal(sim_atomic_size_inc(&value), 6);
    assert_int_equal(sim_atomic_size_dec(&value), 5);
    assert_int_equal(sim_atomic_size_fetch_or(&value, 2), 5);
    assert_int_equal(sim_atomic_size_get(&value), 7);
    assert_int_equal(sim_atomic_size_fetch_and(&value, 5), 7);
    assert_int_equal(sim_atomic_size_get(&value), 5);

    sim_atomic_size_put(&value, ~(size_t)0);
    assert_int_equal(sim_atomic_size_get(&value), ~(size_t)0);
    sim_atomic_size_destroy(&value);
    assert_int_equal(sim_atomic_size_get(&value), ~(size_t)0);
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_fixed_width_wrappers),
        cmocka_unit_test(test_high_bit_values),
        cmocka_unit_test(test_bool_wrapper),
        cmocka_unit_test(test_size_wrapper),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
