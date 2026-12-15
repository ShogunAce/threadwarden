/* On-target summary metrics, written as the run_completed event. The host recomputes
 * all of these independently from the cycle events (tools/import_runs.py). */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "threadwarden.h"

static int cmp_i64(const void *a, const void *b)
{
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

/* Nearest-rank percentile on a sorted array: element ceil(p/100 * n) - 1. */
static int64_t pct(const int64_t *s, size_t n, double p)
{
    if (n == 0) {
        return 0;
    }
    size_t rank = (size_t)ceil(p / 100.0 * (double)n);
    if (rank < 1) {
        rank = 1;
    }
    return s[rank - 1];
}

static void write_dist(FILE *f, const char *key, int64_t *v, size_t n)
{
    if (n == 0) {
        fprintf(f, "\"%s\":null", key);
        return;
    }
    qsort(v, n, sizeof *v, cmp_i64);
    double sum = 0;
    for (size_t i = 0; i < n; i++) {
        sum += (double)v[i];
    }
    fprintf(f, "\"%s\":{\"n\":%zu,\"min\":%lld,\"avg\":%.1f,\"p50\":%lld,\"p95\":%lld,\"p99\":%lld,\"max\":%lld}", key, n,
            (long long)v[0], sum / (double)n, (long long)pct(v, n, 50), (long long)pct(v, n, 95), (long long)pct(v, n, 99),
            (long long)v[n - 1]);
}

struct window_count {
    int64_t from;
    int64_t releases, misses;
};

/* A release belongs to a window if its deadline falls after the window start. The
 * containment window uses the release itself, so only releases issued after the
 * policy switch count toward the post-containment miss rate. */
static void wc_add(struct window_count *w, int64_t key, int miss)
{
    if (w->from >= 0 && key > w->from) {
        w->releases++;
        w->misses += miss;
    }
}

static void wc_write(FILE *f, const char *key, const struct window_count *w)
{
    if (w->from < 0) {
        fprintf(f, ",\"%s\":null", key);
        return;
    }
    fprintf(f, ",\"%s\":{\"from_ns\":%lld,\"releases\":%lld,\"misses\":%lld,\"miss_rate\":%.6f}", key, (long long)w->from,
            (long long)w->releases, (long long)w->misses, w->releases ? (double)w->misses / (double)w->releases : 0.0);
}

void tw_write_summary(struct tw_shared *sh, int complete, const char *error)
{
    const struct tw_config *c = &sh->cfg;
    FILE *f = sh->out;
    int64_t inj = atomic_load(&sh->injected_ns);
    int64_t det = atomic_load(&sh->detected_ns);
    int64_t con = atomic_load(&sh->contained_ns);

    size_t nc = atomic_load(&sh->log_ctl.count);
    int64_t *jit = calloc(nc + 1, sizeof *jit);
    int64_t execs = 0, late_execs = 0, missed_rel = 0, worst = INT64_MIN;
    int64_t run = 0, max_run = 0;
    double min_dist = INFINITY;
    struct window_count pre = {.from = 0}, post = {.from = inj}, postc = {.from = con};
    /* pre-injection window covers releases before the injection (or the whole run in baseline) */
    for (size_t i = 0; i < nc; i++) {
        const struct tw_event *e = &sh->log_ctl.ev[i];
        if (e->type != EV_CYCLE) {
            continue;
        }
        for (int j = e->u.cyc.missed_releases; j >= 1; j--) {
            int64_t r = e->u.cyc.release - (int64_t)j * c->period_ns;
            if (inj < 0 || r + c->deadline_ns <= inj) {
                pre.releases++, pre.misses++;
            }
            wc_add(&post, r + c->deadline_ns, 1);
            wc_add(&postc, r, 1);
        }
        missed_rel += e->u.cyc.missed_releases;
        run += e->u.cyc.missed_releases;
        if (run > max_run) {
            max_run = run;
        }
        execs++;
        jit[execs - 1] = e->u.cyc.jitter;
        if (e->u.cyc.miss) {
            late_execs++;
            run++;
        } else {
            run = 0;
        }
        if (run > max_run) {
            max_run = run;
        }
        if (e->u.cyc.lateness > worst) {
            worst = e->u.cyc.lateness;
        }
        if (inj < 0 || e->u.cyc.release + c->deadline_ns <= inj) {
            pre.releases++, pre.misses += e->u.cyc.miss;
        }
        wc_add(&post, e->u.cyc.release + c->deadline_ns, e->u.cyc.miss);
        wc_add(&postc, e->u.cyc.release, e->u.cyc.miss);
        double d = c->stop_line_m - e->u.cyc.x;
        if (d < min_dist) {
            min_dist = d;
        }
    }
    double stop_dist = c->stop_line_m - sh->stop_x;
    if (stop_dist < min_dist) {
        min_dist = stop_dist;
    }
    int64_t releases = execs + missed_rel;
    int64_t misses = late_execs + missed_rel;

    size_t np = atomic_load(&sh->log_perc.count);
    int64_t *lat = calloc(np + 1, sizeof *lat);
    size_t nl = 0;
    for (size_t i = 0; i < np; i++) {
        const struct tw_event *e = &sh->log_perc.ev[i];
        if (e->type == EV_BURST) {
            lat[nl++] = e->u.burst.latency;
        }
    }

    size_t nw = atomic_load(&sh->log_ward.count);
    double u_pre = 0, u_post = 0;
    int n_pre = 0, n_post = 0;
    struct tw_sched_readback rb;
    int have_rb = 0;
    for (size_t i = 0; i < nw; i++) {
        const struct tw_event *e = &sh->log_ward.ev[i];
        if (e->type == EV_WINDOW) {
            if (inj < 0 || e->t_ns < inj) {
                u_pre += e->u.win.util, n_pre++;
            } else {
                u_post += e->u.win.util, n_post++;
            }
        } else if (e->type == EV_CONTAIN_OK || e->type == EV_CONTAIN_FAIL) {
            rb = e->u.con.rb;
            have_rb = 1;
        }
    }
    if (!have_rb) {
        /* no live switch happened: use perception's own readback from just before it exited */
        rb = sh->perception_final_rb;
    }

    tw_json_prefix(f, sh, tw_now_ns() - sh->t0, "run_completed");
    fprintf(f, ",\"complete\":%s,\"error\":", complete ? "true" : "false");
    if (error) {
        fprintf(f, "\"%s\"", error);
    } else {
        fputs("null", f);
    }
    fprintf(f, ",\"logs_overflow\":%s", (atomic_load(&sh->log_ctl.overflow) || atomic_load(&sh->log_perc.overflow) ||
                                         atomic_load(&sh->log_ward.overflow)) ? "true" : "false");
    fprintf(f, ",\"summary\":{\"controller\":{\"releases\":%lld,\"executions\":%lld,\"late_executions\":%lld,\"missed_releases\":%lld,"
               "\"misses\":%lld,\"miss_rate\":%.6f,\"worst_lateness_ns\":%lld,\"max_consecutive_misses\":%lld,",
            (long long)releases, (long long)execs, (long long)late_execs, (long long)missed_rel, (long long)misses,
            releases ? (double)misses / (double)releases : 0.0, (long long)worst, (long long)max_run);
    write_dist(f, "jitter_ns", jit, (size_t)execs);
    pre.from = 0;
    wc_write(f, "pre_injection", &pre);
    wc_write(f, "post_injection", &post);
    wc_write(f, "post_containment", &postc);
    fputs("},\"perception\":{", f);
    write_dist(f, "burst_latency_ns", lat, nl);
    fprintf(f, ",\"util_mean_pre_injection\":%.6f,\"util_mean_post_injection\":", n_pre ? u_pre / n_pre : 0.0);
    if (n_post) {
        fprintf(f, "%.6f", u_post / n_post);
    } else {
        fputs("null", f);
    }
    fprintf(f, "},\"warden\":{\"injected_ns\":%lld,\"detected_ns\":%lld,\"detection_latency_ns\":%lld,\"contained_ns\":%lld,"
               "\"containment_latency_ns\":%lld",
            (long long)inj, (long long)det, (long long)(inj >= 0 && det >= 0 ? det - inj : -1), (long long)con,
            (long long)(inj >= 0 && con >= 0 ? con - inj : -1));
    fprintf(f, ",\"perception_policy_readback\":{\"rc\":%d,\"policy\":\"%s\",\"sched_priority\":%d,\"sched_curpriority\":%d", rb.rc,
            tw_policy_name(rb.policy), rb.prio, rb.curprio);
    if (rb.policy == SCHED_SPORADIC) {
        fprintf(f, ",\"sched_ss_low_priority\":%d,\"sched_ss_max_repl\":%d,\"sched_ss_init_budget_ns\":%lld,\"sched_ss_repl_period_ns\":%lld",
                rb.ss_low, rb.ss_max_repl, (long long)rb.ss_budget_ns, (long long)rb.ss_repl_ns);
    }
    fputs("}},", f);
    if (isinf(sh->stop_x)) {
        fprintf(f, "\"robot\":{\"stop_line_m\":%.4f,\"final_x_m\":null,\"overshoot_m\":null,\"braked\":false,\"brake_t_ns\":-1}",
                c->stop_line_m);
    } else {
        fprintf(f, "\"robot\":{\"stop_line_m\":%.4f,\"final_x_m\":%.6f,\"overshoot_m\":%.6f,\"min_distance_to_line_m\":%.6f,"
                   "\"braked\":true,\"brake_t_ns\":%lld}",
                c->stop_line_m, sh->stop_x, sh->stop_x - c->stop_line_m, min_dist, (long long)sh->brake_t_ns);
    }
    fputs("}}\n", f);
    fflush(f);
    free(jit);
    free(lat);
}
