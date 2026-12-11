# SEL32 tape density is written to the wrong bits of `dynflags`

Found while adding `UNIT::event_queued` (step 4 of
`projects/clock_queue_heap.md`), which first tried to use a bit of
`UNIT::dynflags` and collided with this.

## Problem

`simulators/SEL32/sel32_mt.c`, in `mt_ini()`:

```c
if (MT_DENS(uptr->dynflags) == 0)
    uptr->dynflags |= MT_DENS_6250 << UNIT_S_DF_TAPE;
```

`UNIT_S_DF_TAPE` (3) is the *size* of the tape-density field. The field's bit
offset is `UNIT_V_DF_TAPE` (10). Shifting by the size puts the density code in
bits 3-5 instead of 10-12, so:

- `MT_DENS(uptr->dynflags)` still reads 0 afterwards, so the "default to 6250"
  never takes effect, and the test above is true on every `mt_ini()`;
- bit 5 (`0x20`) of `dynflags` is set on every SEL32 tape unit, which is a bit
  the rest of the tree treats as free.

It has been harmless only because nothing read those bits.

## Fix

Use `UNIT_V_DF_TAPE`, or better the existing `MT_DENS` setter if there is one.
This **changes behavior**: units will start at 6250 bpi as intended, where
today the density reads as unset. Check the SEL32 tape tests and the boot
scripts before making the change, and give it its own commit.

## Related

`dynflags` is a shared namespace that device code writes into directly (tape
density, format and ANSI type; TMXR flags; disk flags), with no registry of
which bits are taken. The next feature that wants a bit will hit the same
problem. Consider a short table of the allocated bits in `sim_defs.h`, and
asserting in debug builds that devices only change bits they own.
