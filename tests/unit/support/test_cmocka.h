#ifndef TEST_CMOCKA_H_
#define TEST_CMOCKA_H_

/*
 * cmocka 1.x requires callers to include these standard headers before
 * cmocka.h. cmocka 2.x includes them itself. Keep this wrapper until our
 * minimum supported cmocka version moves to 2.x.
 */
#include <setjmp.h>
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#include <cmocka.h>

#if defined(HAVE_CMOCKA_VERSION_H)
#    include <cmocka_version.h>
#endif

/* Backward compatibility and deprecation warning avoidance: */
#if defined(CMOCKA_VERSION_MAJOR) && CMOCKA_VERSION_MAJOR >= 2
#    define sim_assert_int_in_range(val, min, max) assert_int_in_range((val), (min), (max))
#    define sim_assert_uint_in_range(val, min, max) assert_uint_in_range((val), (min), (max))
#else
#    define sim_assert_int_in_range(val, min, max) assert_in_range((val), (min), (max))
#    define sim_assert_uint_in_range(val, min, max) assert_in_range((val), (min), (max))
#endif

#endif /* TEST_CMOCKA_H_ */
