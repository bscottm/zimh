#include <float.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "test_cmocka.h"

#include "scp.h"

/* Verify quoted strings preserve printable text and escape controls. */
static void test_sim_encode_quoted_string_escapes_control_bytes(void **state)
{
    const uint8_t input[] = {'A', '\n', 1, '\\'};
    char *encoded;

    (void)state;

    encoded = sim_encode_quoted_string(input, sizeof(input));

    assert_non_null(encoded);
    assert_string_equal(encoded, "\"A\\n\\001\\\\\"");

    free(encoded);
}

/* Verify value formatting keeps comma and sign placement stable. */
static void test_sprint_val_formats_comma_signed_values(void **state)
{
    char buffer[MAX_WIDTH + 1];

    (void)state;

    assert_int_equal(
        sprint_val(buffer, (t_value)(t_svalue)-1234567, 10, 10, PV_RCOMMASIGN),
        SCPE_OK);
    assert_string_equal(buffer, "-1,234,567");
}

/* Verify elapsed-time strings preserve existing singular/plural behavior. */
static void test_sim_fmt_secs_formats_subsecond_and_whole_seconds(void **state)
{
    (void)state;

    assert_string_equal(sim_fmt_secs(0.0), "");
    assert_string_equal(sim_fmt_secs(0.000001), "1 usec");
    assert_string_equal(sim_fmt_secs(0.001), "1 msec");
    assert_string_equal(sim_fmt_secs(1.0), "1 second");
    assert_string_equal(sim_fmt_secs(2.0), "2 seconds");
}

/* Verify the sub-second units, including fractions and rounding. */
static void test_sim_fmt_secs_formats_usec_and_msec_units(void **state)
{
    (void)state;

    assert_string_equal(sim_fmt_secs(1e-9), "0 usecs");
    assert_string_equal(sim_fmt_secs(0.000002), "2 usecs");
    assert_string_equal(sim_fmt_secs(0.002), "2 msecs");
    assert_string_equal(sim_fmt_secs(0.0015), "1.5 msecs");
    assert_string_equal(sim_fmt_secs(0.001005), "1.005 msecs");
    assert_string_equal(sim_fmt_secs(0.9995), "999.5 msecs");
}

/* Verify seconds, minutes, hours, and days, with and without fractions. */
static void test_sim_fmt_secs_formats_larger_units(void **state)
{
    (void)state;

    assert_string_equal(sim_fmt_secs(1.5), "1.5 seconds");
    assert_string_equal(sim_fmt_secs(59.0), "59 seconds");
    assert_string_equal(sim_fmt_secs(60.0), "1:00 minutes");
    assert_string_equal(sim_fmt_secs(61.25), "1:01.25 minutes");
    assert_string_equal(sim_fmt_secs(3600.0), "1:00:00 hours");
    assert_string_equal(sim_fmt_secs(3661.0), "1:01:01 hours");
    assert_string_equal(sim_fmt_secs(86400.0), "1 day 00:00:00 hours");
    assert_string_equal(sim_fmt_secs(2.0 * 86400.0 + 3723.5),
                        "2 days 01:02:03.5 hours");
}

/* Verify a rounded-up microsecond carries into the next larger unit. */
static void test_sim_fmt_secs_carries_rounded_microseconds(void **state)
{
    (void)state;

    assert_string_equal(sim_fmt_secs(0.9999996), "1 second");
    assert_string_equal(sim_fmt_secs(0.0009996), "1 msec");
    assert_string_equal(sim_fmt_secs(59.9999996), "1:00 minutes");
}

/* Verify negative values carry a sign without changing pluralization. */
static void test_sim_fmt_secs_formats_negative_values(void **state)
{
    (void)state;

    assert_string_equal(sim_fmt_secs(-0.000001), "-1 usec");
    assert_string_equal(sim_fmt_secs(-0.001), "-1 msec");
    assert_string_equal(sim_fmt_secs(-1.0), "-1 second");
    assert_string_equal(sim_fmt_secs(-2.5), "-2.5 seconds");
    assert_string_equal(sim_fmt_secs(-90061.0), "-1 day 01:01:01 hours");
}

/* Verify numeric grouping remains unchanged. */
static void test_sim_fmt_numeric_inserts_decimal_commas(void **state)
{
    (void)state;

    assert_string_equal(sim_fmt_numeric(0.0), "0");
    assert_string_equal(sim_fmt_numeric(1234567.0), "1,234,567");
    assert_string_equal(sim_fmt_numeric(-1234567.0), "-1,234,567");
}

