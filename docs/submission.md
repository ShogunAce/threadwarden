# Devpost submission draft

**Name:** ThreadWarden

**Tagline:** Detect the runaway. Let the kernel contain it. Prove the deadline held.

**Category:** Robotics & Medical. Also entering: Best Use of QNX-Specific Technologies, Best Codelab/Tutorial.

## Inspiration

QNX 8.0 removed the Adaptive Partitioning Scheduler. On the QNX community forum, a QNX engineer said APS was mainly used to keep high-priority threads from going rogue, and pointed to sporadic scheduling and per-thread runtime clocks as SDP 8's tools for that job. (Community-forum evidence, not an official QNX statement.) We wanted to show that pattern working end to end, with measurements instead of claims.

## What it does

A simulated robot's stopping controller (priority 40) shares a CPU core with a perception thread (priority 50). We inject a bug that sends perception into an infinite loop. Without help, the controller never runs again: 500 of 501 releases after the bug never execute, and the robot rolls 7.85 m past its stop line.

ThreadWarden watches perception's own CPU-time clock. When it sees more than 70 percent utilization for three 10 ms windows, it switches the thread to `SCHED_SPORADIC` live: 3 ms of priority-50 budget every 10 ms, then priority 5. The kernel does the containment. Across 5 runs: detection 29.9 ms after the bug, containment 30.0 ms after, zero controller misses after containment, and the robot stops 0.145 m short of the line.

We then tried to break it. With the host PC at 98 percent CPU, the virtual target loses CPU time and deadlines slip in every mode we tested, containment included (181 of 4970 releases). The robot still stopped before the line in all 30 warden runs of our suites and load test.

## How we built it

- C on QNX SDP 8.0, built with `qcc` (gcc 12.2.0, x86_64), run on a QNX 8.0 target (QEMU with KVM).
- QNX-specific pieces: `pthread_getcpuclockid()` per-thread CPU clocks (`qnx/src/warden.c: warden_main()`), live `SCHED_SPORADIC` with kernel readback (`qnx/src/warden.c: apply_sporadic()`), `sched_ss_*` parameters (`qnx/src/common.c: tw_fill_sporadic()`), runmask pinning with readback (`qnx/src/common.c: tw_pin_self()`), system page CPU count and model (`qnx/src/main.c`).
- Lock-free per-thread logs, drained to JSON Lines by a recorder on a different core.
- A Python verifier recomputes every metric from raw events and checks the on-target summary; 25 of 25 runs agree.
- A static dashboard replays the real runs.

## Challenges

- VirtualBox stalled at the QNX boot loader on a Windows host with WSL2 (Hyper-V owns AMD-V). We built the image with the Windows SDP and booted it under QEMU with KVM inside WSL2 instead.
- Our first suite was perfect and our second was not: 2 of 5 warden runs missed a few deadlines after containment. A controlled load test traced it to host CPU contention, and all of those runs are published.
- Honest deadline accounting: a starved controller does not run late, it does not run at all. We count every skipped release as a miss.

## Accomplishments

- A live policy switch on another thread that the kernel confirms, and a measured effect on the controller's deadlines.
- A "why not just lower its priority?" control: demoting perception also protects the controller, but raises perception's own p99 latency from 2.54 ms to 3.06 ms.
- A codelab where every step was actually run.

## What we learned

Sporadic scheduling bounds priority-time, not CPU use: a contained rogue still soaks up idle CPU at low priority, which is the right trade for a robot.

## Limits

Virtualized timing (relative comparisons only), a simulated robot, one scenario, not safety-certified, not a replacement for APS or the System Profiler.

## Links

- Repo: https://github.com/ShogunAce/threadwarden
- Live dashboard: https://shogunace.github.io/threadwarden/
- Codelab: https://github.com/ShogunAce/threadwarden/blob/main/docs/codelab.md
- Video: (to add)
