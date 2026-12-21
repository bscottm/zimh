/* vax4nn_stddev.c: KA4nn standard devices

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

   rom          bootstrap ROM (no registers)
   nvr          non-volatile ROM (no registers)
   clk          100Hz clock (vax4xx_clk.c)
*/

#include <stdint.h>

#include "vax_defs.h"
#include "vax4nn_stddev.h"
#include "vax4nn_stddev_internal.h"
#include "uint_bits.h"

#define UNIT_V_NODELAY  (UNIT_V_UF + 0)                 /* ROM access equal to RAM access */
#define UNIT_NODELAY    (1u << UNIT_V_NODELAY)


uint32_t *rom = NULL;                                   /* boot ROM */
uint8_t *nvr = NULL;                                    /* non-volatile mem */

static t_stat rom_ex (t_value *vptr, t_addr exta, UNIT *uptr, int32_t sw);
static t_stat rom_dep (t_value val, t_addr exta, UNIT *uptr, int32_t sw);
static t_stat rom_reset (DEVICE *dptr);
static t_stat rom_help (FILE *st, DEVICE *dptr, UNIT *uptr, int32_t flag, const char *cptr);
static const char *rom_description (DEVICE *dptr);
static t_stat nvr_ex (t_value *vptr, t_addr exta, UNIT *uptr, int32_t sw);
static t_stat nvr_dep (t_value val, t_addr exta, UNIT *uptr, int32_t sw);
static t_stat nvr_reset (DEVICE *dptr);
static t_stat nvr_help (FILE *st, DEVICE *dptr, UNIT *uptr, int32_t flag, const char *cptr);
static t_stat nvr_attach (UNIT *uptr, const char *cptr);
static t_stat nvr_detach (UNIT *uptr);
static const char *nvr_description (DEVICE *dptr);

/* ROM data structures

   rom_dev      ROM device descriptor
   rom_unit     ROM units
   rom_reg      ROM register list
*/

UNIT rom_unit = { UDATA (NULL, UNIT_FIX+UNIT_BINK, ROMSIZE) };

REG rom_reg[] = {
    { NULL }
    };

MTAB rom_mod[] = {
    { UNIT_NODELAY, UNIT_NODELAY, "fast access", "NODELAY", NULL, NULL, NULL, "Disable calibrated ROM access speed" },
    { UNIT_NODELAY, 0, "1usec calibrated access", "DELAY",  NULL, NULL, NULL, "Enable calibrated ROM access speed" },
    { 0 }
    };

DEVICE rom_dev = {
    "ROM", &rom_unit, rom_reg, rom_mod,
    1, 16, ROMAWIDTH, 4, 16, 32,
    &rom_ex, &rom_dep, &rom_reset,
    NULL, NULL, NULL,
    NULL, 0, 0, NULL, NULL, NULL, &rom_help, NULL, NULL,
    &rom_description
    };

/* NVR data structures

   nvr_dev      NVR device descriptor
   nvr_unit     NVR units
   nvr_reg      NVR register list
*/

UNIT nvr_unit =
    { UDATA (NULL, UNIT_FIX+UNIT_BINK, NVRSIZE) };

REG nvr_reg[] = {
    { NULL }
    };

DEVICE nvr_dev = {
    "NVR", &nvr_unit, nvr_reg, NULL,
    1, 16, NVRAWIDTH, 4, 16, 8,
    &nvr_ex, &nvr_dep, &nvr_reset,
    NULL, &nvr_attach, &nvr_detach,
    NULL, 0, 0, NULL, NULL, NULL, &nvr_help, NULL, NULL,
    &nvr_description
    };

/* ROM: read only memory - stored in a buffered file
   Register space access routines see ROM twice

   ROM access has been 'regulated' to about 1Mhz to avoid issues
   with testing the interval timers in self-test.  Specifically,
   the VAX boot ROM (ka4xx.bin) contains code which presumes that
   the VAX runs at a particular slower speed when code is running
   from ROM (which is not cached).  These assumptions are built
   into instruction based timing loops. As the host platform gets
   much faster than the original VAX, the assumptions embedded in
   these code loops are no longer valid.

   Code has been added to the ROM implementation to limit CPU speed
   to about 500K instructions per second.  This heads off any future
   issues with the embedded timing loops.
*/

