// SPDX-FileCopyrightText: 2026 The ZIMH Project
// SPDX-License-Identifier: MIT

#include <stdarg.h>
#include <stddef.h>
#include <string.h>
#include <setjmp.h>
#include <cmocka.h>

#include "sim_defs.h"
#include "sim_tempfile.h"
#include "sim_threads.h"

/* Platform-specific includes for verification */
#if defined(_WIN32) || defined(_WIN64)
#    include <windows.h>
#    if defined(HAVE_SETTHREADDESCRIPTION)
#        include <processthreadsapi.h>
#    endif
#elif defined(HAVE_PTHREADS)
#    include <pthread.h>
#    if defined(__linux__)
#        include <sys/prctl.h>
#    elif defined(__FreeBSD__) || defined(__OpenBSD__)
#        include <pthread_np.h>
#    endif
#endif

/* Test: NULL name should not crash */
static void test_set_thread_name_null(void **state)
{
    (void)state; /* unused */

    /* Should handle NULL gracefully */
    sim_set_thread_name(NULL);

    /* If we get here, test passes */
    assert_true(1);
}

/* Test: Empty string should not crash */
static void test_set_thread_name_empty(void **state)
{
    (void)state; /* unused */

    /* Should handle empty string gracefully */
    sim_set_thread_name("");

    /* If we get here, test passes */
    assert_true(1);
}

/* Test: Normal thread name */
static void test_set_thread_name_normal(void **state)
{
    (void)state; /* unused */

    const char *test_name = "TestThread";

    /* Should succeed without crashing */
    sim_set_thread_name(test_name);

    /* Platform-specific verification where possible */
#if defined(__linux__) && defined(HAVE_PRCTL_SET_NAME)
    char retrieved_name[16] = {0};
    prctl(PR_GET_NAME, retrieved_name, 0, 0, 0);
    assert_string_equal(retrieved_name, test_name);
#elif defined(__APPLE__) && defined(__MACH__)
    char retrieved_name[64] = {0};
    pthread_getname_np(pthread_self(), retrieved_name, sizeof(retrieved_name));
    assert_string_equal(retrieved_name, test_name);
#elif defined(__FreeBSD__) || defined(__NetBSD__)
    /* FreeBSD and NetBSD also support pthread_getname_np */
    char retrieved_name[64] = {0};
    pthread_getname_np(pthread_self(), retrieved_name, sizeof(retrieved_name));
    assert_string_equal(retrieved_name, test_name);
#else
    /* On platforms without verification, just ensure no crash */
    assert_true(1);
#endif
}

/* Test: Long thread name (should truncate) */
static void test_set_thread_name_long(void **state)
{
    (void)state; /* unused */

    /* Create a name longer than any platform's limit */
    const char *long_name = "ThisIsAVeryLongThreadNameThatExceedsThePlatformMaximumLength123456789";

    /* Should handle truncation gracefully */
    sim_set_thread_name(long_name);

    /* Platform-specific verification */
#if defined(__linux__) && defined(HAVE_PRCTL_SET_NAME)
    char retrieved_name[16] = {0};
    prctl(PR_GET_NAME, retrieved_name, 0, 0, 0);

    /* Linux truncates to 15 chars + null terminator */
    assert_int_equal(strlen(retrieved_name), 15);
    assert_memory_equal(retrieved_name, long_name, 15);

#elif defined(__APPLE__) && defined(__MACH__)
    char retrieved_name[64] = {0};
    pthread_getname_np(pthread_self(), retrieved_name, sizeof(retrieved_name));

    /* macOS should have the full name (within 64 char limit) */
    size_t expected_len = strlen(long_name) < 63 ? strlen(long_name) : 63;
    assert_int_equal(strlen(retrieved_name), expected_len);

#else
    /* Just ensure no crash on other platforms */
    assert_true(1);
#endif
}

