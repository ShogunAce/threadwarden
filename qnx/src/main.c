/* ThreadWarden: detect a runaway high-priority thread from its CPU-time clock and contain it
 * with SCHED_SPORADIC, while a pinned controller is measured against its deadline.
 * Usage: threadwarden --mode=baseline|uncontained|warden|sporadic_static|naive_demote [options] */
#include <errno.h>
#include <getopt.h>
#include <limits.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/syspage.h>
#include <sys/utsname.h>
#include <unistd.h>

#include "threadwarden.h"

static struct tw_shared g_sh;

static void on_alarm(int sig)
{
    (void)sig;
    /* Hard run timeout: process exit kills every thread, including a spinning one. */
    static const char msg[] = "threadwarden: hard timeout, exiting\n";
    write(2, msg, sizeof msg - 1);
    _exit(3);
}

static int64_t ms(double v) { return (int64_t)(v * 1e6); }

static void usage(void)
{
    fprintf(stderr,
            "usage: threadwarden --mode=baseline|uncontained|warden|sporadic_static|naive_demote\n"
            "  [--out=PATH] [--run-id=ID] [--virt=LABEL] [--duration-s=8] [--inject-s=3]\n"
            "  [--period-ms=10] [--ctrl-work-ms=1] [--perc-work-ms=1] [--ss-budget-ms=3]\n"
            "  [--ss-repl-ms=10] [--ss-low-prio=5] [--ss-max-repl=5] [--detect-util=0.7] [--detect-windows=3]\n");
}

static int set_mode(struct tw_config *c, const char *m)
{
    static const struct { const char *n; enum tw_mode m; } modes[] = {
        {"baseline", MODE_BASELINE}, {"uncontained", MODE_UNCONTAINED}, {"warden", MODE_WARDEN},
        {"sporadic_static", MODE_SPORADIC_STATIC}, {"naive_demote", MODE_NAIVE_DEMOTE},
    };
    for (size_t i = 0; i < sizeof modes / sizeof modes[0]; i++) {
        if (strcmp(m, modes[i].n) == 0) {
            c->mode = modes[i].m;
            c->mode_name = modes[i].n;
            return 0;
        }
    }
    return -1;
}

static void run_error(struct tw_shared *sh, const char *what, int err)
{
    fprintf(stderr, "threadwarden: %s: %s\n", what, strerror(err));
    if (sh->out) {
        tw_json_prefix(sh->out, sh, tw_now_ns() - sh->t0, "run_error");
        fprintf(sh->out, ",\"what\":\"%s\",\"errno\":%d,\"error\":\"%s\"}\n", what, err, strerror(err));
        fflush(sh->out);
    }
}

static int create_rt(pthread_t *tid, void *(*fn)(void *), int policy, const struct sched_param *sp)
{
    pthread_attr_t a;
    pthread_attr_init(&a);
    pthread_attr_setinheritsched(&a, PTHREAD_EXPLICIT_SCHED);
    pthread_attr_setschedpolicy(&a, policy);
    pthread_attr_setschedparam(&a, sp);
    int rc = pthread_create(tid, &a, fn, &g_sh);
    pthread_attr_destroy(&a);
    return rc;
}

static void fifo(struct sched_param *sp, int prio)
{
    memset(sp, 0, sizeof *sp);
    sp->sched_priority = prio;
}

static void write_run_started(struct tw_shared *sh)
{
    const struct tw_config *c = &sh->cfg;
    struct utsname u;
    uname(&u);
    struct timespec res;
    clock_getres(CLOCK_MONOTONIC, &res);
    const char *model = SYSPAGE_ENTRY(strings)->data + SYSPAGE_ENTRY(cpuinfo)->name;
    FILE *f = sh->out;
    tw_json_prefix(f, sh, 0, "run_started");
    fprintf(f, ",\"target_info\":{\"sysname\":\"%s\",\"nodename\":\"%s\",\"release\":\"%s\",\"version\":\"%s\",\"machine\":\"%s\","
               "\"num_cpu\":%d,\"cpu_model\":\"%s\",\"clock_res_ns\":%ld,\"virtualized\":\"%s\",\"fifo_prio_min\":%d,\"fifo_prio_max\":%d}",
            u.sysname, u.nodename, u.release, u.version, u.machine, c->num_cpu, model, res.tv_nsec, c->virt,
            sched_get_priority_min(SCHED_FIFO), sched_get_priority_max(SCHED_FIFO));
    fprintf(f, ",\"config\":{\"duration_ns\":%lld,\"inject_ns\":%lld,\"period_ns\":%lld,\"deadline_ns\":%lld,\"ctrl_work_ns\":%lld,"
               "\"perc_work_ns\":%lld,\"window_ns\":%lld,\"prio_controller\":%d,\"prio_perception\":%d,\"prio_warden\":%d,"
               "\"prio_recorder\":%d,\"prio_demote\":%d,\"ss_low_priority\":%d,\"ss_max_repl\":%d,\"ss_init_budget_ns\":%lld,"
               "\"ss_repl_period_ns\":%lld,\"detect_util\":%.3f,\"detect_windows\":%d,\"rt_core\":%d,\"warden_core\":%d,"
               "\"cruise_mps\":%.3f,\"brake_mps2\":%.3f,\"margin_m\":%.3f,\"brake_lead_s\":%.3f,\"stop_line_m\":%.4f}}\n",
            (long long)c->duration_ns, (long long)c->inject_ns, (long long)c->period_ns, (long long)c->deadline_ns,
            (long long)c->ctrl_work_ns, (long long)c->perc_work_ns, (long long)c->window_ns, c->prio_controller, c->prio_perception,
            c->prio_warden, c->prio_recorder, c->prio_demote, c->ss_low_prio, c->ss_max_repl, (long long)c->ss_budget_ns,
            (long long)c->ss_repl_period_ns, c->detect_util, c->detect_windows, c->rt_core, c->warden_core, c->cruise_mps,
            c->brake_mps2, c->margin_m, c->brake_lead_s, c->stop_line_m);
    fflush(f);
}

