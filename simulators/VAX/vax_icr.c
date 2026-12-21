/* vax_icr.c: VAX programmable interval timer (ICCS/ICR/NICR)

   Copyright (c) 2011-2012, Matt Burke
   This module incorporates code from SimH, Copyright (c) 1998-2008, Robert M Supnik

   Permission is hereby granted, free of charge, to any person obtaining a
   copy of this software and associated documentation files (the "Software"),
   to deal in the Software without restriction, including without limitation
   the rights to use, copy, modify, merge, publish, distribute, sublicense,
   and/or sell copies of the Software, and to permit persons to whom the
   Software is furnished to do so, subject to the following conditions:

   The above copyright notice and this permission notice shall be included in
   all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
   IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL
   THE AUTHOR(S) BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER
   IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM, OUT OF OR IN
   CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE SOFTWARE.

   Except as contained in this notice, the name(s) of the author(s) shall not be
   used in advertising or otherwise to promote the sale, use or other dealings
   in this Software without prior written authorization from the author(s).

   This is the interval timer of the VAX 11/730, 11/750, 11/780, 8200 and
   8600.  The registers are identical on all of them, so one implementation
   serves every simulator; each simulator's *_stddev.c supplies the clock
   state (clk_tps, tmr_poll, tmxr_poll) shared with its TODR device.
*/

#include <stdbool.h>
#include <stdint.h>

#include "vax_defs.h"
#include "vax_icr.h"

#define TMR_CSR_ERR 0x80000000 /* error W1C */
#define TMR_CSR_DON 0x00000080 /* done W1C */
#define TMR_CSR_IE  0x00000040 /* int enb RW */
#define TMR_CSR_SGL 0x00000020 /* single WO */
#define TMR_CSR_XFR 0x00000010 /* xfer WO */
#define TMR_CSR_RUN 0x00000001 /* run RW */
#define TMR_CSR_RD  (TMR_CSR_W1C | TMR_CSR_WR)
#define TMR_CSR_W1C (TMR_CSR_ERR | TMR_CSR_DON)
#define TMR_CSR_WR  (TMR_CSR_IE | TMR_CSR_RUN)

/* ICR interpolation floor: the interval timer counts at 1 MHz, and a guest
   must not see more than TMR_MAX_IPUS instructions per usec no matter how
   fast the host is (a real VAX of these generations is far slower). Without
   the floor a host executing 100 MIPS or more makes a short run of
   instructions look like zero elapsed time, and diagnostics that expect the
   free running ICR to move (EVKAA test 13) fail. */
#define TMR_MAX_IPUS 8

/* Interrupt request value for a single-step overflow. The 8200 has two CPUs
   and the request is a per-CPU bit mask; the service routine requests 1. */
#if defined(VAX_820)
#define TMR_SGL_INT_REQ 3
#else
#define TMR_SGL_INT_REQ 1
#endif

#define TMR_DB_REG   0x01 /* Register Access */
#define TMR_DB_TICK  0x02 /* Ticks */
#define TMR_DB_SCHED 0x04 /* Scheduling */
#define TMR_DB_INT   0x08 /* Interrupts */

static BITFIELD tmr_iccs_bits[] = {
    BIT(RUN),     /* Run */
    BITNCF(3),    /* unused */
    BIT(XFR),     /* Transfer */
    BIT(SGL),     /* Single */
    BIT(IE),      /* Interrupt Enable */
    BIT(DON),     /* Done */
    BITNCF(23),   /* unused */
    BIT(ERR),     /* Error */
    ENDBITS
};

static int32_t tmr_iccs = 0;   /* interval timer csr */
static uint32_t tmr_icr = 0;   /* curr interval */
static uint32_t tmr_nicr = 0;  /* next interval */
static uint32_t tmr_inc = 0;   /* timer increment */
int32_t tmr_int = 0;           /* interrupt */

static uint32_t tmr_sched_icr = 0;     /* ICR when last scheduled */
static double tmr_sched_period = 0.0;  /* usecs from that ICR to overflow */
static double tmr_sched_gtime = 0.0;   /* instruction time then */

static t_stat tmr_svc(UNIT *uptr);
static t_stat tmr_reset(DEVICE *dptr);
static const char *tmr_description(DEVICE *dptr);
static void tmr_sched(uint32_t nicr);

static UNIT tmr_unit = { UDATA(&tmr_svc, 0, 0) }; /* timer */

