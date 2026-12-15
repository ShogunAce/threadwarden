# Demo video script (under 3:00)

Before recording: boot the target (`bash scripts/run_qemu.sh start` in WSL), open a WSL terminal with `ssh qnx`, and open the dashboard. Close heavy apps first: host load causes deadline misses (README, "Does it repeat?"). Do a practice run while your screen recorder is on, since it uses CPU too.

| Time | Show | Say |
|---|---|---|
| 0:00 | Dashboard, uncontained lane frozen at t = 3 s | "A robot's perception thread hits a bug and spins forever. The process is still alive. The robot is still moving. Nobody is braking." |
| 0:15 | Terminal: `ssh qnx uname -a`, then `bash scripts/run_mode.sh uncontained demo_unc build/demo` | "This is a real QNX 8.0 target. Same binary, uncontained mode." Point at `misses=500` and `overshoot=7.85`. |
| 0:35 | Dashboard, select an uncontained run, press Play | "The timeline floods red: after the bug, the controller never runs. The robot rolls 7.8 meters past the line." |
| 1:05 | Terminal: `bash scripts/run_mode.sh warden demo_w build/demo`; then dashboard warden run, Play | "Now with ThreadWarden. It reads perception's own CPU-time clock, sees a runaway in about 30 ms, and switches it to SCHED_SPORADIC. The kernel does the containment. After containment this run misses nothing, and the robot stops short." (Say this only if the run on screen shows `post_containment: 0/...`.) |
| 1:45 | Proof strip and Sporadic config panel | "These are averages over five runs each, verified on the host. This panel is the kernel's readback, not what we asked for." Then the perception p99 card: "Why not just lower its priority? That protects the controller too, but perception gets slower at its real job. Sporadic keeps its priority for normal work." |
| 2:20 | README "Why QNX" table | "Per-thread CPU clocks, live sporadic scheduling, runmasks. Honest limits: this is a virtual machine, so compare modes, not absolute numbers, and the robot is simulated." |
| 2:40 | Repo and codelab | "ThreadWarden. Detect the runaway, let the kernel contain it, prove the deadline held. Repo and codelab linked below." |
