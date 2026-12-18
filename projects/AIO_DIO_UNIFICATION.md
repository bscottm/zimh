# AIO/DIO Unification

Status: the event-queue half is **done**; the compile-time split is not.

Done (see `projects/clock_queue_heap.md` and `projects/sim_burst_api.md`):

- The instruction event queue is one min-heap keyed on absolute time
  (`src/simevents/event_queue.c`). The linked list, `QUEUE_LIST_END`,
  `UNIT::a_next`, `a_is_queued`, `a_event_time`, `a_activate_call`,
  `sim_asynch_queue`, `aio_init_unit` and the lock-free two-phase stack are
  gone, along with the hand-rolled compare-and-swap that went with them.
- A worker thread posts a UNIT with `sim_aio_post()`, straight into the heap
  under a mutex (`src/runtime/sim_aio.c`). There is no second phase and no
  `aio_check_event()`. A UNIT on the queue is marked by `UNIT::event_queued`.
- The CPU partition for the instruction loop and the I/O threads claims a
  CPU per process, so two simulators on one host no longer share one
  (`src/lib/sim_threads.c`).

Still to do: remove `SIM_ASYNCH_IO` itself, give every unit a uniform way to
stop its worker thread, and share the worker-thread plumbing. `UNIT::next`
remains, as the link of the coscheduled-clock lists only.

## Problem

`SIM_ASYNCH_IO` is a compile-time macro that decides, at build time, whether a
simulator has the asynchronous I/O (AIO) machinery. When it is undefined the
`AIO_*` macros in `src/include/sim_aio.h` collapse to nothing, the `UNIT`
loses its `a_*` fields, and every `_a`-suffixed entry point
(`sim_disk_rdsect_a`, `sim_tape_rdrecf_a`, ...) calls the synchronous routine
inline and invokes the callback at once.

On both supported platforms this split is close to fictional.
`cmake/os-features.cmake` defines `SIM_ASYNCH_IO` (and `USE_READER_THREAD`)
whenever a pthreads or C11-threads target is found, which is always on recent
POSIX and recent Windows. Meanwhile `sim_asynch_enabled` is already a
*runtime* bool, toggled by `SET ASYNCH` / `SET NOASYNCH` (`sim_set_asynch` in
`src/core/scp.c`). We carry a second compile-time universe for a behavior
that is otherwise runtime-switchable. (Some builds still lack it: `pdp8` is
built without `SIM_ASYNCH_IO`, so it never reaches the thread-affinity code.)

Goal: delete the `SIM_ASYNCH_IO` branch. One binary, always built with the
threading machinery, with the AIO/DIO choice made at runtime: explicitly via
`SET NOASYNCH`, or because a feasibility flag, `sim_async_preference`, forbids
async when the partitioner finds only one usable CPU. DIO is not dead code to
delete; it is what runs whenever async is not both requested and feasible.

## Blast radius

`SIM_ASYNCH_IO` is still referenced in about 34 files outside `docs/` and
`projects/` (88 occurrences; re-count before starting):

- Core (`src/core`, `src/runtime`, `src/simevents`, `cmake`): `sim_aio.h`,
  `scp.c`, `sim_defs.h`, `sim_console.c`, `sim_disk.c`, `sim_tape.c`,
  `sim_ether.c`, `sim_tmxr.c`/`.h`, `sim_timer.c`/`.h`, `sim_aio.c`,
  `event_queue.c`, `sim_events.c`, `sim_frontpanel.c`,
  `cmake/add_simulator.cmake`, `cmake/os-features.cmake`.
- Devices: a conditional register-table block in each of the VAX
  `*_stddev.c` files (the `ASYNCH`/`LATENCY` registers), `pdp11_xq.c`/`.h`
  (a polling-interval constant), and `sel32_cpu.c`/`sel32_ipu.c`.
- Tests: `test_sim_tape.c` (4 gated blocks), `test_sim_aio.c`, and the VAX
  unit-test `CMakeLists.txt`, which injects the define.

No device implements its own locking or thread lifecycle; that is centralized
in `sim_disk.c`, `sim_tape.c`, `sim_console.c`, `sim_timer.c`, `sim_tmxr.c`
and `sim_ether.c`. Device files only need their guards dropped. The coverage
gap `projects/SYM_TAPE_FIXES.md` names for the asynchronous path of
`sim_tape.c` exists because that path compiles only in a different binary
from the rest of the suite.

## Remaining design issues

1. **Per-device duplicated threading plumbing.** `disk_context` and
   `tape_context` each hand-roll an `io_lock`/`io_cond`/worker-loop, and each
   file defines its own `AIO_CALLSETUP`/`AIO_CALL` macro pair; the console
   poll thread does the same again. This should be one shared worker-queue
   helper that device libraries configure with a callback.
2. **No uniform teardown of worker threads.** See the next section.

## Teardown hook

Stopping a worker thread when async is turned off is not one operation:

