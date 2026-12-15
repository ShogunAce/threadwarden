# Experiment methodology

## Setup

One process, `threadwarden`, four threads, all created with `PTHREAD_EXPLICIT_SCHED`. Each thread pins itself with `ThreadCtl(_NTO_TCTL_RUNMASK)` and logs a readback of its runmask (`_NTO_TCTL_RUNMASK_GET_AND_SET` with the same mask) and its scheduling parameters in a `thread_started` event.

| Thread | Policy / prio | Core (4-CPU target) | Job |
|---|---|---|---|
| controller | FIFO 40 | 3 (RT) | 10 ms period and deadline, 1 ms of CPU work per cycle, runs the robot model |
| perception | FIFO 50 (or per mode) | 3 (RT) | 1 ms of CPU work every 10 ms; at t = 3 s the injected bug makes it spin |
| warden | FIFO 60 | 2 | samples perception's CPU-time clock every 10 ms, detects, contains, ends the run |
| recorder | FIFO 12 | 2 | drains the per-thread logs to JSONL; no file I/O on core 3 |

CPU work is measured against the thread's own CPU-time clock (`CLOCK_THREAD_CPUTIME_ID`), so preemption does not shorten it.

## Timing parameters and why

- Period 10 ms. `clock_getres(CLOCK_MONOTONIC)` on the target is 1 ms, and timer wakeups are tick-aligned, so a 1 ms loop would mostly measure the tick.
- Sporadic budget 3 ms per 10 ms replenishment, foreground priority 50, low priority 5. By design the contained thread should hold the core for about 3 ms per 10 ms, leaving about 7 ms for the controller's 1 ms of work. Measured reality is less generous: on a quiet host the controller's worst start delay after containment was usually about 5 ms and reached 7.7 ms, more than one budget. We have not isolated why (candidates: two budgets back to back, 1 ms tick granularity, host stalls). The practical slack is therefore about 2 to 4 ms, and a host stall longer than that causes a miss.
- Low priority 5 is below the shell and sshd (priority 10 on this image), so the target stays usable even if the rogue shared their core.
- Sporadic constraints checked in `main.c` before any scheduling call: low priority < foreground priority, budget <= replenishment period, 1 <= max_repl < `SS_REPL_MAX` (`USHRT_MAX` on SDP 8.0). The kernel's readback is logged and is what the dashboard shows.

## Detection

Utilization per window = delta perception CPU time / delta wall time. Normal bursts give about 0.10. A runaway is flagged after 3 consecutive windows above 0.70. Detection is blind to the injection flag: it sees only CPU time. Detection latency = detection time minus the injection timestamp; containment latency = time `pthread_setschedparam` returned minus the injection timestamp.

Containment bounds the rogue's *priority-time*, not its CPU use. After containment the rogue still runs at priority 5 whenever core 3 is otherwise idle, so its utilization stays high (about 0.87). This is by design: the controller gets the core when it needs it.

## Deadline accounting

- jitter = actual start - scheduled release (positive = late start).
- lateness = completion - (release + deadline); a miss is lateness > 0.
- If a cycle starts more than one period late, every release that passed with no execution is recorded in `missed_releases` and counts as one miss. Nothing is silently resynced.
- Miss rate = (late executions + missed releases) / (executions + missed releases).
- Pre/post injection split: a release is post-injection if its deadline falls after the injection timestamp. Post-containment counts releases issued after the policy switch returned.
- Percentiles are nearest-rank (element ceil(p/100 n) - 1), identical on target (`metrics.c`) and host (`tools/import_runs.py`).

## Simulated robot

Simulated model, no actuators. Cruise 2.0 m/s, braking 4.0 m/s^2, margin 0.15 m. Each controller cycle advances the model by the real time since the previous execution, holding the last brake command (zero-order hold), then brakes once stopping distance + margin >= distance to the line. The stop line is set once from physics so that braking must begin 1.0 s after injection: 2.0 x (3.0 + 1.0) + 2.0^2/(2 x 4.0) + 0.15 = 8.65 m. It was not tuned after seeing results. Final position is where the robot comes to rest given the last command it received.

## Load test: is a post-containment miss QNX or the host?

A repeat suite (`data/qa_runs`) showed post-containment misses in 2 of 5 `warden` runs. The warden thread, on another core, woke on time during those misses, so the whole VM had not paused. To separate the remaining causes we ran 10 `warden` and 5 `naive_demote` runs on a quiet host (about 35% CPU), then the same again with 12 busy-loop processes on the 16-thread host (98% CPU). Files: `data/load_test`.

- Quiet: 0 misses after containment in 10 of 10 `warden` runs, 0 in 5 of 5 `naive_demote` runs.
- Loaded: misses in 10 of 10 `warden` runs (181 of 4970 releases) and in 4 of 5 `naive_demote` runs (23 of 2505).

In `naive_demote` no thread outranks the controller on its core, so those misses cannot come from perception: the host took the virtual CPU away. `warden` misses more under the same load because the rogue's budget has already used part of the slack. On real hardware the host stalls would not exist, but we have not measured that.

## Virtualization caveat

The target is QNX 8.0 under QEMU with KVM, itself nested in WSL2 on Hyper-V. Absolute timings include virtualization overhead. Results are relative comparisons between modes on the same target, not hardware timing guarantees.