/* Test: Special characters in thread name */
static void test_set_thread_name_special_chars(void **state)
{
    (void)state; /* unused */

    const char *special_name = "Test-Thread_123";

    /* Should handle special characters */
    sim_set_thread_name(special_name);

#if defined(__linux__) && defined(HAVE_PRCTL_SET_NAME)
    char retrieved_name[16] = {0};
    prctl(PR_GET_NAME, retrieved_name, 0, 0, 0);
    assert_string_equal(retrieved_name, special_name);
#else
    /* Just ensure no crash */
    assert_true(1);
#endif
}

/* Test: Unicode/UTF-8 characters (if supported) */
static void test_set_thread_name_unicode(void **state)
{
    (void)state; /* unused */

    /* UTF-8 encoded string with emoji */
    const char *unicode_name = "Test🧵Thread";

    /* Should handle UTF-8 gracefully (may truncate or transliterate) */
    sim_set_thread_name(unicode_name);

    /* We can't reliably verify Unicode handling across platforms,
     * but we can ensure it doesn't crash */
    assert_true(1);
}

/* Test: Repeated calls (should be idempotent) */
static void test_set_thread_name_repeated(void **state)
{
    (void)state; /* unused */

    const char *name1 = "FirstName";
    const char *name2 = "SecondName";

    /* Set name multiple times */
    sim_set_thread_name(name1);
    sim_set_thread_name(name2);
    sim_set_thread_name(name1);

    /* Verify final name */
#if defined(__linux__) && defined(HAVE_PRCTL_SET_NAME)
    char retrieved_name[16] = {0};
    prctl(PR_GET_NAME, retrieved_name, 0, 0, 0);
    assert_string_equal(retrieved_name, name1);
#else
    assert_true(1);
#endif
}

/* Test: Whitespace in thread name */
static void test_set_thread_name_whitespace(void **state)
{
    (void)state; /* unused */

    const char *name_with_space = "Test Thread";

    sim_set_thread_name(name_with_space);

#if defined(__linux__) && defined(HAVE_PRCTL_SET_NAME)
    char retrieved_name[16] = {0};
    prctl(PR_GET_NAME, retrieved_name, 0, 0, 0);
    assert_string_equal(retrieved_name, name_with_space);
#else
    assert_true(1);
#endif
}

/* CPU partitioning. The claim callback takes its context as the mask of CPUs
 * that other processes have already claimed. */
static bool claim_unless_masked(int cpu, void *ctx)
{
    return (*(const uint64_t *)ctx & ((uint64_t)1 << cpu)) == 0;
}

static void choose(uint64_t allowed_mask, unsigned start, bool with_sdl, uint64_t claimed, sim_cpu_set_t *main_set,
                   sim_cpu_set_t *io_set, sim_cpu_set_t *sdl_set)
{
    sim_cpu_set_t allowed = {allowed_mask};

    sim_cpu_partition_choose(&allowed, start, with_sdl, claim_unless_masked, &claimed, main_set, io_set, sdl_set);
}

/* The instruction loop takes the first unclaimed CPU from the starting point
 * and the I/O threads get the rest, never the loop's CPU. */
static void test_partition_main_cpu_is_claimed_and_excluded_from_io(void **state)
{
    sim_cpu_set_t main_set, io_set, sdl_set;

    (void)state;

    choose(0xF, 0, false, 0, &main_set, &io_set, &sdl_set);
    assert_int_equal(main_set.mask, 0x1);
    assert_int_equal(io_set.mask, 0xE);
    assert_true(sim_cpu_set_empty(&sdl_set));

    choose(0xF, 2, false, 0, &main_set, &io_set, &sdl_set); /* start spreads */
    assert_int_equal(main_set.mask, 0x4);
    assert_int_equal(io_set.mask, 0xB);

    choose(0xF, 0, false, 0x3, &main_set, &io_set, &sdl_set); /* 0, 1 taken */
    assert_int_equal(main_set.mask, 0x4);
    assert_int_equal(io_set.mask, 0xB);

    choose(0x24, 5, false, 0x20, &main_set, &io_set, &sdl_set); /* sparse, wraps */
    assert_int_equal(main_set.mask, 0x4);
    assert_int_equal(io_set.mask, 0x20);
}