int32_t rom_rd (int32_t pa)
{
uint32_t rg = (((uint32_t) pa - ROMBASE) & ROMAMASK) >> 2;
uint32_t val = rom[rg];

if (rom_unit.flags & UNIT_NODELAY)
    return (int32_t) val;

return sim_rom_read_with_delay (val);
}

void rom_wr_B (int32_t pa, int32_t val)
{
uint32_t addr = (uint32_t) pa;
uint32_t rg = ((addr - ROMBASE) & ROMAMASK) >> 2;

rom[rg] = u32_put_addr_u8_le (rom[rg], (uint32_t) val, addr);
return;
}

/* ROM examine */

static t_stat rom_ex (t_value *vptr, t_addr exta, UNIT *uptr, int32_t sw)
{
/* Generic examine signature.
   This implementation does not use every parameter. */
(void) uptr;
(void) sw;

uint32_t addr = (uint32_t) exta;

if ((vptr == NULL) || (addr & 03))
    return SCPE_ARG;
if (addr >= ROMSIZE)
    return SCPE_NXM;
*vptr = rom[addr >> 2];
return SCPE_OK;
}

/* ROM deposit */

static t_stat rom_dep (t_value val, t_addr exta, UNIT *uptr, int32_t sw)
{
/* Generic deposit signature.
   This implementation does not use every parameter. */
(void) uptr;
(void) sw;

uint32_t addr = (uint32_t) exta;

if (addr & 03)
    return SCPE_ARG;
if (addr >= ROMSIZE)
    return SCPE_NXM;
rom[addr >> 2] = (uint32_t) val;
return SCPE_OK;
}

/* ROM reset */

static t_stat rom_reset (DEVICE *dptr)
{
/* Generic device reset signature.
   This implementation does not use every parameter. */
(void) dptr;

if (rom == NULL)
    rom = (uint32_t *) calloc (ROMSIZE >> 2, sizeof (uint32_t));
if (rom == NULL)
    return SCPE_MEM;
return SCPE_OK;
}

static t_stat rom_help (FILE *st, DEVICE *dptr, UNIT *uptr, int32_t flag, const char *cptr)
{
/* Generic device help signature.
   This implementation does not use every parameter. */
(void) uptr;
(void) flag;
(void) cptr;

fprintf (st, "Read-only memory (ROM)\n\n");
fprintf (st, "The boot ROM consists of a single unit, simulating the 256KB boot ROM.  It has\n");
fprintf (st, "no registers.  The boot ROM is loaded with a binary byte stream using the \n");
fprintf (st, "LOAD -r command:\n\n");
fprintf (st, "   LOAD -r KA410.BIN      load ROM image KA410.BIN\n\n");
fprintf (st, "When the simulator starts running (via the BOOT command), if the ROM has\n");
fprintf (st, "not yet been loaded, an attempt will be made to automatically load the\n");
fprintf (st, "ROM image from the file ka410.bin in the current working directory.\n");
fprintf (st, "If that load attempt fails, then a copy of the missing ROM file is\n");
fprintf (st, "written to the current directory and the load attempt is retried.\n\n");
fprintf (st, "ROM accesses a use a calibrated delay that slows ROM-based execution to\n");
fprintf (st, "about 500K instructions per second.  This delay is required to make the\n");
fprintf (st, "power-up self-test routines run correctly on very fast hosts.\n");
fprint_set_help (st, dptr);
return SCPE_OK;
}

static const char *rom_description (DEVICE *dptr)
{
/* Generic device description signature.
   This implementation does not use every parameter. */
(void) dptr;

return "read-only memory";
}

/* NVR: non-volatile RAM - stored in a buffered file */

int32_t nvr_rd (int32_t pa)
{
int32_t rg = (pa - NVRBASE) >> 2;
int32_t val;

val = nvr[rg];
if (rg < 0x40)                                          /* network addr */
    val = val | (nar_rd (pa) << 8);
return val;
}

void nvr_wr (int32_t pa, int32_t val, int32_t lnt)
{
/* Register write signature.
   This implementation does not use every parameter. */
(void) lnt;

int32_t rg = (pa - NVRBASE) >> 2;
nvr[rg] = (val & BMASK);
}

/* NVR examine */

