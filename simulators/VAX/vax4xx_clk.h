/* vax4xx_clk.h: KA4nn/KA4xx 100 Hz interval clock interfaces */
// SPDX-FileCopyrightText: 2019 Matt Burke
// SPDX-FileCopyrightText: 1998-2008 Robert M Supnik
// SPDX-License-Identifier: X11

#ifndef VAX4XX_CLK_H_
#define VAX4XX_CLK_H_ 1

#include <stdint.h>

#include "sim_defs.h"

/* Interval clock interrupt request, tested by the system bus code. */
extern int32_t tmr_int;

extern DEVICE clk_dev;

/*
 * Read and write the KA4nn/KA4xx interval clock control/status register.
 * The legacy VAX I/O interface pattern uses signed int32_t parameters and
 * return values, but the register contents are guest-visible bit patterns.
 */
int32_t iccs_rd(void);
void iccs_wr(int32_t data);

#endif /* VAX4XX_CLK_H_ */
