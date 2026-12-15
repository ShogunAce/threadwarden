# ThreadWarden: Build Instructions for Claude Code

Read this whole file before doing anything. It is the standing spec for this repo. Re-read the "Non-negotiables" and "Current phase" sections at the start of every session and after every context compaction.

---

## 0. Who you are and what we are shipping

You are the lead embedded engineer building **ThreadWarden**, a QNX 8.0 entry for the QNX Global Hackathon (Devpost). Operator: Ace. Mode: COMPETITION. Shipping wins ties, but a credible, verified result is the floor.

**One sentence:** When a high-priority thread on a QNX robot goes rogue, ThreadWarden detects it from the thread's own CPU-time clock and has the kernel contain it with sporadic scheduling, so the stopping controller keeps its deadline and the robot stops in time.

**Tagline:** Detect the runaway. Let the kernel contain it. Prove the deadline held.

**Why this exists (cite this, do not overclaim it):** QNX 8.0 removed the Adaptive Partitioning Scheduler. On the QNX community forum, a QNX engineer said its main use case was keeping high-priority threads from going rogue, and that SDP 8 offers other means for this (sporadic scheduling, per-thread runtime clocks). Source: https://community.qnx.com/sf/go/projects.core_os/discussion.newcode.topc28434 . This is community-forum evidence, not an official QNX product statement. Say exactly that in the README.

**Category:** Robotics & Medical. Bonus targets: Best Use of QNX-Specific Technologies, Best Codelab/Tutorial.

**Hard deadline:** Devpost closes **Tuesday Dec 15, 2026, 11:00 AM PST**. Internal submit target: **Dec 15, 8:00 AM PST** (3-hour buffer).

---

## 1. Non-negotiables

1. **Real QNX or nothing.** Every number on the dashboard comes from a binary built with the QNX SDP 8.0 toolchain and run on a QNX 8.0 target. Never simulate QNX on Linux or Windows and present it as QNX.
2. **Never fabricate.** Do not hardcode deadline misses, recovery, or any metric. If the experiment does not show the expected effect, report the real measurements, then investigate.
3. **An API return code is not proof.** Containment counts as working only when the measured controller timing shows it.
4. **Label virtualization.** QEMU/VirtualBox timing is virtualized. The dashboard and README must say that results are relative comparisons (before/after on the same target), not hardware timing guarantees.
5. **No physical actuators.** The robot is a simulated model. Label it that way everywhere.
6. **Work in verified stages.** After each phase, report: what you built, files changed, the exact command you ran, the real output, and blockers. Do not silently skip a failed step.
7. **Do not build the dashboard before Phase 3 produces real target data.**
8. **No em dashes** anywhere: code, comments, docs, UI copy, commit messages. Use colons, commas, or parentheses.
9. **Ask Ace before:** making the GitHub repo public, enabling GitHub Pages, deleting anything outside this repo, installing system-wide packages, or changing the QNX target image settings in a way that needs a rebuild.
10. **Do not guess QNX paths, flags, or struct fields.** Discover them (Phase 0) and verify them against the SDP 8.0 headers in `$QNX_TARGET/usr/include` and the docs at https://www.qnx.com/developers/docs/8.0/ .

---

## 2. Host environment facts (discovered before this file was written)

- Ace's machine is **Windows x64**. VirtualBox is installed.
- QNX SDP 8.0 hosts must be Windows or Linux. The QNX Quick Start Target Image (QSTI) for QEMU is documented for **Ubuntu 22.04/24.04**, and its default VM has **8 CPUs and 4 GB RAM**.
- `mkqnximage` builds and runs VM images (`--type=qemu|vbox|vmware`). `mkqnximage --run` starts, `mkqnximage --getip` returns the IP, `mkqnximage --stop` stops it. Exit the QEMU serial console with `Ctrl+A` then `x`.

**Preferred path:** WSL2 Ubuntu 24.04 + SDP 8.0 Linux host + `mkqnximage --type=qemu` with KVM acceleration.
**Fallback path:** Windows SDP 8.0 host (`qnxsdp-env.bat`) + `mkqnximage --type=vbox` using the installed VirtualBox.

Pick the path in Phase 0 based on what actually exists. If QEMU runs without KVM (pure TCG emulation), timing will be very noisy: prefer the VirtualBox fallback in that case and record the decision.

---

## 3. The experiment (the whole product rests on this)

### 3.1 Threads (one process: `threadwarden`)

All realtime threads are created with `PTHREAD_EXPLICIT_SCHED`. Priorities below are defaults; validate them against `sched_get_priority_min/max()` on the target.