int main(int argc, char **argv)
{
    struct tw_shared *sh = &g_sh;
    struct tw_config *c = &sh->cfg;
    c->mode = -1;
    c->virt = "unlabeled";
    c->out_path = NULL;
    c->duration_ns = ms(8000);
    c->inject_ns = ms(3000);
    c->period_ns = ms(10);
    c->ctrl_work_ns = ms(1);
    c->perc_work_ns = ms(1);
    c->window_ns = ms(10);
    c->prio_controller = 40;
    c->prio_perception = 50;
    c->prio_warden = 60;
    c->prio_recorder = 12;
    c->prio_demote = 30;
    c->ss_low_prio = 5;
    c->ss_max_repl = 5;
    c->ss_budget_ns = ms(3);
    c->ss_repl_period_ns = ms(10);
    c->detect_util = 0.70;
    c->detect_windows = 3;
    c->cruise_mps = 2.0;
    c->brake_mps2 = 4.0;
    c->margin_m = 0.15;
    c->brake_lead_s = 1.0;

    static const struct option opts[] = {
        {"mode", required_argument, 0, 'm'}, {"out", required_argument, 0, 'o'}, {"run-id", required_argument, 0, 'r'},
        {"virt", required_argument, 0, 'v'}, {"duration-s", required_argument, 0, 'd'}, {"inject-s", required_argument, 0, 'i'},
        {"period-ms", required_argument, 0, 'p'}, {"ctrl-work-ms", required_argument, 0, 'c'},
        {"perc-work-ms", required_argument, 0, 'w'}, {"ss-budget-ms", required_argument, 0, 'b'},
        {"ss-repl-ms", required_argument, 0, 'R'}, {"ss-low-prio", required_argument, 0, 'L'},
        {"ss-max-repl", required_argument, 0, 'M'}, {"detect-util", required_argument, 0, 'u'},
        {"detect-windows", required_argument, 0, 'n'}, {"help", no_argument, 0, 'h'}, {0, 0, 0, 0},
    };
    int ch;
    while ((ch = getopt_long(argc, argv, "", opts, NULL)) != -1) {
        switch (ch) {
        case 'm': if (set_mode(c, optarg) != 0) { usage(); return 2; } break;
        case 'o': c->out_path = optarg; break;
        case 'r': snprintf(c->run_id, sizeof c->run_id, "%s", optarg); break;
        case 'v': c->virt = optarg; break;
        case 'd': c->duration_ns = ms(atof(optarg) * 1000); break;
        case 'i': c->inject_ns = ms(atof(optarg) * 1000); break;
        case 'p': c->period_ns = ms(atof(optarg)); break;
        case 'c': c->ctrl_work_ns = ms(atof(optarg)); break;
        case 'w': c->perc_work_ns = ms(atof(optarg)); break;
        case 'b': c->ss_budget_ns = ms(atof(optarg)); break;
        case 'R': c->ss_repl_period_ns = ms(atof(optarg)); break;
        case 'L': c->ss_low_prio = atoi(optarg); break;
        case 'M': c->ss_max_repl = atoi(optarg); break;
        case 'u': c->detect_util = atof(optarg); break;
        case 'n': c->detect_windows = atoi(optarg); break;
        case 'h': usage(); return 0;
        default: usage(); return 2;
        }
    }
    if ((int)c->mode < 0) {
        usage();
        return 2;
    }
    c->deadline_ns = c->period_ns;
    c->window_ns = c->period_ns;
    /* Stop line from physics, set once: braking must begin brake_lead_s after injection. */
    c->stop_line_m = c->cruise_mps * ((double)c->inject_ns / 1e9 + c->brake_lead_s) +
                     c->cruise_mps * c->cruise_mps / (2.0 * c->brake_mps2) + c->margin_m;

    c->num_cpu = _syspage_ptr->num_cpu;
    if (c->num_cpu < 2) {
        fprintf(stderr, "threadwarden: needs at least 2 CPUs (found %d); a runaway on a single core would starve the shell\n",
                c->num_cpu);
        return 2;
    }
    c->rt_core = c->num_cpu - 1;
    c->warden_core = c->num_cpu - 2;

    struct utsname u;
    uname(&u);
    snprintf(sh->hostname, sizeof sh->hostname, "%s", u.nodename);
    if (!c->run_id[0]) {
        struct timespec rt;
        clock_gettime(CLOCK_REALTIME, &rt);
        snprintf(c->run_id, sizeof c->run_id, "%s_%lld", c->mode_name, (long long)rt.tv_sec);
    }
    char pathbuf[256];
    if (!c->out_path) {
        snprintf(pathbuf, sizeof pathbuf, "%s.jsonl", c->run_id);
        c->out_path = pathbuf;
    }
    sh->out = fopen(c->out_path, "w");
    if (!sh->out) {
        perror(c->out_path);
        return 1;
    }
    static char iobuf[1 << 20];
    setvbuf(sh->out, iobuf, _IOFBF, sizeof iobuf);

    atomic_store(&sh->injected_ns, -1);
    atomic_store(&sh->detected_ns, -1);
    atomic_store(&sh->contained_ns, -1);
    sh->t0 = tw_now_ns() + ms(200);
    write_run_started(sh);

    /* Validate the requested parameters before touching the scheduler. */
    int pmax = sched_get_priority_max(SCHED_FIFO), pmin = sched_get_priority_min(SCHED_FIFO);
    int prios[] = {c->prio_controller, c->prio_perception, c->prio_warden, c->prio_recorder, c->prio_demote, c->ss_low_prio};
    for (size_t i = 0; i < sizeof prios / sizeof prios[0]; i++) {
        if (prios[i] < pmin || prios[i] > pmax) {
            run_error(sh, "priority out of range", EINVAL);
            return 2;
        }
    }
    /* One controller event per period must fit in the append-only log, or the run could not be verified. */
    if (c->period_ns < ms(1) || c->duration_ns < c->period_ns || c->duration_ns / c->period_ns > TW_LOG_CAP - 64 ||
        c->ctrl_work_ns < 0 || c->ctrl_work_ns >= c->period_ns || c->perc_work_ns < 0 || c->perc_work_ns >= c->period_ns) {
        run_error(sh, "invalid timing parameters", EINVAL);
        return 2;
    }
    if (c->mode != MODE_BASELINE && (c->inject_ns < 0 || c->inject_ns >= c->duration_ns)) {
        run_error(sh, "injection time must fall inside the run", EINVAL);
        return 2;
    }
    if (c->detect_windows < 1 || !(c->detect_util > 0.0 && c->detect_util < 1.0)) {
        run_error(sh, "invalid detection parameters", EINVAL);
        return 2;
    }
    if (c->ss_low_prio >= c->prio_perception || c->ss_budget_ns <= 0 || c->ss_budget_ns > c->ss_repl_period_ns || c->ss_max_repl < 1 ||
        c->ss_max_repl >= SS_REPL_MAX) {
        run_error(sh, "invalid sporadic parameters", EINVAL);
        return 2;
    }

    signal(SIGALRM, on_alarm);
    alarm((unsigned)(c->duration_ns / 1000000000LL) + 10);

    pthread_t t_rec, t_ctl, t_perc, t_ward;
    struct sched_param sp;
    int rc;

    fifo(&sp, c->prio_recorder);
    if ((rc = create_rt(&t_rec, recorder_main, SCHED_FIFO, &sp)) != 0) {
        run_error(sh, "create recorder", rc);
        return 1;
    }
    fifo(&sp, c->prio_controller);
    if ((rc = create_rt(&t_ctl, controller_main, SCHED_FIFO, &sp)) != 0) {
        run_error(sh, "create controller", rc);
        atomic_store(&sh->stop, true);
        return 1;
    }
    int ppolicy = SCHED_FIFO;
    if (c->mode == MODE_SPORADIC_STATIC) {
        ppolicy = SCHED_SPORADIC;
        tw_fill_sporadic(c, &sp);
    } else if (c->mode == MODE_NAIVE_DEMOTE) {
        fifo(&sp, c->prio_demote);
    } else {
        fifo(&sp, c->prio_perception);
    }
    if ((rc = create_rt(&t_perc, perception_main, ppolicy, &sp)) != 0) {
        run_error(sh, "create perception", rc);
        atomic_store(&sh->stop, true);
        return 1;
    }
    sh->perception_tid = t_perc;
    fifo(&sp, c->prio_warden);
    if ((rc = create_rt(&t_ward, warden_main, SCHED_FIFO, &sp)) != 0) {
        run_error(sh, "create warden", rc);
        atomic_store(&sh->stop, true); /* kill switch, no warden to set it */
        return 1;
    }

    pthread_join(t_ward, NULL);
    pthread_join(t_perc, NULL);
    pthread_join(t_ctl, NULL);
    alarm(0);

    atomic_store(&sh->threads_done, true);
    pthread_join(t_rec, NULL);
    tw_write_summary(sh, 1, NULL);
    fclose(sh->out);
    printf("%s: run %s complete, wrote %s\n", c->mode_name, c->run_id, c->out_path);
    return 0;
}
