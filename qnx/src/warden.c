/* The warden: samples perception's CPU-time clock, detects a runaway, and asks the
 * kernel to contain it with SCHED_SPORADIC. Also ends the run (kill switch). */
#include <errno.h>
#include <string.h>

#include "threadwarden.h"

/* Live policy switch of another thread to SCHED_SPORADIC, then kernel readback. */
int apply_sporadic(struct tw_shared *sh, pthread_t tid, struct tw_sched_readback *rb)
{
    struct sched_param sp;
    tw_fill_sporadic(&sh->cfg, &sp);
    int rc = pthread_setschedparam(tid, SCHED_SPORADIC, &sp);
    tw_sched_read(tid, rb);
    return rc;
}

void *warden_main(void *arg)
{
    struct tw_shared *sh = arg;
    const struct tw_config *c = &sh->cfg;
    tw_pin_self(sh, &sh->log_ward, "warden", c->warden_core);

    clockid_t cid;
    int crc = pthread_getcpuclockid(sh->perception_tid, &cid);

    struct timespec ts;
    tw_sleep_until(sh->t0);
    int64_t prev_wall = tw_now_ns();
    clock_gettime(cid, &ts);
    int64_t prev_cpu = crc == 0 ? tw_ts_ns(&ts) : 0;

    int64_t next = sh->t0 + c->window_ns;
    int consecutive = 0;
    int detected = 0;
    int bug_logged = 0;

    for (;;) {
        tw_sleep_until(next);
        int64_t wall = tw_now_ns();
        int64_t cpu = 0;
        if (crc == 0 && clock_gettime(cid, &ts) == 0) {
            cpu = tw_ts_ns(&ts);
        }

        struct tw_event ev;
        memset(&ev, 0, sizeof ev);
        ev.type = EV_WINDOW;
        ev.t_ns = wall - sh->t0;
        ev.u.win.cpu_delta = cpu - prev_cpu;
        ev.u.win.wall_delta = wall - prev_wall;
        ev.u.win.util = ev.u.win.wall_delta > 0 ? (double)ev.u.win.cpu_delta / (double)ev.u.win.wall_delta : 0.0;
        struct tw_sched_readback rb;
        tw_sched_read(sh->perception_tid, &rb);
        ev.u.win.policy = rb.policy;
        ev.u.win.prio = rb.prio;
        ev.u.win.curprio = rb.curprio;
        tw_log_push(&sh->log_ward, &ev);
        double util = ev.u.win.util;
        prev_cpu = cpu;
        prev_wall = wall;

        int64_t inj = atomic_load(&sh->injected_ns);
        if (inj >= 0 && !bug_logged) {
            memset(&ev, 0, sizeof ev);
            ev.type = EV_BUG;
            ev.t_ns = inj;
            tw_log_push(&sh->log_ward, &ev);
            bug_logged = 1;
        }

        /* Detection is blind to the injection flag: it only sees CPU time. */
        if (!detected) {
            consecutive = util > c->detect_util ? consecutive + 1 : 0;
            if (consecutive >= c->detect_windows) {
                detected = 1;
                int64_t det = wall - sh->t0;
                atomic_store(&sh->detected_ns, det);
                memset(&ev, 0, sizeof ev);
                ev.type = EV_DETECT;
                ev.t_ns = det;
                ev.u.det.latency = inj >= 0 ? det - inj : -1;
                ev.u.det.util = util;
                ev.u.det.consecutive = consecutive;
                tw_log_push(&sh->log_ward, &ev);

                if (c->mode == MODE_WARDEN) {
                    memset(&ev, 0, sizeof ev);
                    ev.type = EV_CONTAIN_REQ;
                    int64_t t_call = tw_now_ns();
                    ev.t_ns = t_call - sh->t0;
                    tw_log_push(&sh->log_ward, &ev);

                    int rc = apply_sporadic(sh, sh->perception_tid, &rb);
                    int64_t done = tw_now_ns() - sh->t0;
                    memset(&ev, 0, sizeof ev);
                    ev.t_ns = done;
                    ev.u.con.rc = rc;
                    ev.u.con.latency = inj >= 0 ? done - inj : -1;
                    ev.u.con.call_ns = (done + sh->t0) - t_call;
                    ev.u.con.rb = rb;
                    if (rc == 0 && rb.policy == SCHED_SPORADIC) {
                        ev.type = EV_CONTAIN_OK;
                        atomic_store(&sh->contained_ns, done);
                    } else {
                        ev.type = EV_CONTAIN_FAIL;
                    }
                    tw_log_push(&sh->log_ward, &ev);
                }
            }
        }

        if (wall - sh->t0 >= c->duration_ns) {
            atomic_store(&sh->stop, true); /* kill switch: ends the spin loop */
            break;
        }
        next += c->window_ns;
    }
    return NULL;
}
