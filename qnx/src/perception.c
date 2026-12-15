/* The legitimate high-priority perception thread, with an injectable runaway bug. */
#include <string.h>

#include "threadwarden.h"

static volatile uint64_t spin_sink;

void *perception_main(void *arg)
{
    struct tw_shared *sh = arg;
    const struct tw_config *c = &sh->cfg;
    tw_pin_self(sh, &sh->log_perc, "perception", c->rt_core);
    atomic_store(&sh->perception_ready, 1);

    int64_t release = sh->t0;
    while (!atomic_load(&sh->stop)) {
        tw_sleep_until(release);
        int64_t now = tw_now_ns();

        if (c->mode != MODE_BASELINE && now - sh->t0 >= c->inject_ns) {
            /* The simulated bug: an unbounded loop. Only the kill switch ends it. */
            atomic_store(&sh->injected_ns, now - sh->t0);
            while (!atomic_load_explicit(&sh->stop, memory_order_relaxed)) {
                spin_sink++;
            }
            break;
        }

        tw_burn_cpu_ns(c->perc_work_ns);
        int64_t end = tw_now_ns();

        struct tw_event ev;
        memset(&ev, 0, sizeof ev);
        ev.type = EV_BURST;
        ev.t_ns = end - sh->t0;
        ev.u.burst.release = release - sh->t0;
        ev.u.burst.end = end - sh->t0;
        ev.u.burst.latency = end - release;
        tw_log_push(&sh->log_perc, &ev);

        release += c->period_ns;
    }
    tw_sched_read(pthread_self(), &sh->perception_final_rb);
    return NULL;
}
