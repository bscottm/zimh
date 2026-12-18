# UNIT layout depends on the simulator build

Status: a constraint, documented so the next module split respects it.

## Constraint

`UNIT` (`src/core/sim_defs.h`) is not the same struct in every simulator:

- `capac`, `pos` and `tape_eom` are `t_addr`, 32 bits normally and 64 bits
  for simulators built with `SIM_ADDR64`. Every field after `capac` moves
  with that width (and its alignment): `cancel`, `event_queued`,
  `usecs_remaining`, `uname`, `dptr`, `dctrl` and `a_is_active`.
- With `SIM_ASYNCH_IO`, `a_check_completion` and the polling fields are
  present at the end; without it they are not.

Code that reads or writes those fields has to be compiled with the same
`t_addr` width and `SIM_ASYNCH_IO` setting as the simulator that calls it.
Linking a 32-bit-address build of such code into a 64-bit-address simulator
compiles and links without complaint, and then reads the wrong bytes: a
`UNIT` that never looks queued, a garbage `usecs_remaining`, or an abort in
`sim_cancel` ("Cancel failed").

`sizeof(UNIT)` differs too, but is rarely the problem: look for any
`uptr->field` past `dynflags` in a shared library.

## What this means for the build

The sources in `src/simevents/` that touch a `UNIT` (`sim_events.c`,
`event_queue.c`) are compiled into the per-variant core libraries (the
`simh*.lib` set), along with `scp.c`, so each simulator gets the layout that
matches its own `t_addr`. They must not go into one library shared by every
simulator. A first attempt made `simevents` its own library and was undone for
this reason.

Sources with no `UNIT` dependency (`minheap.c`, and `wallclock.c` if it
stays free of `UNIT` fields past `dynflags`) could be shared. Check each file
before moving it; `UNIT::next`, `action` and `dynflags` come before
`capac` and are stable, which is why they are safe.

## How to lift it

1. **Fixed-width address fields.** Declare `capac`, `pos` and `tape_eom` as
   `uint64_t` in every build. Nothing takes the address of those fields, and
   the positional `UDATA(...)` initializers keep their order. What must be
   checked first: (a) `SAVE` and `RESTORE` write these fields, so the saved
   format must not change; if the writer casts to `t_addr` explicitly the
   format is unchanged, and if it writes the field's own size it changes;
   (b) arithmetic that used to wrap at 32 bits; (c) `%d`-style formats that
   print those fields. A static assertion on the offsets of `cancel`,
   `event_queued` and `usecs_remaining` would then keep the property true.
2. **Make `a_check_completion` unconditional**, as `a_is_active` already is.
   This goes away on its own with slice 3 of
   `projects/AIO_DIO_UNIFICATION.md` (removing `SIM_ASYNCH_IO`).
3. **Accessors.** The code behind `sim_events.h` could reach the fields
   through out-of-line accessors compiled with the simulator, so the shared
   code never sees `UNIT`'s layout. This needs `event_queued` to move out of
   `UNIT` (a side table keyed by the heap), which is a larger change.

Until 1 and 2 are done, the number of variant libraries is the product of
the address width and `SIM_ASYNCH_IO`, and any new module that reads `UNIT`
fields past `dynflags` joins them.
