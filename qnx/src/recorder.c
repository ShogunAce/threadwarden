/* The recorder: drains the per-thread logs and writes JSON Lines. Runs on the warden
 * core at low priority, so no file I/O ever happens on the RT core. */
#include <math.h>
#include <string.h>

#include "threadwarden.h"

void tw_json_prefix(FILE *f, const struct tw_shared *sh, int64_t t_ns, const char *event)
{
    fprintf(f, "{\"schema_version\":%d,\"run_id\":\"%s\",\"mode\":\"%s\",\"target\":\"%s\",\"t_ns\":%lld,\"event\":\"%s\"",
            TW_SCHEMA_VERSION, sh->cfg.run_id, sh->cfg.mode_name, sh->hostname, (long long)t_ns, event);
}

static void write_rb(FILE *f, const char *key, const struct tw_sched_readback *rb)
{
    fprintf(f, ",\"%s\":{\"rc\":%d,\"policy\":\"%s\",\"sched_priority\":%d,\"sched_curpriority\":%d", key, rb->rc,
            tw_policy_name(rb->policy), rb->prio, rb->curprio);
    if (rb->policy == SCHED_SPORADIC) {
        fprintf(f, ",\"sched_ss_low_priority\":%d,\"sched_ss_max_repl\":%d,\"sched_ss_init_budget_ns\":%lld,\"sched_ss_repl_period_ns\":%lld",
                rb->ss_low, rb->ss_max_repl, (long long)rb->ss_budget_ns, (long long)rb->ss_repl_ns);
    }
    fputc('}', f);
}

void tw_write_event(FILE *f, const struct tw_shared *sh, const struct tw_event *ev)
{
    const struct tw_config *c = &sh->cfg;
    switch (ev->type) {
    case EV_CYCLE:
        tw_json_prefix(f, sh, ev->t_ns, "cycle");
        fprintf(f, ",\"cycle_idx\":%lld,\"release_ns\":%lld,\"start_ns\":%lld,\"end_ns\":%lld,\"jitter_ns\":%lld,\"lateness_ns\":%lld,"
                   "\"deadline_miss\":%s,\"missed_releases\":%d,\"robot_x_m\":%.6f,\"robot_v_mps\":%.6f,\"brake\":%s}\n",
                (long long)ev->u.cyc.idx, (long long)ev->u.cyc.release, (long long)ev->u.cyc.start, (long long)ev->u.cyc.end,
                (long long)ev->u.cyc.jitter, (long long)ev->u.cyc.lateness, ev->u.cyc.miss ? "true" : "false",
                ev->u.cyc.missed_releases, ev->u.cyc.x, ev->u.cyc.v, ev->u.cyc.brake ? "true" : "false");
        break;
    case EV_BURST:
        tw_json_prefix(f, sh, ev->t_ns, "perception_burst");
        fprintf(f, ",\"release_ns\":%lld,\"end_ns\":%lld,\"latency_ns\":%lld}\n", (long long)ev->u.burst.release,
                (long long)ev->u.burst.end, (long long)ev->u.burst.latency);
        break;
    case EV_WINDOW:
        tw_json_prefix(f, sh, ev->t_ns, "perception_window");
        fprintf(f, ",\"cpu_ns\":%lld,\"wall_ns\":%lld,\"util\":%.6f,\"policy\":\"%s\",\"sched_priority\":%d,\"sched_curpriority\":%d}\n",
                (long long)ev->u.win.cpu_delta, (long long)ev->u.win.wall_delta, ev->u.win.util, tw_policy_name(ev->u.win.policy),
                ev->u.win.prio, ev->u.win.curprio);
        break;
    case EV_BUG:
        tw_json_prefix(f, sh, ev->t_ns, "bug_injected");
        fputs("}\n", f);
        break;
    case EV_DETECT:
        tw_json_prefix(f, sh, ev->t_ns, "runaway_detected");
        fprintf(f, ",\"detection_latency_ns\":%lld,\"util\":%.6f,\"consecutive_windows\":%d,\"threshold\":%.3f}\n",
                (long long)ev->u.det.latency, ev->u.det.util, ev->u.det.consecutive, c->detect_util);
        break;
    case EV_CONTAIN_REQ:
        tw_json_prefix(f, sh, ev->t_ns, "containment_requested");
        fprintf(f, ",\"requested\":{\"policy\":\"SCHED_SPORADIC\",\"sched_priority\":%d,\"sched_ss_low_priority\":%d,\"sched_ss_max_repl\":%d,"
                   "\"sched_ss_init_budget_ns\":%lld,\"sched_ss_repl_period_ns\":%lld}}\n",
                c->prio_perception, c->ss_low_prio, c->ss_max_repl, (long long)c->ss_budget_ns, (long long)c->ss_repl_period_ns);
        break;
    case EV_CONTAIN_OK:
    case EV_CONTAIN_FAIL:
        tw_json_prefix(f, sh, ev->t_ns, ev->type == EV_CONTAIN_OK ? "containment_applied" : "containment_failed");
        fprintf(f, ",\"rc\":%d,\"rc_str\":\"%s\",\"containment_latency_ns\":%lld,\"call_ns\":%lld", ev->u.con.rc, strerror(ev->u.con.rc),
                (long long)ev->u.con.latency, (long long)ev->u.con.call_ns);
        write_rb(f, "readback", &ev->u.con.rb);
        fputs("}\n", f);
        break;
    case EV_THREAD:
        tw_json_prefix(f, sh, ev->t_ns, "thread_started");
        fprintf(f, ",\"thread\":\"%s\",\"core\":%d,\"runmask_rc\":%d,\"runmask_readback\":%u", ev->u.thr.name, ev->u.thr.core,
                ev->u.thr.rc_pin, ev->u.thr.runmask_readback);
        write_rb(f, "sched", &ev->u.thr.rb);
        fputs("}\n", f);
        break;
    default:
        break;
    }
}

static void drain(struct tw_shared *sh, struct tw_log *log)
{
    size_t n = atomic_load_explicit(&log->count, memory_order_acquire);
    while (log->drained < n) {
        tw_write_event(sh->out, sh, &log->ev[log->drained]);
        log->drained++;
    }
}

void tw_drain_all(struct tw_shared *sh)
{
    drain(sh, &sh->log_ctl);
    drain(sh, &sh->log_perc);
    drain(sh, &sh->log_ward);
    drain(sh, &sh->log_rec);
}

void *recorder_main(void *arg)
{
    struct tw_shared *sh = arg;
    tw_pin_self(sh, &sh->log_rec, "recorder", sh->cfg.warden_core);
    for (;;) {
        int done = atomic_load(&sh->threads_done);
        tw_drain_all(sh);
        if (done) {
            break;
        }
        struct timespec ts = {.tv_sec = 0, .tv_nsec = 50 * 1000000L};
        nanosleep(&ts, NULL);
    }
    fflush(sh->out);
    return NULL;
}
