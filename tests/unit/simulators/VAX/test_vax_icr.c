/* Unit tests for the shared VAX interval timer (vax_icr.c).

   The implementation file is included so the tests can see the static timer
   registers. The runtime scheduling calls are replaced by controllable test
   doubles, so the tests drive the timer with a scripted instruction clock
   and scripted "time remaining" answers instead of the real event queue. */

#include <setjmp.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "test_cmocka.h"

#include "vax_defs.h"
#include "vax_icr.h"

int32_t clk_tps = 100;
int32_t tmxr_poll = CLK_DELAY * TMXR_MULT;
int32_t tmr_poll = CLK_DELAY;

static int test_tick_ack_count;
static int32_t test_tick_ack_delay;
static int32_t test_tick_ack_clock;
static int64_t test_gtime_now;          /* scripted sim_gtime64() */
static double test_usecs_remaining;     /* scripted sim_activate_time_usecs() */
static bool test_unit_active;           /* is the timer unit on the queue? */
static double test_activated_usecs;     /* last sim_activate_after_d() */
static int test_coschedule_count;       /* sim_clock_coschedule_tmr() calls */

static t_stat test_sim_rtcn_tick_ack(uint32_t delay, int32_t clock)
{
    test_tick_ack_count++;
    test_tick_ack_delay = (int32_t)delay;
    test_tick_ack_clock = clock;
    return SCPE_OK;
}

static int64_t test_sim_gtime64(void)
{
    return test_gtime_now;
}

static double test_sim_activate_time_usecs(UNIT *uptr)
{
    (void)uptr;
    return test_usecs_remaining;
}

static t_stat test_sim_cancel(UNIT *uptr)
{
    (void)uptr;
    test_unit_active = false;
    return SCPE_OK;
}

static bool test_sim_is_active(UNIT *uptr)
{
    (void)uptr;
    return test_unit_active;
}

static t_stat test_sim_activate_after_d(UNIT *uptr, double usecs)
{
    (void)uptr;
    test_unit_active = true;
    test_activated_usecs = usecs;
    return SCPE_OK;
}

static t_stat test_sim_clock_coschedule_tmr(UNIT *uptr, int32_t tmr, int32_t ticks)
{
    (void)uptr;
    (void)tmr;
    (void)ticks;
    test_unit_active = true;
    test_coschedule_count++;
    return SCPE_OK;
}

#define sim_rtcn_tick_ack test_sim_rtcn_tick_ack
#define sim_gtime64 test_sim_gtime64
#define sim_activate_time_usecs test_sim_activate_time_usecs
#define sim_cancel test_sim_cancel
#define sim_is_active test_sim_is_active
#define sim_activate_after_d test_sim_activate_after_d
#define sim_clock_coschedule_tmr test_sim_clock_coschedule_tmr

#include "vax_icr.c"

#if defined(VAX_820)
#define EXPECT_SGL_INT 3
#else
#define EXPECT_SGL_INT 1
#endif

/* Put the timer and all of the test doubles back into a known stopped state. */
static void reset_timer_state(void)
{
    tmr_dev.dctrl = 0; /* sim_debug off: no debug file in the unit tests */
    memset(&tmr_unit, 0, sizeof(tmr_unit));
    tmr_unit.action = &tmr_svc;

    tmr_iccs = 0;
    tmr_icr = 0;
    tmr_nicr = 0xFFFFD8F0;
    tmr_int = 0;
    tmr_sched_icr = 0;
    tmr_sched_period = 0.0;
    tmr_sched_gtime = 0;
    test_tick_ack_count = 0;
    test_tick_ack_delay = -1;
    test_tick_ack_clock = -1;
    test_gtime_now = 0;
    test_usecs_remaining = 0.0;
    test_unit_active = false;
    test_activated_usecs = 0.0;
    test_coschedule_count = 0;
}

/* Start the timer running from the given NICR value, as MTPR ICCS does. */
static void start_timer_from(uint32_t nicr)
{
    nicr_wr((int32_t)nicr);
    iccs_wr(TMR_CSR_XFR | TMR_CSR_RUN);
}

/* ICCS bit 7 is set by hardware when ICR overflows, and MTPR writes of 1
   clear that pending interrupt bit.  The simulator timing service should only
   be told that the guest digested a generated tick when the timer had a
   pending DONE bit before the write; otherwise software that defensively
   writes DONE while enabling the clock can falsely enable catch-up ticks. */
