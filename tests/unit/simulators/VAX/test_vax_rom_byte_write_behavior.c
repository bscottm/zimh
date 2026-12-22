#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "sim_types.h"
#include "test_cmocka.h"

#include "vax_defs.h"
#include "vax_cpu.h"
#include "vax_cpu1.h"
#include "vax_watch.h"
#if defined(TEST_VAX630_SYSDEV)
#include "pdp11_io_lib.h"
#include "vax630_io.h"
#include "vax630_stddev.h"
#include "vax6xx_clk.h"
#include "vax630_sysdev_internal.h"
#else
#include "vax4nn_stddev.h"
#include "vax4nn_stddev_internal.h"
#endif

/*
 * These tests preserve legacy VAX ROM byte-write lane behavior at the real
 * ROM byte writer used while patching model-specific boot ROM images.
 */

static uint32_t test_rom[ROMSIZE >> 2];

int32_t wtc_rd(int32_t rg)
{
    /* Stubbed watch-chip read for tests that target ROM byte writes. */
    (void)rg;

    return 0;
}

void wtc_wr(int32_t rg, int32_t val)
{
    /* Stubbed watch-chip write for tests that target ROM byte writes. */
    (void)rg;
    (void)val;
}

void wtc_set_valid(void)
{
    /* Stubbed watch-chip state update for tests that target ROM byte writes. */
}

void wtc_set_invalid(void)
{
    /* Stubbed watch-chip state update for tests that target ROM byte writes. */
}

#if defined(TEST_VAX630_SYSDEV)
int32_t qbmem_rd(int32_t pa, int32_t lnt);
void qbmem_wr(int32_t pa, int32_t val, int32_t lnt);
int32_t todr_rd(void);
void todr_wr(int32_t dat);

uint32_t *M;
uint32_t R[16];
uint32_t STK[5];
uint32_t PSL;
uint32_t SISR;
uint32_t fault_PC;
uint32_t p1;
uint32_t p2;
uint32_t pcq[PCQ_SIZE];
uint32_t mchk_va;
uint32_t mchk_ref;
int32_t pcq_p;
int32_t in_ie;
int32_t ibcnt;
int32_t ppc;
int32_t mapen;
TLBENT stlb[VA_TBSIZE];
TLBENT ptlb[VA_TBSIZE];
DEVICE cpu_dev;
UNIT cpu_unit;
DEVICE va_dev;
DEVICE vc_dev;
DEVICE lk_dev;
DEVICE vs_dev;
jmp_buf save_env;

TLBENT fill(uint32_t va, int32_t lnt, int32_t acc, int32_t *stat)
{
    /* Stubbed MMU fill for uncalled memory access paths. */
    (void)va;
    (void)lnt;
    (void)acc;
    (void)stat;

    return (TLBENT){0, 0};
}

t_stat show_mapped_addr(FILE *st, UNIT *uptr, int32_t val, const void *desc)
{
    /* Stubbed modifier callback for static modifier tables. */
    (void)st;
    (void)uptr;
    (void)val;
    (void)desc;

    return SCPE_OK;
}

t_stat cpu_load_bootcode(const char *filename,
                         const uchar_t *builtin_code, size_t size,
                         bool load_rom, t_addr offset)
{
    /* Stubbed boot-code loader for uncalled boot paths. */
    (void)filename;
    (void)builtin_code;
    (void)size;
    (void)load_rom;
    (void)offset;

    return SCPE_OK;
}

int32_t intexc(int32_t vec, int32_t cc, int32_t ipl, int ei)
{
    /* Stubbed interrupt helper for uncalled legacy paths. */
    (void)vec;
    (void)cc;
    (void)ipl;
    (void)ei;

    return 0;
}

int32_t qbmap_rd(int32_t pa, int32_t lnt)
{
    /* Stubbed Qbus map read for uncalled register dispatch entries. */
    (void)pa;
    (void)lnt;

    return 0;
}

void qbmap_wr(int32_t pa, int32_t val, int32_t lnt)
{
    /* Stubbed Qbus map write for uncalled register dispatch entries. */
    (void)pa;
    (void)val;
    (void)lnt;
}

int32_t qbmem_rd(int32_t pa, int32_t lnt)
{
    /* Stubbed Qbus memory read for uncalled register dispatch entries. */
    (void)pa;
    (void)lnt;

    return 0;
}

void qbmem_wr(int32_t pa, int32_t val, int32_t lnt)
{
    /* Stubbed Qbus memory write for uncalled register dispatch entries. */
    (void)pa;
    (void)val;
    (void)lnt;
}

void WriteIO(uint32_t pa, int32_t val, int32_t lnt)
{
    /* Stubbed I/O write for uncalled memory access paths. */
    (void)pa;
    (void)val;
    (void)lnt;
}

void WriteIOU(uint32_t pa, int32_t val, int32_t lnt)
{
    /* Stubbed unaligned I/O write for uncalled memory access paths. */
    (void)pa;
    (void)val;
    (void)lnt;
}

int32_t todr_rd(void)
{
    return 0;
}

int32_t rxcs_rd(void)
{
    return 0;
}