/* Verify grouping at each digit-count boundary, positive and negative. */
static void test_sim_fmt_numeric_handles_group_boundaries(void **state)
{
    (void)state;

    assert_string_equal(sim_fmt_numeric(7.0), "7");
    assert_string_equal(sim_fmt_numeric(999.0), "999");
    assert_string_equal(sim_fmt_numeric(1000.0), "1,000");
    assert_string_equal(sim_fmt_numeric(123456.0), "123,456");
    assert_string_equal(sim_fmt_numeric(1e15), "1,000,000,000,000,000");
    assert_string_equal(sim_fmt_numeric(-7.0), "-7");
    assert_string_equal(sim_fmt_numeric(-123.0), "-123");
    assert_string_equal(sim_fmt_numeric(-999.0), "-999");
    assert_string_equal(sim_fmt_numeric(-1000.0), "-1,000");
    assert_string_equal(sim_fmt_numeric(-123456.0), "-123,456");
}

/* Verify the largest doubles fit the result buffer. */
static void test_sim_fmt_numeric_handles_huge_values(void **state)
{
    const char *text;
    size_t len;

    (void)state;

    text = sim_fmt_numeric(1e300);
    len = strlen(text);
    assert_int_equal(len, 301 + 100);   /* 301 digits, 100 commas */
    assert_memory_equal(text, "1,000,", 6);

    text = sim_fmt_numeric(-DBL_MAX);
    len = strlen(text);
    assert_int_equal(len, 1 + 309 + 102); /* sign, digits, commas */
    assert_int_equal(text[0], '-');
}

/* Check that grouped is the %.0f rendering of value with a comma before
 * every group of three digits, and nothing else. The digits are compared
 * against the host's own %.0f because most large doubles (1e300 included)
 * are not exact decimal powers: their exact value ends in arbitrary digits. */
static void assert_grouped_digits(const char *grouped, double value)
{
    char expected[400];
    const char *digits = expected;
    const char *in = grouped;

    snprintf(expected, sizeof(expected), "%.0f", value);
    if (*digits == '-') {
        assert_int_equal(*in++, '-');
        digits++;
    }
    for (size_t left = strlen(digits); left > 0; left--) {
        assert_int_equal(*in++, *digits++);
        if (left > 1 && left % 3 == 1)
            assert_int_equal(*in++, ',');
    }
    assert_int_equal(*in, '\0');
}

/* Verify grouping of values whose digit strings are not round numbers. */
static void test_sim_fmt_numeric_groups_exact_digits(void **state)
{
    (void)state;

    assert_grouped_digits(sim_fmt_numeric(1e300), 1e300);
    assert_grouped_digits(sim_fmt_numeric(-1e300), -1e300);
    assert_grouped_digits(sim_fmt_numeric(DBL_MAX), DBL_MAX);
    assert_grouped_digits(sim_fmt_numeric(123456789.0), 123456789.0);
}

/* Verify non-finite values are passed through without grouping. */
static void test_sim_fmt_numeric_does_not_group_non_finite(void **state)
{
    (void)state;

    assert_null(strchr(sim_fmt_numeric(INFINITY), ','));
    assert_null(strchr(sim_fmt_numeric(-INFINITY), ','));
    assert_null(strchr(sim_fmt_numeric(NAN), ','));
    assert_non_null(strstr(sim_fmt_numeric(INFINITY), "inf"));
    assert_non_null(strstr(sim_fmt_numeric(NAN), "nan"));
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_sim_encode_quoted_string_escapes_control_bytes),
        cmocka_unit_test(test_sprint_val_formats_comma_signed_values),
        cmocka_unit_test(test_sim_fmt_secs_formats_subsecond_and_whole_seconds),
        cmocka_unit_test(test_sim_fmt_secs_formats_usec_and_msec_units),
        cmocka_unit_test(test_sim_fmt_secs_formats_larger_units),
        cmocka_unit_test(test_sim_fmt_secs_carries_rounded_microseconds),
        cmocka_unit_test(test_sim_fmt_secs_formats_negative_values),
        cmocka_unit_test(test_sim_fmt_numeric_inserts_decimal_commas),
        cmocka_unit_test(test_sim_fmt_numeric_handles_group_boundaries),
        cmocka_unit_test(test_sim_fmt_numeric_handles_huge_values),
        cmocka_unit_test(test_sim_fmt_numeric_groups_exact_digits),
        cmocka_unit_test(test_sim_fmt_numeric_does_not_group_non_finite),
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