static void test_done_clear_without_pending_tick_is_not_ack(void **state)
{
    (void)state;
    reset_timer_state();

    iccs_wr(TMR_CSR_DON | TMR_CSR_IE | TMR_CSR_RUN);

    assert_int_equal(test_tick_ack_count, 0);
    assert_false(tmr_iccs & TMR_CSR_DON);
    assert_true(tmr_iccs & TMR_CSR_IE);
    assert_true(tmr_iccs & TMR_CSR_RUN);
}

/* A write that clears an actually pending DONE bit represents the guest
   accepting the most recent timer interrupt. That is the point where the
   runtime timer service may schedule catch-up ticks if host time has fallen
   behind the guest's 100 Hz interval clock. */
static void test_done_clear_with_pending_tick_acknowledges_tick(void **state)
{
    (void)state;
    reset_timer_state();
    tmr_iccs = TMR_CSR_DON | TMR_CSR_IE | TMR_CSR_RUN;

    iccs_wr(TMR_CSR_DON | TMR_CSR_IE | TMR_CSR_RUN);

    assert_int_equal(test_tick_ack_count, 1);
    assert_int_equal(test_tick_ack_delay, 20);
    assert_int_equal(test_tick_ack_clock, TMR_CLK);
    assert_false(tmr_iccs & TMR_CSR_DON);
}

/* While stopped the ICR is just the loaded value, and NICR reads back. */
static void test_stopped_icr_and_nicr_registers(void **state)
{
    (void)state;
    reset_timer_state();

    nicr_wr(0x1234);
    assert_int_equal(nicr_rd(), 0x1234);
    iccs_wr(TMR_CSR_XFR);
    assert_int_equal(icr_rd(), 0x1234);
    assert_int_equal(iccs_rd() & TMR_CSR_RUN, 0);
}

/* A 10 ms period runs on the shared 100 Hz clock; any other period is its
   own timed event of exactly 2^32 - NICR microseconds, and zero means 2^32. */
static void test_scheduling_period(void **state)
{
    (void)state;
    reset_timer_state();

    start_timer_from(0xFFFFD8F0);
    assert_int_equal(test_coschedule_count, 1);
    assert_true(test_unit_active);

    reset_timer_state();
    start_timer_from(0xFFFFFFF0);
    assert_int_equal(test_coschedule_count, 0);
    assert_true(test_activated_usecs == 16.0);

    reset_timer_state();
    start_timer_from(0);
    assert_true(test_activated_usecs == 4294967296.0);
}

/* The common case: the calibrated rate says more time passed than the
   instruction floor, so the rate-derived value is used unchanged. */
static void test_running_icr_uses_rate_when_larger(void **state)
{
    (void)state;
    reset_timer_state();
    start_timer_from(1);

    test_gtime_now = 103;                           /* floor is 12 usec */
    test_usecs_remaining = 4294967295.0 - 500.0;    /* rate says 500 usec */

    assert_int_equal(icr_rd(), 1 + 500);
}

/* The 10 ms period rides the 100 Hz clock (coscheduled for one tick). Its
   time left is less than the period, so ICR counts up from NICR; it does not
   read as already at overflow. */
static void test_running_icr_on_clock_period(void **state)
{
    (void)state;
    reset_timer_state();
    start_timer_from(0xFFFFD8F0); /* 10000 usec period */

    test_gtime_now = 103;
    test_usecs_remaining = 4000.0;

    assert_int_equal((uint32_t)icr_rd(), 0xFFFFD8F0u + 6000u);
}

/* A host so fast that the calibrated rate rounds the elapsed time to nothing
   must still show the ICR advancing: EVKAA test 13 "free run" starts the timer
   at NICR=1 and expects ICR to have moved after about 100 instructions. */
static void test_running_icr_advances_on_fast_host(void **state)
{
    (void)state;
    reset_timer_state();
    start_timer_from(1);

    test_gtime_now = 103;
    test_usecs_remaining = 4294967295.0;            /* rate says 0 usec */

    assert_int_equal(icr_rd(), 1 + 103 / TMR_MAX_IPUS);
    assert_true(icr_rd() > 1);
}

/* ICR must never reach or pass overflow before the service routine runs,
   however many instructions have gone by. */
static void test_running_icr_stays_below_overflow(void **state)
{
    (void)state;
    reset_timer_state();
    start_timer_from(0xFFFFD8F0); /* 10000 usec period */

    test_gtime_now = 1000000000;
    test_usecs_remaining = 0.0;

    assert_int_equal((uint32_t)icr_rd(), 0xFFFFFFFFu);
}