int32_t rxdb_rd(void)
{
    return 0;
}

int32_t txcs_rd(void)
{
    return 0;
}

void todr_wr(int32_t dat)
{
    /* Stubbed TODR write for uncalled legacy paths. */
    (void)dat;
}

void rxcs_wr(int32_t dat)
{
    /* Stubbed console receiver status write for uncalled legacy paths. */
    (void)dat;
}

void txcs_wr(int32_t dat)
{
    /* Stubbed console transmitter status write for uncalled legacy paths. */
    (void)dat;
}

void txdb_wr(int32_t dat)
{
    /* Stubbed console transmitter data write for uncalled legacy paths. */
    (void)dat;
}

void ioreset_wr(int32_t dat)
{
    /* Stubbed I/O reset write for uncalled legacy paths. */
    (void)dat;
}

void cpu_idle(void)
{
    /* Stubbed idle hook for uncalled halt paths. */
}
#else
int32_t nar_rd(int32_t pa)
{
    /* Stubbed NAR read for uncalled I/O paths. */
    (void)pa;

    return 0;
}
#endif

static void reset_rom_byte_write_state(void)
{
    memset(test_rom, 0, sizeof(test_rom));
    rom = test_rom;
    rom_unit.flags |= (1u << UNIT_V_UF);
}

static uint32_t read_rom_word(void)
{
#if defined(TEST_VAX630_SYSDEV)
    return (uint32_t)rom_rd((int32_t)ROMBASE, L_LONG);
#else
    return (uint32_t)rom_rd((int32_t)ROMBASE);
#endif
}

/* Verify ROM byte writes preserve legacy byte-lane behavior. */
static void test_rom_byte_write_preserves_legacy_lanes(void **state)
{
    static const struct {
        uint32_t pa;
        int32_t val;
        uint32_t expected;
    } cases[] = {
        {ROMBASE, 0xa5, 0x123456a5u},
        {ROMBASE + 1, 0xa5, 0x1234a578u},
        {ROMBASE + 2, 0xa5, 0x12a55678u},
        {ROMBASE + 3, 0xa5, 0xa5345678u},
        {ROMBASE + 3, 0x1a5, 0xa5345678u},
    };

    /* Cmocka test callback signature.
       This implementation does not use every parameter. */
    (void)state;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset_rom_byte_write_state();
        test_rom[0] = 0x12345678u;
        rom_wr_B((int32_t)cases[i].pa, cases[i].val);
        assert_int_equal(test_rom[0], cases[i].expected);
        assert_int_equal(read_rom_word(), cases[i].expected);
    }
}

#if defined(TEST_VAX630_SYSDEV)
/* Verify unaligned register reads preserve legacy high-half composition. */
static void test_unaligned_read_preserves_high_half(void **state)
{
    static const struct {
        uint32_t stored;
        uint32_t expected;
    } cases[] = {
        {0x12345678u, 0x12345678u},
        {0x80015678u, 0x80015678u},
        {0xffff5678u, 0xffff5678u},
    };

    /* Cmocka test callback signature.
       This implementation does not use every parameter. */
    (void)state;

    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
        reset_rom_byte_write_state();
        test_rom[0] = cases[i].stored;
        assert_int_equal((uint32_t)ReadRegU(ROMBASE + 1, L_WORD),
                         cases[i].expected);
        assert_int_equal((uint32_t)ReadRegU(ROMBASE + 1, 3), cases[i].expected);
    }
}

/*
 * The 100 Hz interval clock shared by the KA610 and KA630. The implementation
 * is included so the tests can see its static service routines; runtime
 * calibration and scheduling calls are test doubles.
 */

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

#undef sim_rtcn_tick_ack
#undef sim_rtcn_calb
#undef sim_rtcn_init_unit
#undef sim_activate_after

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
static void test_clk_iccs_implements_only_interrupt_enable(void **state)
{
    (void)state;
    reset_clock_state();

    iccs_wr(0xFFFFFFFF);

    assert_int_equal(iccs_rd(), CSR_IE);
    assert_int_equal(clk_csr, CSR_IE);
}

/* Disabling interrupts withdraws a pending request. */
static void test_clk_disabling_interrupts_clears_request(void **state)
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
static void test_clk_done_write_acknowledges_tick(void **state)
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
static void test_clk_service_routine(void **state)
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

static void test_clk_reset_restarts_clock(void **state)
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

#endif

int main(void)
{
    const struct CMUnitTest tests[] = {
        cmocka_unit_test(test_rom_byte_write_preserves_legacy_lanes),
#if defined(TEST_VAX630_SYSDEV)
        cmocka_unit_test(test_unaligned_read_preserves_high_half),
        cmocka_unit_test(test_clk_iccs_implements_only_interrupt_enable),
        cmocka_unit_test(test_clk_disabling_interrupts_clears_request),
        cmocka_unit_test(test_clk_done_write_acknowledges_tick),
        cmocka_unit_test(test_clk_service_routine),
        cmocka_unit_test(test_clk_reset_restarts_clock),
#endif
    };

    return cmocka_run_group_tests(tests, NULL, NULL);
}
