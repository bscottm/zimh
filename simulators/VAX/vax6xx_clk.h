/* vax6xx_clk.h: MicroVAX I/II 100 Hz interval clock interfaces */
// SPDX-FileCopyrightText: 2009-2012 Matt Burke
// SPDX-License-Identifier: X11

#ifndef VAX6XX_CLK_H_
#define VAX6XX_CLK_H_ 1

#include <stdint.h>

#include "sim_defs.h"

extern DEVICE clk_dev;

/* Read and write the interval clock control/status register. */
int32_t iccs_rd(void);
void iccs_wr(int32_t data);

#endif /* VAX6XX_CLK_H_ */
