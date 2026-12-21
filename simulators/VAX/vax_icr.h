/* vax_icr.h: VAX programmable interval timer (ICCS/ICR/NICR) interfaces */
// SPDX-FileCopyrightText: 2011-2012 Matt Burke
// SPDX-License-Identifier: X11

#ifndef VAX_ICR_H_
#define VAX_ICR_H_ 1

#include <stdint.h>

#include "sim_defs.h"

#define CLK_DELAY 5000 /* 100 Hz */
#define TMXR_MULT 1    /* 100 Hz */

/* Clock state shared between the interval timer (TMR) and the time of day
   clock (TODR) devices of each simulator; defined by its *_stddev.c. */
extern int32_t clk_tps;    /* ticks/second */
extern int32_t tmxr_poll;  /* term mux poll */
extern int32_t tmr_poll;   /* pgm timer poll */

/* Interval timer interrupt request, tested by the system bus code. */
extern int32_t tmr_int;

extern DEVICE tmr_dev;

int32_t iccs_rd(void);
void iccs_wr(int32_t data);
int32_t icr_rd(void);
int32_t nicr_rd(void);
void nicr_wr(int32_t data);

#endif /* VAX_ICR_H_ */
