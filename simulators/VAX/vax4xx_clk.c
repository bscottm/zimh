/* vax4xx_clk.c: KA4nn/KA4xx 100 Hz interval clock

   Copyright (c) 2019, Matt Burke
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

   clk          100Hz clock

   The KA410, KA420, KA43 and KA440 families (and the KA4nn simulators built
   from vax4nn_stddev.c) share this device: a 100 Hz tick with only an ICCS
   register (interrupt enable and done), driven by the calibrated clock.
*/

#include <stdint.h>

#include "vax_defs.h"
#include "vax4xx_clk.h"

#define CLKCSR_IMP (CSR_IE) /* real-time clock */
#define CLKCSR_RW  (CSR_IE)
#define CLK_DELAY  5000 /* 100 Hz */
#define TMXR_MULT  1    /* 100 Hz */

int32_t clk_csr = 0;                       /* control/status */
int32_t clk_tps = 100;                     /* ticks/second */
int32_t tmr_int = 0;                       /* interrupt */
int32_t tmxr_poll = CLK_DELAY * TMXR_MULT; /* term mux poll */
int32_t tmr_poll = CLK_DELAY;              /* pgm timer poll */

static t_stat clk_svc(UNIT *uptr);
static t_stat clk_reset(DEVICE *dptr);
static const char *clk_description(DEVICE *dptr);

/* CLK data structures

   clk_dev      CLK device descriptor
   clk_unit     CLK unit descriptor
   clk_reg      CLK register list
*/

UNIT clk_unit = { UDATA(&clk_svc, UNIT_IDLE, 0), CLK_DELAY };

REG clk_reg[] = {
    { HRDATAD(CSR, clk_csr, 16, "control/status register") },
    { FLDATAD(INT, tmr_int, 0, "interrupt request") },
    { FLDATAD(IE, clk_csr, CSR_V_IE, "interrupt enable flag (CSR<6>)") },
    { DRDATAD(TIME, clk_unit.wait, 24, "initial poll interval"), REG_NZ + PV_LEFT },
    { DRDATAD(POLL, tmr_poll, 24, "calibrated poll interval"), REG_NZ + PV_LEFT + REG_HRO },
    { DRDATAD(TPS, clk_tps, 8, "ticks per second (100)"), REG_NZ + PV_LEFT },
#if defined(SIM_ASYNCH_IO)
    { DRDATAD(ASYNCH, sim_asynch_enabled, 1, "asynch I/O enabled flag"), PV_LEFT },
    { DRDATAD(LATENCY, sim_asynch_latency, 32, "desired asynch interrupt latency"), PV_LEFT },
    { DRDATAD(INST_LATENCY, sim_asynch_inst_latency, 32, "calibrated instruction latency"), PV_LEFT },
#endif
    { NULL }
};

DEVICE clk_dev = {
    "CLK", &clk_unit, clk_reg, NULL,
    1, 0, 0, 0, 0, 0,
    NULL, NULL, &clk_reset,
    NULL, NULL, NULL,
    NULL, 0, 0, NULL, NULL, NULL, NULL, NULL, NULL,
    &clk_description
};

/* Clock MxPR routines

   iccs_rd/wr   interval timer
*/

int32_t iccs_rd(void)
{
    return (clk_csr & CLKCSR_IMP);
}

void iccs_wr(int32_t data)
{
    if ((data & CSR_IE) == 0)
        tmr_int = 0;
    if (data & CSR_DONE)
        sim_rtcn_tick_ack(20, TMR_CLK);
    clk_csr = (clk_csr & ~CLKCSR_RW) | (data & CLKCSR_RW);
    return;
}

/* Clock routines

   clk_svc          process event (clock tick)
   clk_reset        process reset
   clk_description  return device description
*/

static t_stat clk_svc(UNIT *uptr)
{
    int32_t t;

    if (clk_csr & CSR_IE)
        tmr_int = 1;
    t = sim_rtcn_calb(clk_tps, TMR_CLK);         /* calibrate clock */
    sim_activate_after(uptr, 1000000 / clk_tps); /* reactivate unit */
    tmr_poll = t;                                /* set tmr poll */
    tmxr_poll = t * TMXR_MULT;                   /* set mux poll */
    aio_set_interrupt_latency(tmr_poll * clk_tps); /* set interrrupt latency */
    return SCPE_OK;
}

/* Reset routine */

static t_stat clk_reset(DEVICE *dptr)
{
    /* Generic device reset signature.
       This implementation does not use every parameter. */
    (void)dptr;

    int32_t t;

    clk_csr = 0;
    tmr_int = 0;
    t = sim_rtcn_init_unit(&clk_unit, clk_unit.wait, TMR_CLK); /* init 100Hz timer */
    sim_activate_after(&clk_unit, 1000000 / clk_tps);          /* activate 100Hz unit */
    tmr_poll = t;                                              /* set tmr poll */
    tmxr_poll = t * TMXR_MULT;                                 /* set mux poll */
    return SCPE_OK;
}

static const char *clk_description(DEVICE *dptr)
{
    /* Generic device description signature.
       This implementation does not use every parameter. */
    (void)dptr;

    return "100hz clock tick";
}
