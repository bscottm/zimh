/* Unit tests for the shared MicroVAX I/II 100 Hz interval clock
   (vax6xx_clk.c).

   The implementation file is included so the tests can see its static
   registers and service routines. The runtime clock calibration and
   scheduling calls are replaced by test doubles that record how the clock
   uses them. */

#include <stdbool.h>
#include <stdint.h>

#include "test_cmocka.h"

#include "vax_defs.h"
#include "vax6xx_clk.h"

int32_t int_req[IPL_HLVL];

static int test_tick_ack_count;
static int32_t test_tick_ack_delay;
static int32_t test_tick_ack_clock;
static int32_t test_calb_result;      /* scripted sim_rtcn_calb() answer */
static int test_calb_count;
static int32_t test_init_result;      /* scripted sim_rtcn_init_unit() answer */
static int32_t test_init_wait;        /* time argument of sim_rtcn_init_unit */
static uint32_t test_activate_usecs;  /* last sim_activate_after() delay */
static int test_activate_count;

static t_stat test_sim_rtcn_tick_ack(uint32_t delay, int32_t clock)
{
    test_tick_ack_count++;
    test_tick_ack_delay = (int32_t)delay;
    test_tick_ack_clock = clock;
    return SCPE_OK;
}

static int32_t test_sim_rtcn_calb(uint32_t ticksper, int32_t tmr)
{
    (void)ticksper;
    (void)tmr;
    test_calb_count++;
    return test_calb_result;
}

static int32_t test_sim_rtcn_init_unit(UNIT *uptr, int32_t time, int32_t tmr)
{
    (void)uptr;
    (void)tmr;
    test_init_wait = time;
    return test_init_result;
}

static t_stat test_sim_activate_after(UNIT *uptr, uint32_t usecs)
{
    (void)uptr;
    test_activate_usecs = usecs;
    test_activate_count++;
    return SCPE_OK;
}

#define sim_rtcn_tick_ack test_sim_rtcn_tick_ack
#define sim_rtcn_calb test_sim_rtcn_calb
#define sim_rtcn_init_unit test_sim_rtcn_init_unit
#define sim_activate_after test_sim_activate_after

#include "vax_clk.c"
#include "vax6xx_clk.c"

static void reset_clock_state(void)
{
    memset(int_req, 0, sizeof(int_req));
    clk_csr = 0;
    clk_tps = 100;
    tmr_poll = CLK_DELAY;
    tmxr_poll = CLK_DELAY * TMXR_MULT;
    clk_unit.wait = CLK_DELAY;
    test_tick_ack_count = 0;
    test_tick_ack_delay = -1;
    test_tick_ack_clock = -1;
    test_calb_result = 0;
    test_calb_count = 0;
    test_init_result = 0;
    test_init_wait = -1;
    test_activate_usecs = 0;
    test_activate_count = 0;
}

/* Only the interrupt enable bit is implemented in ICCS. */
static void test_iccs_implements_only_interrupt_enable(void **state)
{
    (void)state;
    reset_clock_state();

    iccs_wr(0xFFFFFFFF);

    assert_int_equal(iccs_rd(), CSR_IE);
    assert_int_equal(clk_csr, CSR_IE);
}

/* Disabling interrupts withdraws a pending request. */
static void test_disabling_interrupts_clears_request(void **state)
{
    (void)state;
    reset_clock_state();
    SET_INT(CLK);
    clk_csr = CSR_IE;

    iccs_wr(CSR_IE); /* still enabled: request stays */
    assert_true(int_req[IPL_CLK] & INT_CLK);

    iccs_wr(0);
    assert_false(int_req[IPL_CLK] & INT_CLK);
    assert_int_equal(iccs_rd(), 0);
}

/* Writing DONE tells the runtime clock that the guest took a tick. */
static void test_done_write_acknowledges_tick(void **state)
{
    (void)state;
    reset_clock_state();

    iccs_wr(CSR_IE);
    assert_int_equal(test_tick_ack_count, 0);

    iccs_wr(CSR_IE | CSR_DONE);
    assert_int_equal(test_tick_ack_count, 1);
    assert_int_equal(test_tick_ack_delay, 20);
    assert_int_equal(test_tick_ack_clock, TMR_CLK);
}

/* A tick requests an interrupt only when enabled, recalibrates, sets the
   polling intervals from the calibration result, and rearms 10 ms later. */
static void test_service_routine(void **state)
{
    (void)state;
    reset_clock_state();
    test_calb_result = 4321;

    assert_int_equal(clk_svc(&clk_unit), SCPE_OK);
    assert_false(int_req[IPL_CLK] & INT_CLK);
    assert_int_equal(test_calb_count, 1);
    assert_int_equal(tmr_poll, 4321);
    assert_int_equal(tmxr_poll, 4321 * TMXR_MULT);
    assert_int_equal(test_activate_count, 1);
    assert_int_equal((int)test_activate_usecs, 10000);

    clk_csr = CSR_IE;
    assert_int_equal(clk_svc(&clk_unit), SCPE_OK);
    assert_true(int_req[IPL_CLK] & INT_CLK);
}

static void test_reset_restarts_clock(void **state)
{
    (void)state;
    reset_clock_state();
    clk_csr = CSR_IE;
    SET_INT(CLK);
    clk_unit.wait = 777;
    test_init_result = 5000;

    assert_int_equal(clk_reset(&clk_dev), SCPE_OK);

    assert_int_equal(clk_csr, 0);
    assert_false(int_req[IPL_CLK] & INT_CLK);
    assert_int_equal(test_init_wait, 777);
    assert_int_equal(tmr_poll, 5000);
    assert_int_equal(tmxr_poll, 5000 * TMXR_MULT);
    assert_int_equal((int)test_activate_usecs, 10000);
    assert_string_equal(clk_description(&clk_dev), "100hz clock tick");
}

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_iccs_implements_only_interrupt_enable),
        cmocka_unit_test(test_disabling_interrupts_clears_request),
        cmocka_unit_test(test_done_write_acknowledges_tick),
        cmocka_unit_test(test_service_routine),
        cmocka_unit_test(test_reset_restarts_clock),
    };

#if defined(_WIN32)
    // Suppress the "Debug Error!" dialog and Watson crash dumps
    _set_abort_behavior(0, _WRITE_ABORT_MSG | _CALL_REPORTFAULT);
#endif

    return cmocka_run_group_tests(tests, NULL, NULL);
}
