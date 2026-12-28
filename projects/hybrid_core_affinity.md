# Hybrid-core CPU affinity and host-speed sensitivity

Status: open. Found while chasing the `zimh-vax8600` CI failures.

## Problem

The CPU partition code (`sim_cpu_partition_choose()` in
`src/lib/sim_threads.c`) treats every allowed CPU as equal. It starts its
search at the process id, so the CPU that runs the instruction loop is
effectively random. On a hybrid CPU (performance and efficiency cores,
or SMT siblings, or a busy shared VM vCPU) the cores differ a lot in
speed.

Measured on a 14-logical-CPU Windows host by restricting the process to
one CPU and running the VAX 8600 diagnostic script
(`simulators/VAX/tests/vax-diag_test.ini`), with the same binary:

| CPU        | wall time | instructions executed |
|------------|-----------|-----------------------|
| 0, 10      | 13 s      | 485-490M              |
| 2, 4, 6, 8 | 16 s      | 400-411M              |
| 12, 13     | 24 s      | 340M                  |

The guest work is the same, but guest time is driven by the real-time
clock calibration, so phases that wait on clock ticks (boot to the DS
prompt: about 485 ticks every time) execute more or fewer instructions
depending on host speed. A fixed instruction budget (`set runlimit 600M
instructions`) is therefore host dependent, and a fast host exhausted it.

The same effect makes the instruction count of any time-driven guest
phase, and the calibrated rate itself, vary from run to run.

## Goal

The simulators, and their tests, must run reliably irrespective of the
core they land on.

## Work items

1. Tests: do not depend on host-speed-dependent instruction counts.
   - Done for VAX 8600 by raising the limit to 2000M (as the 8200 has).
   - Audit other `set runlimit ... instructions` uses in `simulators/*/tests`
     and prefer a time based limit (`set runlimit N seconds`) where the
     test waits on guest clock ticks.
2. Affinity: prefer fast cores for the instruction loop.
   - Windows: `GetSystemCpuSetInformation()` reports `EfficiencyClass`;
     put the main thread on the highest class, I/O threads on the rest.
   - Linux: `/sys/devices/system/cpu/cpu*/cpu_capacity` or the cpufreq
     maximum frequency; avoid SMT siblings of the main CPU for I/O threads.
   - Where classes cannot be determined keep today's behavior.
   - Extend `tests/unit/src/lib/test_thread_name.c` (the partition function
     already takes a callback table, so a speed-class callback fits).
3. Add an escape hatch such as `ZIMH_NO_CPU_PINNING=1` so CI and users can
   turn pinning off when diagnosing this class of problem.
4. **Closed.** The Ubuntu-only `EVKAA` failure
   (`Test # 13, Subtest # 04, ICR is incorrect`) has not been seen since the
   VAX 8600 fix, so it is not treated as an affinity problem. Item 3 stays
   useful if a failure of this class comes back.
5. **Done.** Report the affinity. `SHOW VERSION` (and the debug-log header)
   prints the host's CPUs, whether threads can be pinned, and the CPUs
   assigned to the main, I/O and SDL threads, through
   `sim_fprint_cpu_affinity()` in `src/lib/sim_threads.c`. Only builds with
   asynchronous I/O print it, since only they place threads on CPUs. It reports
   the assignment, not a readback from the OS (the pinning calls' results are
   still ignored; reading back the calling thread's mask would verify it).
   When the CPU class (performance or efficiency) is known for item 2, show it
   here too, so a timing report says which kind of core ran the instruction
   loop.
6. **Done.** Cap the I/O threads at `SIM_IO_CPUS_MAX` (4) CPUs. They mostly
   wait for I/O, and the old set (every allowed CPU but the main and SDL ones)
   let one simulator's I/O threads run on another's instruction-loop CPU. The
   CPUs are taken from the ring after the main CPU, so simulators started
   together get different ones. Still open: skip CPUs that another simulator
   has claimed as its main CPU. That needs a read-only test in the claim code
   (today it can only try to claim and hold), and the choice should also avoid
   the main CPU's SMT siblings (item 2).