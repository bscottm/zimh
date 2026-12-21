/* vax_clk.h: MicroVAX 100 Hz interval clock core */
// SPDX-FileCopyrightText: 2009-2012 Matt Burke
// SPDX-FileCopyrightText: 1998-2008 Robert M Supnik
// SPDX-License-Identifier: X11

#ifndef VAX_CLK_H_
#    define VAX_CLK_H_ 1

#    include <stdint.h>

#    include "sim_defs.h"

#    define CLK_DELAY 5000 /* 100 Hz */
#    define TMXR_MULT 1    /* 100 Hz */

extern int32_t clk_csr;    /* control/status */
extern int32_t clk_tps;    /* ticks/second */
extern int32_t tmxr_poll;  /* term mux poll */
extern int32_t tmr_poll;   /* pgm timer poll */

/* Read and write the interval clock control/status register. */
int32_t iccs_rd(void);
void iccs_wr(int32_t data);

/*
 * Process one clock tick on "uptr": raise the interrupt if enabled,
 * calibrate, reactivate the unit and update the poll intervals.
 */
void vax_clk_tick(UNIT *uptr);

/* Initialize the calibrated 100 Hz timer on "uptr" and activate it. */
void vax_clk_start(UNIT *uptr);

#endif /* VAX_CLK_H_ */