/* With every CPU claimed nothing is dedicated; with one CPU it is shared. */
static void test_partition_degenerate_cases(void **state)
{
    sim_cpu_set_t main_set, io_set, sdl_set;

    (void)state;

    choose(0x6, 0, true, 0x6, &main_set, &io_set, &sdl_set);
    assert_int_equal(main_set.mask, 0x6);
    assert_int_equal(io_set.mask, 0x6);
    assert_int_equal(sdl_set.mask, 0x6);

    choose(0x8, 0, true, 0, &main_set, &io_set, &sdl_set);
    assert_int_equal(main_set.mask, 0x8);
    assert_int_equal(io_set.mask, 0x8);
    assert_int_equal(sdl_set.mask, 0x8);

    choose(0, 0, true, 0, &main_set, &io_set, &sdl_set);
    assert_true(sim_cpu_set_empty(&main_set));
    assert_true(sim_cpu_set_empty(&io_set));
    assert_true(sim_cpu_set_empty(&sdl_set));
}

/* The SDL thread gets its own CPU if there are three, and shares the loop's
 * CPU if there are two. */
static void test_partition_sdl_thread(void **state)
{
    sim_cpu_set_t main_set, io_set, sdl_set;

    (void)state;

    choose(0xF, 0, true, 0x1, &main_set, &io_set, &sdl_set);
    assert_int_equal(main_set.mask, 0x2);
    assert_int_equal(sdl_set.mask, 0x1);
    assert_int_equal(io_set.mask, 0xC);

    choose(0x3, 0, true, 0, &main_set, &io_set, &sdl_set);
    assert_int_equal(main_set.mask, 0x1);
    assert_int_equal(sdl_set.mask, 0x1);
    assert_int_equal(io_set.mask, 0x2);
}

/* The I/O threads get at most SIM_IO_CPUS_MAX CPUs, the ones that follow the
 * main CPU around the ring, so simulators started together get different ones. */
static void test_partition_caps_io_cpus(void **state)
{
    sim_cpu_set_t main_set, io_set, sdl_set;

    (void)state;

    choose(0xFFFF, 0, false, 0, &main_set, &io_set, &sdl_set);
    assert_int_equal(main_set.mask, 0x1);
    assert_int_equal(io_set.mask, 0x1E); /* 1-4 */

    choose(0xFFFF, 10, false, 0, &main_set, &io_set, &sdl_set);
    assert_int_equal(main_set.mask, 0x400);
    assert_int_equal(io_set.mask, 0x7800); /* 11-14 */

    choose(0xFFFF, 14, false, 0, &main_set, &io_set, &sdl_set); /* wraps */
    assert_int_equal(main_set.mask, 0x4000);
    assert_int_equal(io_set.mask, 0x8007); /* 15, 0-2 */

    choose(0xFFFF, 0, true, 0, &main_set, &io_set, &sdl_set); /* SDL's CPU is skipped */
    assert_int_equal(main_set.mask, 0x1);
    assert_int_equal(sdl_set.mask, 0x2);
    assert_int_equal(io_set.mask, 0x3C); /* 2-5 */

    choose(0x1F, 0, false, 0, &main_set, &io_set, &sdl_set); /* main plus exactly the cap: all of them */
    assert_int_equal(io_set.mask, 0x1E);
    choose(0x3F, 0, false, 0, &main_set, &io_set, &sdl_set); /* one more CPU than the cap: it is left out */
    assert_int_equal(io_set.mask, 0x1E);
}
/* A CPU can be claimed once; a second claim (as by another process) fails. */
static void test_claim_cpu_is_exclusive(void **state)
{
    (void)state;

    assert_true(sim_os_claim_cpu(62));
    assert_false(sim_os_claim_cpu(62));
    assert_true(sim_os_claim_cpu(61));
}

