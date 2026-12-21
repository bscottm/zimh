/* vax_clk.c: MicroVAX 100 Hz interval clock core

   Copyright (c) 2009-2012, Matt Burke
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

   Shared by the KA610 and KA630 simulators (vax6xx_clk.c) and the KA655 /
   MicroVAX 3900 family (vax_stddev.c): a 100 Hz tick with only an ICCS
   register (interrupt enable and done), driven by the calibrated clock.  The
   interrupt request is the CLK bit of int_req.  The owning device supplies
   the DEVICE and UNIT and calls vax_clk_tick() / vax_clk_start().
*/

#include <stdint.h>

#include "vax_defs.h"
#include "vax_clk.h"

#define CLKCSR_IMP (CSR_IE)                /* real-time clock */
#define CLKCSR_RW (CSR_IE)

int32_t clk_csr = 0;                       /* control/status */
int32_t clk_tps = 100;                     /* ticks/second */
int32_t tmxr_poll = CLK_DELAY * TMXR_MULT; /* term mux poll */
int32_t tmr_poll = CLK_DELAY;              /* pgm timer poll */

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
        CLR_INT(CLK);
    if (data & CSR_DONE)                /* Interrupt Acked? */
        sim_rtcn_tick_ack(20, TMR_CLK); /* Let timers know */
    clk_csr = (clk_csr & ~CLKCSR_RW) | (data & CLKCSR_RW);
    return;
}

void vax_clk_tick(UNIT *uptr)
{
    int32_t t;

    if (clk_csr & CSR_IE)
        SET_INT(CLK);
    t = sim_rtcn_calb(clk_tps, TMR_CLK);           /* calibrate clock */
    sim_activate_after(uptr, 1000000 / clk_tps);   /* reactivate unit */
    tmr_poll = t;                                  /* set tmr poll */
    tmxr_poll = t * TMXR_MULT;                     /* set mux poll */
    aio_set_interrupt_latency(tmr_poll * clk_tps); /* set interrrupt latency */
}

void vax_clk_start(UNIT *uptr)
{
    int32_t t;

    t = sim_rtcn_init_unit(uptr, uptr->wait, TMR_CLK); /* init 100Hz timer */
    sim_activate_after(uptr, 1000000 / clk_tps);       /* activate 100Hz unit */
    tmr_poll = t;                                      /* set tmr poll */
    tmxr_poll = t * TMXR_MULT;                         /* set mux poll */
}