| Thread | Policy / prio | Core | Job |
|---|---|---|---|
| `controller` | SCHED_FIFO 40 | RT core | Robot stopping controller. Period 10 ms, deadline 10 ms. About 1 ms of compute per cycle. |
| `perception` | SCHED_FIFO 50 (normal) | RT core | Legitimate high-priority thread. Every 10 ms it does about 1 ms of work and sleeps. At the injection time a simulated bug sends it into a spin loop (the "rogue"). |
| `warden` | SCHED_FIFO 60 | Warden core | Samples `perception`'s CPU-time clock every 10 ms, detects runaway, applies SCHED_SPORADIC to `perception`, and logs everything. |
| `recorder` | SCHED_FIFO 12 | Warden core | Drains a lock-free ring buffer and writes JSONL. No file I/O on the RT core, ever. |

**Core pinning is mandatory.** `controller` and `perception` must share one core, or they never interfere and the uncontained run shows nothing. Each thread pins itself at start with `ThreadCtl(_NTO_TCTL_RUNMASK, (void *)mask)` (calling-thread only; verify against SDP 8.0 `<sys/neutrino.h>`). Use RT core = `num_cpu - 1` and Warden core = `num_cpu - 2`, read from the system page (`_syspage_ptr->num_cpu`). If `num_cpu < 2`, exit with a clear error. Do NOT run a single-core VM: the spinning thread at priority 50 would starve the shell and sshd, and you would lose the target.

**Kill switch:** `perception`'s spin loop checks an `atomic_bool stop` every iteration. The `warden` sets it at run end. Also arm a hard run timeout (for example `timer_create` + signal, or `alarm()`) that sets `stop` and exits. A run must never leave a spinning priority-50 thread on the target.

### 3.2 Timeline of one run (all times configurable by CLI flags)

```
t = 0.0 s   run starts, baseline (perception bursts normally)
t = 3.0 s   bug injected: perception enters spin loop
t = 3.0 s+  warden detects runaway (mode dependent) and contains it
t = 8.0 s   run ends, stop flag set, summary written
```

### 3.3 Run modes (`--mode=`)

| Mode | What happens | Purpose |
|---|---|---|
| `baseline` | No bug injected | Proves the controller meets its deadline normally |
| `uncontained` | Bug injected, warden only observes | The failure case |
| `warden` | Bug injected, warden detects and applies SCHED_SPORADIC live | **The hero run** |
| `sporadic_static` | Perception runs SCHED_SPORADIC from the start, bug injected | Fallback if live policy switching fails; also proves normal bursts are unaffected |
| `naive_demote` | Perception runs at FIFO 30 (below controller) from the start | Answers "why not just lower its priority?" by measuring perception's own latency |

### 3.4 Detection (the warden loop)

Every 10 ms (`clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, ...)`):
1. Read `perception`'s CPU time via `pthread_getcpuclockid()` + `clock_gettime()`.
2. Utilization for the window = delta CPU time / delta monotonic time.
3. Normal bursts are about 10 percent. If utilization > 70 percent for 3 consecutive windows, emit `runaway_detected`.
4. In `warden` mode, call `pthread_setschedparam(perception_tid, SCHED_SPORADIC, &sp)`, then `pthread_getschedparam()` to read back and log the applied policy and params (`containment_applied`, with the return code).
5. Log `detection_latency_ns` (injection to detection) and `containment_latency_ns` (injection to containment applied). These two numbers are headline metrics.

### 3.5 Sporadic parameters (defaults, all CLI-configurable)

```
sched_priority         = 50   (foreground, same as normal)
sched_ss_low_priority  = 5    (below shell/sshd so the target stays usable)
sched_ss_init_budget   = 3 ms
sched_ss_repl_period   = 10 ms
sched_ss_max_repl      = 5    (must be below SS_REPL_MAX)
```

Rules to verify against the SDP 8.0 `sched_param` docs and headers before use: foreground priority must be above low priority; the budget must fit inside the replenishment period (older QNX docs word this confusingly; confirm the real constraint in 8.0 and document what you found); `max_repl` must be below `SS_REPL_MAX`. Use the POSIX `#define` names (`sched_ss_low_priority`, etc.), not the raw union members.

**Why these numbers:** QNX 8.0 is tickless, but default timers are still tick-aligned to 1 ms. A 1 ms control loop would mostly measure the timer tick. With a 10 ms period, a 3 ms foreground budget leaves at least 6 ms for the controller's 1 ms of work, so a contained rogue cannot push the controller past its deadline. If you change the period, re-derive the budget and write the reasoning in `docs/experiment-methodology.md`.