/* Format `mask` as a CPU list and return it from a static buffer. */
static const char *cpu_list(uint64_t mask)
{
    static char buf[256];
    sim_cpu_set_t set = {mask};

    sim_cpu_set_format(&set, buf, sizeof(buf));
    return buf;
}

/* CPU lists collapse runs into ranges and say "none" for an empty set. */
static void test_cpu_set_format(void **state)
{
    char shortbuf[8];
    sim_cpu_set_t set = {0x1ull | (1ull << 63)};

    (void)state;

    assert_string_equal(cpu_list(0), "none");
    assert_string_equal(cpu_list(0x1), "0");
    assert_string_equal(cpu_list(0x4), "2");
    assert_string_equal(cpu_list(0x38), "3-5");
    assert_string_equal(cpu_list(0x4F), "0-3,6");
    assert_string_equal(cpu_list(0x55), "0,2,4,6");
    assert_string_equal(cpu_list(~0ull), "0-63");
    assert_string_equal(cpu_list(0x1ull | (1ull << 63)), "0,63");

    /* A short buffer is truncated, terminated, and the length is what is there. */
    assert_int_equal(sim_cpu_set_format(&set, shortbuf, 3), 2);
    assert_string_equal(shortbuf, "0,");
    assert_int_equal(sim_cpu_set_format(&set, shortbuf, 0), 0);
    assert_int_equal(sim_cpu_set_format(&(sim_cpu_set_t){0}, shortbuf, 3), 2);
    assert_string_equal(shortbuf, "no");
}

/* Read everything written to `st`; the caller frees it. */
static char *read_back(FILE *st)
{
    char *text = calloc(1, 2048);
    size_t n;

    rewind(st);
    n = fread(text, 1, 2047, st);
    text[n] = '\0';
    return text;
}

/* The SHOW VERSION lines name the host's CPUs, whether threads can be pinned,
 * and each thread group's CPUs; SDL only appears if it has any. */
static void test_fprint_cpu_partition(void **state)
{
    sim_cpu_set_t allowed = {0xFF}, main_set = {0x4}, io_set = {0x38}, sdl_set = {0x40};
    FILE *st = sim_tmpfile();
    char *text;

    (void)state;
    assert_non_null(st);

    sim_fprint_cpu_partition(st, 8, true, &allowed, &main_set, &io_set, &sdl_set);
    text = read_back(st);
    assert_string_equal(text,
                        "\n        Host CPUs: 8 (this process may use: 0-7)"
                        "\n            Thread pinning: supported"
                        "\n            Simulator thread CPU: 2"
                        "\n            I/O thread CPUs: 3-5"
                        "\n            SDL thread CPU: 6");
    free(text);
    fclose(st);

    st = sim_tmpfile();
    assert_non_null(st);
    sdl_set.mask = 0;
    sim_fprint_cpu_partition(st, 2, false, &allowed, &main_set, &(sim_cpu_set_t){0}, &sdl_set);
    text = read_back(st);
    assert_non_null(strstr(text, "not supported on this host"));
    assert_non_null(strstr(text, "I/O thread CPUs: none"));
    assert_null(strstr(text, "SDL"));
    free(text);
    fclose(st);
}

/* The host query prints the same lines, from the real partition. */
static void test_fprint_cpu_affinity_reports_host(void **state)
{
    FILE *st = sim_tmpfile();
    char *text;

    (void)state;
    assert_non_null(st);

    sim_fprint_cpu_affinity(st);
    text = read_back(st);
    assert_true(strncmp(text, "\n        Host CPUs: ", 19) == 0);
    assert_non_null(strstr(text, "\n            Thread pinning: "));
    assert_non_null(strstr(text, "\n            Simulator thread CPU: "));
    assert_non_null(strstr(text, "\n            I/O thread CPUs: "));
    assert_true(sim_os_can_pin_threads() == (strstr(text, "pinning: supported") != NULL));
    free(text);
    fclose(st);
}

