/* vax4xx_tir.h: KA420/KA43 16-bit interval timer interfaces */
// SPDX-FileCopyrightText: 2019 Matt Burke
// SPDX-FileCopyrightText: 1998-2008 Robert M Supnik
// SPDX-License-Identifier: X11

#ifndef VAX4XX_TIR_H_
#    define VAX4XX_TIR_H_ 1

#    include <stdbool.h>
#    include <stdint.h>

#    include "sim_defs.h"

/* Interval written by the guest; zero once the timer has been scheduled. */
extern uint32_t tmr_tir;

/* True while the timer waits in instructions (ROM) rather than usecs. */
extern bool tmr_inst;

/*
 * Read the current timer value (low 16 bits of the elapsed count) for the
 * timer driven by "uptr".
 */
uint32_t tir_rd(UNIT *uptr);

/*
 * (Re)start the timer on "uptr" from tmr_tir.  Short delays issued from ROM
 * wait in instructions, everything else waits in microseconds.
 */
void tir_sched(UNIT *uptr);

/* Unit service routine: the timer wrapped, so start the next interval. */
t_stat tir_svc(UNIT *uptr);

#endif /* VAX4XX_TIR_H_ */
