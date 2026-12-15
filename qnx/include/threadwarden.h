/* ThreadWarden: shared types for the QNX 8.0 runaway-thread containment experiment. */
#ifndef THREADWARDEN_H
#define THREADWARDEN_H

#include <pthread.h>
#include <sched.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <time.h>

#define TW_SCHEMA_VERSION 1
#define TW_LOG_CAP 16384

enum tw_mode {
    MODE_BASELINE = 0,
    MODE_UNCONTAINED,
    MODE_WARDEN,
    MODE_SPORADIC_STATIC,
    MODE_NAIVE_DEMOTE,
};

struct tw_config {
    enum tw_mode mode;
    const char *mode_name;
    char run_id[96];
    const char *out_path;
    const char *virt;

    int64_t duration_ns;
    int64_t inject_ns;
    int64_t period_ns;
    int64_t deadline_ns;
    int64_t ctrl_work_ns;
    int64_t perc_work_ns;
    int64_t window_ns;

    int prio_controller;
    int prio_perception;
    int prio_warden;
    int prio_recorder;
    int prio_demote;

    int ss_low_prio;
    int ss_max_repl;
    int64_t ss_budget_ns;
    int64_t ss_repl_period_ns;

    double detect_util;
    int detect_windows;

    double cruise_mps;
    double brake_mps2;
    double margin_m;
    double brake_lead_s;
    double stop_line_m; /* derived from physics in main.c, never tuned */

    int num_cpu;
    int rt_core;
    int warden_core;
};

enum tw_ev_type {
    EV_CYCLE = 1,
    EV_BURST,
    EV_WINDOW,
    EV_BUG,
    EV_DETECT,
    EV_CONTAIN_REQ,
    EV_CONTAIN_OK,
    EV_CONTAIN_FAIL,
    EV_THREAD,
};

struct tw_sched_readback {
    int rc;
    int policy;
    int prio;
    int curprio;
    int ss_low;
    int ss_max_repl;
    int64_t ss_budget_ns;
    int64_t ss_repl_ns;
};

struct tw_event {
    int type;
    int64_t t_ns; /* relative to run start t0 */
    union {
        struct {
            int64_t idx, release, start, end, jitter, lateness;
            int missed_releases;
            int miss;
            double x, v;
            int brake;
        } cyc;
        struct {
            int64_t release, end, latency;
        } burst;
        struct {
            int64_t cpu_delta, wall_delta;
            double util;
            int policy, prio, curprio;
        } win;
        struct {
            int64_t latency;
            double util;
            int consecutive;
        } det;
        struct {
            int rc;
            int64_t latency;
            int64_t call_ns;
            struct tw_sched_readback rb;
        } con;
        struct {
            char name[16];
            int core;
            int rc_pin;
            unsigned runmask_readback;
            struct tw_sched_readback rb;
        } thr;
    } u;
};

/* Append-only, single-producer log. The producer publishes with a release store of
 * count; the recorder drains with an acquire load. No locks, no I/O on the producer. */
struct tw_log {
    struct tw_event ev[TW_LOG_CAP];
    _Atomic size_t count;
    size_t drained;
    atomic_bool overflow;
};

struct tw_shared {
    struct tw_config cfg;
    char hostname[260];
    int64_t t0; /* CLOCK_MONOTONIC ns of run start */
    atomic_bool stop;
    atomic_bool threads_done;
    _Atomic int64_t injected_ns;  /* -1 until the bug fires, else relative ns */
    _Atomic int64_t detected_ns;  /* -1 until detection */
    _Atomic int64_t contained_ns; /* -1 until containment applied */
    _Atomic int perception_ready;
    pthread_t perception_tid;
    struct tw_sched_readback perception_final_rb; /* perception's own readback just before it exits */

    struct tw_log log_ctl;
    struct tw_log log_perc;
    struct tw_log log_ward;
    struct tw_log log_rec;

    /* robot end state, written by the controller after its last cycle */
    double final_x, final_v, stop_x;
    int final_brake;
    int64_t brake_t_ns;

    FILE *out;
};

/* common.c */
int64_t tw_now_ns(void);
int64_t tw_ts_ns(const struct timespec *ts);
void tw_sleep_until(int64_t abs_ns);
void tw_burn_cpu_ns(int64_t ns);
void tw_log_push(struct tw_log *log, const struct tw_event *ev);
void tw_pin_self(struct tw_shared *sh, struct tw_log *log, const char *name, int core);
void tw_sched_read(pthread_t tid, struct tw_sched_readback *rb);
const char *tw_policy_name(int policy);
void tw_fill_sporadic(const struct tw_config *cfg, struct sched_param *sp);

/* thread entry points */
void *controller_main(void *arg);
void *perception_main(void *arg);
void *warden_main(void *arg);
void *recorder_main(void *arg);

/* warden.c */
int apply_sporadic(struct tw_shared *sh, pthread_t tid, struct tw_sched_readback *rb);

/* recorder.c */
void tw_json_prefix(FILE *f, const struct tw_shared *sh, int64_t t_ns, const char *event);
void tw_write_event(FILE *f, const struct tw_shared *sh, const struct tw_event *ev);
void tw_drain_all(struct tw_shared *sh);

/* metrics.c */
void tw_write_summary(struct tw_shared *sh, int complete, const char *error);

#endif