/* The running thread's stack size is known and plausible. */
static void test_thread_stack_size_of_this_thread(void **state)
{
    size_t size = 0;

    (void)state;

    assert_true(sim_os_thread_stack_size(&size));
    assert_true(size >= 64 * 1024);
}

#define ODD_STACK_SIZE (3u * 1024u * 1024u)

/* Report the stack size seen from inside a new thread. */
static THREAD_FUNC_DEFN(report_stack_size)
{
    size_t *size = arg;

    if (!sim_os_thread_stack_size(size))
        *size = 0;
    return THREAD_FUNC_RETURN(NULL);
}

/* A thread made with a 3 MB stack reports that stack, not the default
 * attribute's (the open-simh SHOW VERSION reported the default). Windows may
 * round the reservation up to the next megabyte. */
static void test_thread_stack_size_of_a_new_thread(void **state)
{
    pthread_attr_t attr;
    pthread_t thread;
    size_t size = 0;

    (void)state;

    assert_int_equal(pthread_attr_init(&attr), 0);
    assert_int_equal(pthread_attr_setstacksize(&attr, ODD_STACK_SIZE), 0);
    assert_int_equal(pthread_create(&thread, &attr, report_stack_size, &size), 0);
    pthread_attr_destroy(&attr);
    assert_int_equal(pthread_join(thread, NULL), 0);

    assert_true(size >= ODD_STACK_SIZE);
    assert_true(size <= ODD_STACK_SIZE + 1024 * 1024);
}

/* The SHOW VERSION line gives the running thread's stack in KB. */
static void test_fprint_thread_stack(void **state)
{
    FILE *st = sim_tmpfile();
    char expected[80];
    size_t size = 0;
    char *text;

    (void)state;
    assert_non_null(st);
    assert_true(sim_os_thread_stack_size(&size));

    sim_fprint_thread_stack(st);
    text = read_back(st);
    snprintf(expected, sizeof(expected), "\n        Simulator thread stack size: %zuK", size / 1024);
    assert_string_equal(text, expected);
    free(text);
    fclose(st);
}

/* Test group setup/teardown (if needed) */
static int group_setup(void **state)
{
    (void)state; /* unused */
    return 0;
}

static int group_teardown(void **state)
{
    (void)state; /* unused */
    return 0;
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_set_thread_name_null),          cmocka_unit_test(test_set_thread_name_empty),
        cmocka_unit_test(test_set_thread_name_normal),        cmocka_unit_test(test_set_thread_name_long),
        cmocka_unit_test(test_set_thread_name_special_chars), cmocka_unit_test(test_set_thread_name_unicode),
        cmocka_unit_test(test_set_thread_name_repeated),      cmocka_unit_test(test_set_thread_name_whitespace),
        cmocka_unit_test(test_partition_main_cpu_is_claimed_and_excluded_from_io),
        cmocka_unit_test(test_partition_degenerate_cases),    cmocka_unit_test(test_partition_sdl_thread),
        cmocka_unit_test(test_claim_cpu_is_exclusive),        cmocka_unit_test(test_partition_caps_io_cpus),
        cmocka_unit_test(test_cpu_set_format),
        cmocka_unit_test(test_fprint_cpu_partition),          cmocka_unit_test(test_fprint_cpu_affinity_reports_host),
        cmocka_unit_test(test_thread_stack_size_of_this_thread),
        cmocka_unit_test(test_thread_stack_size_of_a_new_thread),
        cmocka_unit_test(test_fprint_thread_stack),
    };

    return cmocka_run_group_tests(tests, group_setup, group_teardown);
}