static REG tmr_reg[] = {
    { HRDATADF(ICCS, tmr_iccs, 32, "interval timer control and status", tmr_iccs_bits) },
    { HRDATAD(ICR, tmr_icr, 32, "interval count register") },
    { HRDATAD(NICR, tmr_nicr, 32, "next interval count register") },
    { FLDATAD(INT, tmr_int, 0, "interrupt request") },
    { DRDATAD(TPS, clk_tps, 8, "ticks per second"), REG_NZ + PV_LEFT },
    { HRDATA(INCR, tmr_inc, 32), REG_HIDDEN },
    { NULL }
};

static DEBTAB tmr_deb[] = {
    { "REG", TMR_DB_REG, "Register Access" },
    { "TICK", TMR_DB_TICK, "Ticks" },
    { "SCHED", TMR_DB_SCHED, "Scheduling" },
    { "INT", TMR_DB_INT, "Interrupts" },
    { NULL, 0 }
};

DEVICE tmr_dev = {
    "TMR", &tmr_unit, tmr_reg, NULL,
    1, 0, 0, 0, 0, 0,
    NULL, NULL, &tmr_reset,
    NULL, NULL, NULL,
    NULL, DEV_DEBUG, 0,
    tmr_deb, NULL, NULL, NULL, NULL, NULL,
    &tmr_description
};

/* Programmable timer

   The architected VAX timer, which increments at 1Mhz, cannot be
   accurately simulated due to the overhead that would be required
   for 1M clock events per second.  Instead 1Mhz intervals are
   derived from the calibrated instruction execution rate.

   If the interval register is read, then its value between events
   is interpolated relative to the elapsed instruction count.
*/

int32_t iccs_rd(void)
{
    sim_debug_bits_hdr(TMR_DB_REG, &tmr_dev, "iccs_rd()", tmr_iccs_bits, tmr_iccs, tmr_iccs, true);
    return tmr_iccs & TMR_CSR_RD;
}

void iccs_wr(int32_t val)
{
    sim_debug_bits_hdr(TMR_DB_REG, &tmr_dev, "iccs_wr()", tmr_iccs_bits, tmr_iccs, val, true);
    if ((val & TMR_CSR_RUN) == 0) {      /* clearing run? */
        if (tmr_iccs & TMR_CSR_RUN) {    /* run 1 -> 0? */
            tmr_icr = (uint32_t)icr_rd(); /* update icr */
            sim_debug(TMR_DB_REG, &tmr_dev, "iccs_wr() - stopped clock with remaining ICR=0x%08X\n", tmr_icr);
        }
        sim_cancel(&tmr_unit); /* cancel timer */
    }
    if ((tmr_iccs & CSR_DONE) && (val & CSR_DONE) &&           /* Interrupt Acked? */
        (10000 == (tmr_nicr ? (~tmr_nicr + 1) : 0xFFFFFFFF))) /* of 10ms tick */
        sim_rtcn_tick_ack(20, TMR_CLK);                        /* Let timers know */
    tmr_iccs = tmr_iccs & ~(val & TMR_CSR_W1C);                /* W1C csr */
    tmr_iccs = (tmr_iccs & ~TMR_CSR_WR) | (val & TMR_CSR_WR);  /* new r/w */
    if (val & TMR_CSR_XFR)                                     /* xfr set? */
        tmr_icr = tmr_nicr;
    if (val & TMR_CSR_RUN) {               /* run? */
        if (val & TMR_CSR_XFR)             /* new tir? */
            sim_cancel(&tmr_unit);         /* stop prev */
        if (!sim_is_active(&tmr_unit))     /* not running? */
            tmr_sched(tmr_icr);            /* activate */
    } else {
        if (val & TMR_CSR_XFR) /* xfr set? */
            tmr_icr = tmr_nicr;
        if (val & TMR_CSR_SGL) {       /* single step? */
            tmr_icr = tmr_icr + 1;     /* incr tmr */
            if (tmr_icr == 0) {        /* if ovflo, */
                if (tmr_iccs & TMR_CSR_DON) /* done? set err */
                    tmr_iccs = tmr_iccs | TMR_CSR_ERR;
                else
                    tmr_iccs = tmr_iccs | TMR_CSR_DON; /* set done */
                if (tmr_iccs & TMR_CSR_IE) {           /* ie? */
                    tmr_int = TMR_SGL_INT_REQ;         /* set int req */
                    sim_debug(TMR_DB_INT, &tmr_dev, "tmr_incr() - INT=1\n");
                }
                tmr_icr = tmr_nicr; /* reload tir */
            }
        }
    }
    if ((tmr_iccs & (TMR_CSR_DON | TMR_CSR_IE)) != /* update int */
        (TMR_CSR_DON | TMR_CSR_IE)) {
        if (tmr_int) {
            tmr_int = 0;
            sim_debug(TMR_DB_INT, &tmr_dev, "iccs_wr() - INT=0\n");
        }
    }
}