- `sim_disk.c` and `sim_tape.c` do the real work in `sim_disk_clr_async` and
  `sim_tape_clr_async`, but `sim_set_asynch` never calls them. It only calls
  `uptr->io_flush`, and it works because each device's `io_flush` happens to
  call its `_clr_async` first. A device that forgot would leak a running
  thread on `SET NOASYNCH`, with no error.
- The console poll thread has its own stop function (`console_poll_stop`),
  reached from `sim_ttcmd`, not from `SET NOASYNCH`.
- `sim_ether.c` has no teardown at all. Its reader and writer threads read
  `sim_asynch_enabled` once, at attach time, and are joined only at detach.
  That is why `sim_set_asynch` refuses to run while an Ethernet device is
  attached (`SCPE_ALATT`, "Can't change asynch mode with %s device attached").

Once `sim_asynch_enabled` is the only thing separating "worker threads
running" from "not running", `SET NOASYNCH` must reliably stop every worker
thread of every attached unit, or the refusal has to stay forever.

Add an optional `UNIT` function pointer next to `cancel` and `io_flush`:

```c
t_stat (*a_clear_async)(UNIT *uptr); /* stop this unit's AIO worker
                                        thread(s); NULL if it has none */
```

`NULL` (not a shared no-op stub) is the right "no worker" value. The `a_*`
fields sit at the end of `UNIT`, past anything a static initializer reaches,
so every existing `UNIT` declaration already zero-initializes it. Call sites
guard it as `cancel` and `io_flush` already are. `sim_disk_set_async` and
`sim_tape_set_async` assign it where they start the worker, as they already
assign `io_flush`; the console poll stop and a new Ethernet clear function
plug into the same field, which lets the `SCPE_ALATT` refusal be dropped.

This hook is additive and independent of removing `SIM_ASYNCH_IO`. It
becomes mandatory once threads start and stop purely at runtime.

## Open decisions

- **Worker threads when `sim_async_preference` is false.** Either start no
  per-device worker threads, with every `_a` entry point running inline as
  DIO does today, or start them and skip the affinity pinning. Recommended:
  start none. `sim_asynch_enabled == false` should mean "no AIO threads
  exist", not "AIO threads exist but are quiet".
- **Order against `projects/ASYNC_IDENTIFIER_RENAME.md`.** That plan renames
  `SIM_ASYNCH_IO` and friends and keeps the conditional compilation. If this
  plan goes first the rename's macro slice is moot; if the rename goes first,
  "delete `SIM_ASYNC_IO`" becomes slice 3 here. Choose the order explicitly,
  not both at once.

## Proposed slices

1. **Introduce `sim_async_preference`.** Compute it once at startup from the
   partitioner (false when only one CPU is usable); make `sim_set_asynch`
   refuse to enable async when it is false. Additive.
2. **Add `UNIT::a_clear_async`.** Wire disk, tape, console and a new Ethernet
   clear function; make `sim_set_asynch` call it on every attached unit when
   disabling async; drop the `SCPE_ALATT` Ethernet refusal. Additive, and
   closes a real thread-leak gap in the current build.
3. **Collapse `SIM_ASYNCH_IO` to always on.** Remove the `#else` branch of
   every `AIO_*` macro in `sim_aio.h`, the conditional around the `UNIT` `a_*`
   fields and `AIO_TLS`, and the macro in `cmake/os-features.cmake`.
4. **Make `sim_asynch_enabled == false` suppress thread creation**, using
   slice 2's hook to join the threads before restarting or exiting.
5. **Strip the device guards** in the VAX `*_stddev.c` files, `pdp11_xq`,
   and the SEL32 CPU files.
6. **Deduplicate worker-thread plumbing** into one shared helper that
   `sim_disk.c`, `sim_tape.c` and the console call.
7. **Documentation.** Rewrite `docs/history/0readmeAsynchIO.txt` (or fold
   its still-relevant content into `docs/developers/writing_a_simulator.md`)
   for the runtime-switched model, and update `projects/SYM_TAPE_FIXES.md`.

## Related plans

- `projects/ASYNC_IDENTIFIER_RENAME.md`: see "Open decisions".
- `projects/SYM_TAPE_FIXES.md`: its asynchronous-path coverage gap goes away,
  and needs rewriting, once there is one binary.
- `projects/SIM_TIMER_FIXES.md`: lists async-clock logic as a coverage gap;
  cross-link, do not duplicate.
- `projects/TIME_TESTING.md`: deferred the async-clock redesign; this plan
  does not change simulator-time versus host-time semantics.

## Acceptance

- `rg SIM_ASYNCH_IO` finds nothing outside this document and `docs/history/`.
- `SET NOASYNCH` joins every worker thread for every attached unit, shown by
  a test that attaches a disk, a tape, a console session and (after slice 2)
  an Ethernet device and checks that no AIO thread remains.
- A host with one usable CPU starts no AIO worker threads, shown by a unit
  test that fakes a one-CPU affinity mask.
- `test_sim_tape.c`'s gated blocks run unconditionally and cover the
  worker-thread dispatch path, not only the inline one.
- The full suite passes on both supported platforms with one build
  configuration instead of two.