static t_stat nvr_ex (t_value *vptr, t_addr exta, UNIT *uptr, int32_t sw)
{
/* Generic examine signature.
   This implementation does not use every parameter. */
(void) uptr;
(void) sw;

uint32_t addr = (uint32_t) exta;

if ((vptr == NULL) || (addr & 03))
    return SCPE_ARG;
if (addr >= NVRSIZE)
    return SCPE_NXM;
*vptr = nvr[addr >> 2];
return SCPE_OK;
}

/* NVR deposit */

static t_stat nvr_dep (t_value val, t_addr exta, UNIT *uptr, int32_t sw)
{
/* Generic deposit signature.
   This implementation does not use every parameter. */
(void) uptr;
(void) sw;

uint32_t addr = (uint32_t) exta;

if (addr & 03)
    return SCPE_ARG;
if (addr >= NVRSIZE)
    return SCPE_NXM;
nvr[addr >> 2] = (uint32_t) val;
return SCPE_OK;
}

/* NVR reset */

static t_stat nvr_reset (DEVICE *dptr)
{
/* Generic device reset signature.
   This implementation does not use every parameter. */
(void) dptr;

if (nvr == NULL) {
    nvr = (uint8_t *) calloc (NVRSIZE >> 2, sizeof (uint32_t));
    nvr_unit.filebuf = nvr;
    }
if (nvr == NULL)
    return SCPE_MEM;
return SCPE_OK;
}

static t_stat nvr_help (FILE *st, DEVICE *dptr, UNIT *uptr, int32_t flag, const char *cptr)
{
/* Generic device help signature.
   This implementation does not use every parameter. */
(void) dptr;
(void) uptr;
(void) flag;
(void) cptr;

fprintf (st, "Non-volatile Memory (NVR)\n\n");
fprintf (st, "The NVR simulates %d bytes of battery-backed up memory.\n", NVRSIZE);
fprintf (st, "When the simulator starts, NVR is cleared to 0, and the battery-low indicator\n");
fprintf (st, "is set.  Alternately, NVR can be attached to a file.  This allows the NVR\n");
fprintf (st, "state to be preserved across simulator runs.  Successfully attaching an NVR\n");
fprintf (st, "image clears the battery-low indicator.\n\n");
return SCPE_OK;
}

/* NVR attach */

static t_stat nvr_attach (UNIT *uptr, const char *cptr)
{
t_stat r;

uptr->flags = uptr->flags | (UNIT_ATTABLE | UNIT_BUFABLE);
r = attach_unit (uptr, cptr);
if (r != SCPE_OK)
    uptr->flags = uptr->flags & ~(UNIT_ATTABLE | UNIT_BUFABLE);
else {
    uptr->hwmark = (uint32_t) uptr->capac;
    wtc_set_valid ();
    }
return r;
}

/* NVR detach */

static t_stat nvr_detach (UNIT *uptr)
{
t_stat r;

r = detach_unit (uptr);
if ((uptr->flags & UNIT_ATT) == 0) {
    uptr->flags = uptr->flags & ~(UNIT_ATTABLE | UNIT_BUFABLE);
    wtc_set_invalid ();
    }
return r;
}

static const char *nvr_description (DEVICE *dptr)
{
/* Generic device description signature.
   This implementation does not use every parameter. */
(void) dptr;

return "non-volatile memory";
}

/* Dummy I/O space functions */

int32_t ReadIO (uint32_t pa, int32_t lnt)
{
/* Dummy I/O read signature.
   This implementation does not use every parameter. */
(void) pa;
(void) lnt;

return 0;
}

void WriteIO (uint32_t pa, int32_t val, int32_t lnt)
{
/* Dummy I/O write signature.
   This implementation does not use every parameter. */
(void) pa;
(void) val;
(void) lnt;

return;
}

int32_t ReadIOU (uint32_t pa, int32_t lnt)
{
/* Dummy unaligned I/O read signature.
   This implementation does not use every parameter. */
(void) pa;
(void) lnt;

return 0;
}

void WriteIOU (uint32_t pa, int32_t val, int32_t lnt)
{
/* Dummy unaligned I/O write signature.
   This implementation does not use every parameter. */
(void) pa;
(void) val;
(void) lnt;

return;
}