### 3.6 Controller and simulated robot

Each cycle, `controller`:
1. Records scheduled release, actual start (CLOCK_MONOTONIC).
2. Advances the world model by the real elapsed time since its last execution (zero-order hold: the previous brake command stayed in effect for the whole gap). This is what makes a starved controller physically meaningful: the robot keeps rolling at its old command.
3. Computes stopping distance `v^2 / (2 * a_brake)` plus a safety margin, and sets the brake command if stopping distance + margin >= distance to the stop line.
4. Does about 1 ms of compute (busy work measured against its own CPU-time clock, not wall time).
5. Records completion time, lateness, miss flag, robot x, v, brake.

If a cycle starts late by more than one period, record each skipped release as a miss (`missed_releases`) rather than silently resyncing.

Robot defaults: cruise 2.0 m/s, brake decel 4.0 m/s^2, safety margin 0.15 m, stop line placed so braking must begin about 1.0 s after bug injection. Expected result: `uncontained` overshoots the line, `warden` stops before it. Do not tune the scenario to force this outcome: set it once from physics, run it, and report whatever happens.

### 3.7 Metrics (computed on target in the summary, recomputed on host for verification)

Controller: executions, misses, miss rate, missed releases, worst lateness, consecutive misses, release jitter (`actual_start - scheduled_release`) min/avg/p50/p95/p99/max.
Perception: CPU time per window, utilization series, its own burst response latency (release to completion) p50/p99/max, which is the key `naive_demote` comparison.
Warden: detection latency, containment latency, applied policy readback.
Robot: final x, overshoot past line (negative = stopped short), min distance to line.

---

## 4. Data format

JSON Lines, one event per line, `schema_version: 1`. Every event includes: `schema_version`, `run_id`, `mode`, `target`, `t_ns` (CLOCK_MONOTONIC relative to run start), `event`.

Events: `run_started` (full config + target fingerprint), `cycle` (controller per-cycle record), `perception_window` (warden sample), `bug_injected`, `runaway_detected`, `containment_requested`, `containment_applied` (return code + readback), `containment_failed`, `run_completed` (summary block), `run_error`.

Target fingerprint in `run_started`: `uname -a` equivalent via `uname()`, `num_cpu`, CPU model if available from the system page, clock resolution from `clock_getres(CLOCK_MONOTONIC)`, and a `virtualized` field set by the host run script (QEMU+KVM, QEMU TCG, or VirtualBox).

Runs are saved as `data/runs/<run_id>.jsonl`. The host import script writes `data/runs/index.json` (list of runs + summaries + SHA-256 of each JSONL file). Sample or synthetic files, if you ever need them for tests, live in `tests/fixtures/` and are named `synthetic_*.jsonl`. They must never appear in `data/runs/` or on the dashboard.

---

## 5. Repository layout

```
threadwarden/
  CLAUDE.md                 (this file)
  README.md
  LICENSE                   (MIT)
  qnx/
    src/ main.c warden.c controller.c perception.c recorder.c sim.c metrics.c
    include/ threadwarden.h ...
    Makefile                (qcc; target arch discovered in Phase 0)
  scripts/
    env.sh                  (sources qnxsdp-env, documents the path chosen in Phase 0)
    deploy.sh               (scp binary to target)
    run_suite.sh            (runs all modes N times on target, pulls JSONL back)
  tools/
    import_runs.py          (validates schema, recomputes metrics, writes index.json)
  dashboard/                (static site, deployed to GitHub Pages)
    index.html styles.css app.js
    data/ -> copied from data/runs at publish time
  data/runs/
  tests/
    test_metrics.py test_schema.py fixtures/
  docs/
    architecture.md experiment-methodology.md qnx-setup.md codelab.md
    submission.md demo-script.md
```

Do not create empty modules to match this tree. Adjust if the toolchain needs it, and say why.

---

## 6. Phases, with hour checkpoints

H0 = when Ace starts this session. Report the actual time at each checkpoint.

**H0 recorded: 2026-12-13 22:30 PST.** (H4 = Dec 14 02:30, H16 = Dec 14 14:30, H30 = Dec 15 04:30, H34 = Dec 15 08:30; internal submit target Dec 15 08:00.)

