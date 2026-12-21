# VAX clock and timer consolidation

Status: open. Follow-up to `vax_icr.{c,h}`, which consolidated the
programmable interval timer (ICCS/ICR/NICR) of the 11/730, 11/750, 11/780,
8200 and 8600.

## What is already shared

`simulators/VAX/vax_icr.{c,h}`: the TMR device, `iccs_rd/wr`, `icr_rd`,
`nicr_rd/wr`, the service routine and scheduling. Unit tests:
`tests/unit/simulators/VAX/test_vax_icr.c`.

## The MicroVAX and VAXstation clock is a different design

These simulators have no ICR or NICR. They have a 100 Hz tick clock with
only an ICCS (`clk_csr`, IE and DONE bits). EVKAA never runs on them, so the
ICR free-run problem fixed in `vax_icr.c` cannot occur there. If a diagnostic
suite for them turns up, revisit.

## Duplicate clock code still to consolidate

Done: `vax4nn_stddev.c` and `vax4xx_stddev.c` had identical clock code; it
now lives in `vax4xx_clk.{c,h}` with tests in `test_vax4xx_stddev_behavior.c`. The same was
done for `vax610_stddev.c` and `vax630_stddev.c` (`vax6xx_clk.{c,h}`,
`test_vax_rom_byte_write_behavior.c`).

Done: `vax_stddev.c` (MicroVAX 3900 family) now shares the ICCS and tick code
with the 610/630 through `vax_clk.{c,h}`; `vax6xx_clk.c` keeps only the
MicroVAX I/II device and `vax_stddev.c` keeps its TODR, TOY file and
attach/detach/help. that test includes `vax_clk.c`, so the core
is covered by the existing test.

Done: the 16-bit interval timer (`tmr_tir`, `tmr_inst`, read, schedule and
service) was identical in `vax420_sysdev.c` and `vax43_sysdev.c`; it now
lives in `vax4xx_tir.{c,h}` and is exercised by the existing 420 and 43
sysdev behavior tests. `vax410_sysdev.c` has no such timer and
`vax440_sysdev.c` only fakes TIR with a counter, so neither can share it.
The 440 could adopt `vax4xx_tir` if a real timer is ever wanted there.

The 4nn/4xx pair sets `tmr_int` directly while the others use
`SET_INT(CLK)`/`CLR_INT(CLK)`, so they stay separate cores.

Remaining: `vax4nn_stddev.c` and `vax4xx_stddev.c` are largely duplicates as
whole files (left separate for now, there may be a reason). Each family
should get the same treatment, one at a time, with a unit test that
includes the shared source with scripted time sources.

## Constraints

- Sources are compiled per simulator variant (UNIT layout, see
  `unit_layout_dependency.md`), so a shared file is listed in each
  simulator's `add_simulator()` sources, as `vax_icr.c` is.
- Keep behavior identical first; fix drift only as a separate, noted step
  (for example the 8200's `tmr_int = 3` on single-step overflow).
