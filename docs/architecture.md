# Architecture

```
                 core 3 (RT core)                     core 2 (warden core)
  +----------------------------------------+   +-----------------------------------+
  | controller  FIFO 40  10 ms, 1 ms work  |   | warden    FIFO 60  10 ms sampler  |
  |   robot model (zero-order hold)        |   |   pthread_getcpuclockid(perc)     |
  | perception  FIFO 50  1 ms every 10 ms  |<--|   util > 0.70 x 3 -> detect       |
  |   injected bug: spin until stop flag   |   |   apply_sporadic(): SCHED_SPORADIC|
  +----------------------------------------+   | recorder  FIFO 12  drains logs    |
        | append-only logs (no I/O)            |   -> JSONL on /data               |
        +------------------------------------->+-----------------------------------+
```

- **One process, four threads**, all `PTHREAD_EXPLICIT_SCHED`, each pinned with `ThreadCtl(_NTO_TCTL_RUNMASK)` (`qnx/src/common.c: tw_pin_self()`).
- **Lock-free logging**: each producer thread owns an append-only array whose count is published with a release store; the recorder drains it with an acquire load (`qnx/src/recorder.c`). No locks and no file I/O on core 3.
- **Kill switch**: the warden sets an atomic `stop` flag at run end, which the spin loop checks every iteration. A hard `alarm()` timeout exits the process if anything hangs, so a run can never leave a spinning priority-50 thread behind.
- **Summary on target** (`qnx/src/metrics.c`), **recomputed on host** (`tools/import_runs.py`), compared field by field.
- **Dashboard** (`dashboard/`): static HTML, CSS and JS with Canvas 2D. It loads `data/index.json` and the per-run JSONL. It never talks to the target.

| File | Role |
|---|---|
| `qnx/src/main.c` | CLI, parameter validation, thread creation, `run_started` fingerprint |
| `qnx/src/controller.c` | deadline loop, skipped-release accounting, robot model |
| `qnx/src/perception.c` | normal bursts, injected runaway |
| `qnx/src/warden.c` | CPU-clock sampling, detection, `apply_sporadic()` |
| `qnx/src/recorder.c` | JSONL writer |
| `qnx/src/metrics.c` | on-target summary |
| `qnx/src/common.c` | time, CPU burn, logs, pinning, readback |

The spec's layout listed a separate `sim.c`; the robot model is about 30 lines and lives in `controller.c`, which is the only thread that touches it.
