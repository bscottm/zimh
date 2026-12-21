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
now lives in `vax4xx_clk.{c,h}` with `test_vax4xx_clk.c`. The same was
done for `vax610_stddev.c` and `vax630_stddev.c` (`vax6xx_clk.{c,h}`,
`test_vax6xx_clk.c`).

Measured by comparing the clock-related lines of each file:

| Files                                 | Clock code               |
|---------------------------------------|--------------------------|
| `vax_stddev.c`                        | similar, plus TODR attach/detach/help |

The 4nn/4xx pair sets `tmr_int` directly; the 610/630/`vax_stddev.c` group
uses `SET_INT(CLK)`/`CLR_INT(CLK)`. A shared `vax_clk.{c,h}` could take the
interrupt hooks as small macros or callbacks.

Beyond the clock, `vax4nn_stddev.c` and `vax4xx_stddev.c` are largely
duplicates as whole files, as are parts of `vax410/420/43/440_sysdev.c`
(each has its own `tmr_svc`/`tmr_sched` and `sysd_unit`). These deserve the
same treatment, one family at a time, each with a unit test like
`test_vax_icr.c` that includes the shared source with scripted time sources.

## Constraints

- Sources are compiled per simulator variant (UNIT layout, see
  `unit_layout_dependency.md`), so a shared file is listed in each
  simulator's `add_simulator()` sources, as `vax_icr.c` is.
- Keep behavior identical first; fix drift only as a separate, noted step
  (for example the 8200's `tmr_int = 3` on single-step overflow).
