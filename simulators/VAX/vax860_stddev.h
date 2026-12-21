/* vax860_stddev.h: VAX 8600 standard device interfaces */
// SPDX-FileCopyrightText: 2011-2012 Matt Burke
// SPDX-License-Identifier: X11

#ifndef VAX860_STDDEV_H_
#define VAX860_STDDEV_H_ 1

#include <stdint.h>

#include "vax_icr.h"

extern int32_t csi_int;
extern int32_t tti_int;
extern int32_t tto_int;

int32_t rxcs_rd(void);
void rxcs_wr(int32_t data);
int32_t rxdb_rd(void);
int32_t stxcs_rd(void);
void stxcs_wr(int32_t data);
int32_t stxdb_rd(void);
void stxdb_wr(int32_t data);
int32_t todr_rd(void);
void todr_wr(int32_t data);
int32_t txcs_rd(void);
void txcs_wr(int32_t data);
void txdb_wr(int32_t data);

#endif /* VAX860_STDDEV_H_ */