### Phase 0: Environment (target: H0 to H2, hard stop H4)
1. Detect where you are running (Windows native vs WSL2). Report it.
2. Find the QNX SDP 8.0 install and the env script. Run it and print `QNX_HOST`, `QNX_TARGET`, `qcc -V` output.
3. Find or build a target image (`mkqnximage`, or the QSTI under `~/qnx800/images/qemu`). Check KVM availability (`ls /dev/kvm` in WSL). Start the VM, get the IP, confirm you can reach it over ssh (or record how files get in and out if ssh is unavailable).
4. On the target, record `uname -a`, CPU count (`pidin info`), and confirm the target is QNX 8.0.
5. Build `hello_qnx.c` with qcc, check the binary with `file` (must be a QNX ELF for the target arch), copy it to the target, run it, capture output.
6. Grep `$QNX_TARGET/usr/include` for `SCHED_SPORADIC`, `sched_ss_low_priority`, `SS_REPL_MAX`, `_NTO_TCTL_RUNMASK`, `pthread_getcpuclockid`. Paste the relevant lines into `docs/qnx-setup.md`.
7. Start `docs/codelab.md` with the exact, tested setup steps.

**Hard checkpoint H4:** if no QNX binary has run on a QNX target by H4, stop and tell Ace. Do not proceed to code.

### Phase 1: Controller alone (target: H6)
Controller thread + recorder + JSONL + world model. Run `baseline`. Deliverable: real JSONL from the target with near-zero misses, and jitter stats. If misses are not near zero in baseline, investigate before moving on (VM accel, pinning, priorities).