/* Stopping a running timer latches the interpolated ICR. */
static void test_stopping_timer_latches_icr(void **state)
{
    (void)state;
    reset_timer_state();
    start_timer_from(1);
    test_gtime_now = 103;
    test_usecs_remaining = 4294967295.0;

    iccs_wr(0); /* RUN 1 -> 0 */

    assert_false(test_unit_active);
    assert_int_equal((int32_t)tmr_icr, 1 + 103 / TMR_MAX_IPUS);
    assert_int_equal(icr_rd(), 1 + 103 / TMR_MAX_IPUS);
}

/* Single stepping across zero sets DONE (then ERROR if DONE was still set),
   requests the interrupt when enabled and reloads from NICR. */
static void test_single_step_overflow(void **state)
{
    (void)state;
    reset_timer_state();
    nicr_wr((int32_t)0xFFFFFFFF);
    iccs_wr(TMR_CSR_XFR);

    iccs_wr(TMR_CSR_SGL | TMR_CSR_IE);
    assert_true(iccs_rd() & TMR_CSR_DON);
    assert_false(iccs_rd() & TMR_CSR_ERR);
    assert_int_equal(tmr_int, EXPECT_SGL_INT);
    assert_int_equal(icr_rd(), (int32_t)0xFFFFFFFF);

    iccs_wr(TMR_CSR_SGL | TMR_CSR_IE);
    assert_true(iccs_rd() & TMR_CSR_ERR);

    /* Writing one to DONE and ERROR clears them and the interrupt request. */
    iccs_wr(TMR_CSR_DON | TMR_CSR_ERR | TMR_CSR_IE);
    assert_int_equal(iccs_rd() & (TMR_CSR_DON | TMR_CSR_ERR), 0);
    assert_int_equal(tmr_int, 0);
}

/* The unit service routine marks the period done, requests the interrupt only
   when enabled, and rearms itself while the timer is running. */
static void test_service_routine(void **state)
{
    (void)state;
    reset_timer_state();
    start_timer_from(0xFFFFD8F0);
    iccs_wr(TMR_CSR_IE | TMR_CSR_RUN);
    test_coschedule_count = 0;

    assert_int_equal(tmr_svc(&tmr_unit), SCPE_OK);
    assert_true(iccs_rd() & TMR_CSR_DON);
    assert_int_equal(tmr_int, 1);
    assert_int_equal(test_coschedule_count, 1);

    assert_int_equal(tmr_svc(&tmr_unit), SCPE_OK); /* DONE still set */
    assert_true(iccs_rd() & TMR_CSR_ERR);

    iccs_wr(TMR_CSR_DON | TMR_CSR_ERR | TMR_CSR_RUN); /* ack, IE off */
    assert_int_equal(tmr_svc(&tmr_unit), SCPE_OK);
    assert_int_equal(tmr_int, 0);
}

static void test_reset_stops_timer(void **state)
{
    (void)state;
    reset_timer_state();
    start_timer_from(0xFFFFD8F0);
    tmr_int = 1;

    assert_int_equal(tmr_reset(&tmr_dev), SCPE_OK);

    assert_int_equal(tmr_iccs, 0);
    assert_int_equal(tmr_int, 0);
    assert_false(test_unit_active);
    assert_string_equal(tmr_description(&tmr_dev), "interval timer");
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_done_clear_without_pending_tick_is_not_ack),
        cmocka_unit_test(test_done_clear_with_pending_tick_acknowledges_tick),
        cmocka_unit_test(test_stopped_icr_and_nicr_registers),
        cmocka_unit_test(test_scheduling_period),
        cmocka_unit_test(test_running_icr_uses_rate_when_larger),
        cmocka_unit_test(test_running_icr_on_clock_period),
        cmocka_unit_test(test_running_icr_advances_on_fast_host),
        cmocka_unit_test(test_running_icr_stays_below_overflow),
        cmocka_unit_test(test_stopping_timer_latches_icr),
        cmocka_unit_test(test_single_step_overflow),
        cmocka_unit_test(test_service_routine),
        cmocka_unit_test(test_reset_stops_timer),
    };

#if defined(_WIN32)
    // Suppress the "Debug Error!" dialog and Watson crash dumps
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif

    return cmocka_run_group_tests(tests, NULL, NULL);
}
