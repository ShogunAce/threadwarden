/* Time helpers, CPU burn, lock-free logs, core pinning and scheduling readback. */
#include <errno.h>
#include <string.h>
#include <sys/neutrino.h>

#include "threadwarden.h"

int64_t tw_ts_ns(const struct timespec *ts)
{
    return (int64_t)ts->tv_sec * 1000000000LL + ts->tv_nsec;
}

int64_t tw_now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return tw_ts_ns(&ts);
}

void tw_sleep_until(int64_t abs_ns)
{
    struct timespec ts = {.tv_sec = abs_ns / 1000000000LL, .tv_nsec = abs_ns % 1000000000LL};
    while (clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL) == EINTR) {
    }
}

/* Burns ns of this thread's own CPU time (not wall time), so preemption does not shorten the work. */
void tw_burn_cpu_ns(int64_t ns)
{
    struct timespec ts;
    volatile uint64_t sink = 0;
    clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    int64_t start = tw_ts_ns(&ts);
    do {
        for (int i = 0; i < 256; i++) {
            sink++;
        }
        clock_gettime(CLOCK_THREAD_CPUTIME_ID, &ts);
    } while (tw_ts_ns(&ts) - start < ns);
}

void tw_log_push(struct tw_log *log, const struct tw_event *ev)
{
    size_t n = atomic_load_explicit(&log->count, memory_order_relaxed);
    if (n >= TW_LOG_CAP) {
        atomic_store(&log->overflow, true);
        return;
    }
    log->ev[n] = *ev;
    atomic_store_explicit(&log->count, n + 1, memory_order_release);
}

const char *tw_policy_name(int policy)
{
    switch (policy) {
    case SCHED_FIFO: return "SCHED_FIFO";
    case SCHED_RR: return "SCHED_RR";
    case SCHED_OTHER: return "SCHED_OTHER";
    case SCHED_SPORADIC: return "SCHED_SPORADIC";
    default: return "UNKNOWN";
    }
}

void tw_sched_read(pthread_t tid, struct tw_sched_readback *rb)
{
    struct sched_param sp;
    int policy = -1;
    memset(&sp, 0, sizeof sp);
    memset(rb, 0, sizeof *rb);
    rb->rc = pthread_getschedparam(tid, &policy, &sp);
    rb->policy = policy;
    rb->prio = sp.sched_priority;
    rb->curprio = sp.sched_curpriority;
    if (policy == SCHED_SPORADIC) {
        rb->ss_low = sp.sched_ss_low_priority;
        rb->ss_max_repl = sp.sched_ss_max_repl;
        rb->ss_budget_ns = tw_ts_ns(&sp.sched_ss_init_budget);
        rb->ss_repl_ns = tw_ts_ns(&sp.sched_ss_repl_period);
    }
}

void tw_fill_sporadic(const struct tw_config *cfg, struct sched_param *sp)
{
    memset(sp, 0, sizeof *sp);
    sp->sched_priority = cfg->prio_perception;
    sp->sched_ss_low_priority = cfg->ss_low_prio;
    sp->sched_ss_max_repl = cfg->ss_max_repl;
    sp->sched_ss_init_budget.tv_sec = cfg->ss_budget_ns / 1000000000LL;
    sp->sched_ss_init_budget.tv_nsec = cfg->ss_budget_ns % 1000000000LL;
    sp->sched_ss_repl_period.tv_sec = cfg->ss_repl_period_ns / 1000000000LL;
    sp->sched_ss_repl_period.tv_nsec = cfg->ss_repl_period_ns % 1000000000LL;
}

/* Pins the calling thread to one core with ThreadCtl(_NTO_TCTL_RUNMASK), then reads the
 * mask back with _NTO_TCTL_RUNMASK_GET_AND_SET (setting the same mask) and logs both. */
void tw_pin_self(struct tw_shared *sh, struct tw_log *log, const char *name, int core)
{
    struct tw_event ev;
    memset(&ev, 0, sizeof ev);
    ev.type = EV_THREAD;
    ev.t_ns = tw_now_ns() - sh->t0;
    strncpy(ev.u.thr.name, name, sizeof ev.u.thr.name - 1);
    ev.u.thr.core = core;

    unsigned mask = 1u << core;
    ev.u.thr.rc_pin = ThreadCtl(_NTO_TCTL_RUNMASK, (void *)(uintptr_t)mask);
    if (ev.u.thr.rc_pin == -1) {
        ev.u.thr.rc_pin = errno;
    }
    unsigned rb = mask;
    if (ThreadCtl(_NTO_TCTL_RUNMASK_GET_AND_SET, &rb) == -1) {
        rb = 0;
    }
    ev.u.thr.runmask_readback = rb;
    tw_sched_read(pthread_self(), &ev.u.thr.rb);
    pthread_setname_np(pthread_self(), name);
    tw_log_push(log, &ev);
}