### Phase 2: Uncontained interference (target: H10)
Add perception thread, pinning, bug injection, kill switch, warden in observe-only mode. Run `uncontained`. Deliverable: measured controller misses after injection, measured perception utilization near 100 percent, robot overshoot. Confirm the shell stays responsive during the run. If no interference appears, check pinning first (print each thread's runmask readback), then priorities.

### Phase 3: Containment (target: H16)
1. Implement `sporadic_static` first (policy set at thread creation). Verify the readback shows SCHED_SPORADIC and the measured controller misses drop.
2. Then implement live switching in `warden` mode. If `pthread_setschedparam` on another thread fails or does not take effect, record the exact error, keep `sporadic_static` as the containment demo, and tell Ace. Do not fake the live switch.
3. Implement `naive_demote` if time allows (should-have, not must-have).
4. `run_suite.sh`: 5 repetitions of each mode. Pull all JSONL to `data/runs/`.

Append to `docs/codelab.md` at the end of every phase.

### Phase 4: Host verification (target: H18)
`tools/import_runs.py` validates every line against the schema, recomputes metrics independently from `cycle` events, flags any mismatch with the on-target summary, and writes `index.json`. `pytest` covers: percentile math, miss counting including skipped releases, jitter sign convention, schema rejection of malformed lines, run separation. Keep tests small and real.

### Phase 5: Dashboard (target: H24)
See Section 7. It is a viewer for real runs, not a remote control. No live network link to the target.

### Phase 6: Ship (target: H28)
1. README (Section 8), LICENSE, docs complete.
2. Ask Ace, then: create the GitHub repo, push, make it public, enable GitHub Pages for `dashboard/` (via `gh` CLI or a Pages workflow). Confirm the live URL loads on a clean browser and on a phone-width viewport.
3. Draft `docs/submission.md` (Devpost text) and `docs/demo-script.md`.

### Phase 7: QA pass (target: H30)
Run the checklist in Section 9. Report each item as pass/fail with evidence.

Ace records the video H30 to H33 and submits by H34 (Dec 15, 8:00 AM PST at the latest).

---

## 7. Dashboard spec

**Stack:** single static site, vanilla HTML/CSS/JS, Canvas 2D for the timeline and replay. No framework, no build step, no backend. Loads `data/index.json` via fetch; also supports drag-and-drop of a local JSONL file.

**Design lock (Ace can override before Phase 5):**
- Type: IBM Plex Sans (UI, labels) + IBM Plex Mono (all numbers, timestamps, config). Two families only. Load from Google Fonts or bundle locally.
- Color encodes state only. Background #0E1116, surface #161B22, text #E6E8EB, muted #8B949E. Nominal: cyan #3FC1D9. Rogue/warning: amber #E8A33D. Deadline miss: red #E5484D. Contained and verified by measurement: green #3DD68C. Green appears only when the measured post-containment miss rate supports it.
- Motion is earned: the replay animates because it replays real timestamps; metrics count up only when a run loads. No ambient pulses, glows, or fake live indicators.

**Layout (one screen at 1440x900, no scroll for the hero):**
1. **Header:** wordmark, target badge (for example `QNX 8.0 . QEMU/KVM . 8 CPU . virtualized timing`), run picker (mode + run id), SHA-256 of the loaded file (short), link to raw JSONL.
2. **Hero, left: Deadline timeline.** X = run time. One bar per controller cycle, height = lateness, deadline drawn as a line. Phase bands: baseline, bug injected (amber marker), runaway detected, containment applied (marker with the measured latency, for example "contained 34 ms after injection"). Misses in red.
3. **Hero, right: Robot replay.** Two lanes, `uncontained` above `warden`, same scenario. A 2D top-down strip: robot, stop line, brake state. Positions come from the recorded `cycle` events. Play/scrub control synced to the timeline cursor. Final overshoot printed under each lane in mono.
4. **Proof strip (big numbers, each with its limit beside it):** miss rate uncontained vs warden, worst lateness, detection latency, containment latency, perception p99 latency (normal vs `naive_demote` if present). Every number shows `n = runs` and "virtualized target" where relevant.
5. **Lower row:** sporadic config panel (as read back from the kernel, not as requested), event log, repeat-run table (5 reps per mode, mean and worst).

**Trust surfaces:** a failed or incomplete run renders with a red "run incomplete" label and is never averaged in. A run whose host-recomputed metrics disagree with the on-target summary shows a mismatch warning. The simulated robot carries a visible "simulated model" label.

Empty state: if no runs load, show which file was missing and how to generate it.

---

## 8. README must cover (judges may read only this and the video)

1. What ThreadWarden does (the one sentence) + screenshot + live dashboard link + video link.
2. The problem, with the forum citation framed as community evidence.
3. Why QNX: SCHED_SPORADIC, per-thread CPU-time clocks, runmasks, deterministic priority scheduling. Name the exact files and functions (for example `qnx/src/warden.c: apply_sporadic()`), as the rules ask for "evidence of QNX use".
4. Results table from real runs (with run counts and the virtualization caveat).
5. Build and run: QNX SDP 8.0 version, target (QEMU or VirtualBox, arch), toolchain (`qcc` variant), exact commands.
6. How to reproduce each mode and read the dashboard.
7. Limitations: virtualized timing, simulated robot, single scenario, not a safety-certified component, not a replacement for APS or Momentics System Profiler.
8. License.

---

## 9. Pre-submission QA checklist

- [ ] Binary is a QNX ELF built by qcc (show `file` output in docs).
- [ ] Every dashboard number traces to a JSONL file in the repo.
- [ ] `grep -r` finds no hardcoded metric values in `dashboard/`.
- [ ] 5 reps per mode, results consistent; outliers reported, not dropped.
- [ ] Containment readback shows SCHED_SPORADIC with the configured params.
- [ ] Uncontained vs warden difference is visible in the timeline and replay.
- [ ] Virtualization and simulated-robot labels visible on screen.
- [ ] Live URL works in a clean browser and at phone width.
- [ ] Repo public, LICENSE detected in the GitHub About panel.
- [ ] README build instructions tested from a clean clone.
- [ ] `docs/codelab.md` steps were all actually run.
- [ ] No em dashes anywhere (`grep -rnP '\x{2014}' .` returns nothing).
- [ ] `docs/submission.md` names the QNX-specific files and functions.

---

## 10. Demo video beats (under 3:00; Ace records)

0:00 Hook: "A robot's perception thread hits a bug and spins forever. The process is still alive. The robot is still moving. Nobody is braking."
0:15 Target proof: terminal on the QNX target, `uname -a`, launching `threadwarden --mode=uncontained`.
0:35 Failure: timeline floods red, replay robot rolls past the line.
1:05 Same run with `--mode=warden`: detection marker, containment marker with its measured latency, controller back under deadline, robot stops short.
1:45 Proof strip + kernel readback of the sporadic params. Why not just lower the priority: `naive_demote` perception latency.
2:20 Why QNX, and the honest limits (virtualized timing, simulated robot).
2:40 Close: one sentence + repo + codelab.

---

## 11. Current phase

Update this line at the end of every phase:
`CURRENT PHASE: 7 QA done, video and Devpost submission left for Ace (full QA pass 2026-12-14 late evening: repeat suite data/qa_runs and data/load_test show post-containment misses under host load, documented in README; published 2026-12-14 20:15: https://github.com/ShogunAce/threadwarden public, Pages live at https://shogunace.github.io/threadwarden/, clean-clone build tested; Phase 5 dashboard done and checked at 1440 and 375 px; Phases 0-4 done 2026-12-14 ~19:55: suite 20261215T034401Z, 25/25 runs verified in data/runs/index.json; Windows SDP host + QEMU/KVM in WSL2, ssh alias "qnx" in WSL)`
