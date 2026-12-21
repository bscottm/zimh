/* vax4xx_tir.c: KA420/KA43 16-bit interval timer

   Copyright (c) 2019, Matt Burke
   Copyright (c) 1998-2008, Robert M Supnik

   This module is shared by the KA420 and KA43 system devices.
*/
// SPDX-FileCopyrightText: 2019 Matt Burke
// SPDX-FileCopyrightText: 1998-2008 Robert M Supnik
// SPDX-License-Identifier: X11

#include <stdbool.h>
#include <stdint.h>

#include "vax_defs.h"
#include "vax4xx_tir.h"

#define TMR_INC 10000  /* usec/interval */

uint32_t tmr_tir = 0;  /* curr interval */
bool tmr_inst = false; /* wait instructions vs usecs */

uint32_t tir_rd(UNIT *uptr)
{
    uint32_t usecs_remaining;

    if (ADDR_IS_ROM(fault_PC) && tmr_inst) /* ROM and waiting instrs? */
        usecs_remaining = sim_activate_time(uptr) - 1;
    else
        usecs_remaining = (uint32_t)sim_activate_time_usecs(uptr);
    return (~usecs_remaining + 1) & 0xFFFF;
}

void tir_sched(UNIT *uptr)
{
    uint32_t usecs_sched = tmr_tir ? (~tmr_tir + 1) : 0xFFFF;

    tmr_tir = 0;
    if (ADDR_IS_ROM(fault_PC) && (usecs_sched < TMR_INC)) {
        tmr_inst = true; /* wait for instructions */
        sim_activate(uptr, usecs_sched);
    } else {
        tmr_inst = false;
        sim_activate_after(uptr, usecs_sched);
    }
}

t_stat tir_svc(UNIT *uptr)
{
    tir_sched(uptr); /* reactivate */
    return SCPE_OK;
}