/* Read the interval count register. While the timer runs the value is
   interpolated from the time left to the scheduled overflow, which depends on
   the calibrated instruction rate. The elapsed time is never allowed to fall
   below the instructions executed since the timer was scheduled divided by
   TMR_MAX_IPUS, and is kept below the scheduled period so ICR cannot reach
   overflow before the unit service routine runs. */
int32_t icr_rd(void)
{
    int32_t result;

    if (tmr_iccs & TMR_CSR_RUN) { /* running? */
        uint32_t usecs_remaining = (uint32_t)sim_activate_time_usecs(&tmr_unit);
        uint32_t elapsed = (uint32_t)(~usecs_remaining + 1) - tmr_sched_icr;
        double floor_usecs = (sim_gtime() - tmr_sched_gtime) / TMR_MAX_IPUS;

        if (floor_usecs > tmr_sched_period - 1.0)
            floor_usecs = tmr_sched_period - 1.0;
        if (floor_usecs > (double)elapsed)
            elapsed = (uint32_t)floor_usecs;
        if ((double)elapsed >= tmr_sched_period)
            elapsed = (uint32_t)(tmr_sched_period - 1.0);
        result = (int32_t)(tmr_sched_icr + elapsed);
    } else
        result = (int32_t)tmr_icr;
    sim_debug(TMR_DB_REG, &tmr_dev, "icr_rd() = 0x%08X%s\n", result,
              (tmr_iccs & TMR_CSR_RUN) ? " - interpolated" : "");
    return result;
}

int32_t nicr_rd(void)
{
    sim_debug(TMR_DB_REG, &tmr_dev, "nicr_rd() = 0x%08X\n", tmr_nicr);
    return (int32_t)tmr_nicr;
}

void nicr_wr(int32_t val)
{
    sim_debug(TMR_DB_REG, &tmr_dev, "nicr_wr(0x%08X)\n", val);
    tmr_nicr = (uint32_t)val;
}

/* Interval timer unit service */

static t_stat tmr_svc(UNIT *uptr)
{
    /* Generic unit service signature.
       This implementation does not use every parameter. */
    (void)uptr;

    sim_debug(TMR_DB_TICK, &tmr_dev, "tmr_svc()\n");
    tmxr_poll = tmr_poll * TMXR_MULT; /* set mux poll */
    if (tmr_iccs & TMR_CSR_DON)       /* done? set err */
        tmr_iccs = tmr_iccs | TMR_CSR_ERR;
    else
        tmr_iccs = tmr_iccs | TMR_CSR_DON; /* set done */
    if (tmr_iccs & TMR_CSR_RUN)            /* run? */
        tmr_sched(tmr_nicr);               /* reactivate */
    if (tmr_iccs & TMR_CSR_IE) {           /* ie? set int req */
        tmr_int = 1;
        sim_debug(TMR_DB_INT, &tmr_dev, "tmr_svc() - INT=1\n");
    } else
        tmr_int = 0;
    aio_set_interrupt_latency(tmr_poll * clk_tps); /* set interrrupt latency */
    return SCPE_OK;
}

/* Timer scheduling: start counting from nicr, which overflows after
   2^32 - nicr usecs (2^32 usecs when nicr is zero). */

static void tmr_sched(uint32_t nicr)
{
    double usecs = (nicr) ? (double)(~nicr + 1) : (double)0x100000000LL;

    tmr_sched_icr = nicr;
    tmr_sched_period = usecs;
    tmr_sched_gtime = sim_gtime();
    sim_debug(TMR_DB_SCHED, &tmr_dev, "tmr_sched(nicr=0x%08X-usecs=%.0f) - tps=%d\n", nicr, usecs, clk_tps);
    if (usecs == 10000.0)
        sim_clock_coschedule_tmr(&tmr_unit, TMR_CLK, 1);
    else
        sim_activate_after_d(&tmr_unit, usecs);
}

/* Interval timer reset */

static t_stat tmr_reset(DEVICE *dptr)
{
    /* Generic device reset signature.
       This implementation does not use every parameter. */
    (void)dptr;

    tmr_iccs = 0;
    tmr_nicr = 0;
    tmr_int = 0;
    sim_cancel(&tmr_unit); /* cancel timer */
    return SCPE_OK;
}

static const char *tmr_description(DEVICE *dptr)
{
    /* Generic device description signature.
       This implementation does not use every parameter. */
    (void)dptr;

    return "interval timer";
}
