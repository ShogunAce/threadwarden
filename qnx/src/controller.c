/* The robot stopping controller and its simulated world model (zero-order hold). */
#include <math.h>
#include <string.h>

#include "threadwarden.h"

struct robot {
    double x, v;
    int brake;
    int64_t last_ns;
};

/* Advance the simulated robot from its last update to now, holding the previous brake
 * command for the whole gap. A starved controller therefore lets the robot keep rolling. */
static void robot_advance(struct robot *r, const struct tw_config *c, int64_t now)
{
    double dt = (double)(now - r->last_ns) / 1e9;
    if (dt < 0) {
        dt = 0;
    }
    if (r->brake) {
        double t_stop = r->v / c->brake_mps2;
        if (dt >= t_stop) {
            r->x += r->v * r->v / (2.0 * c->brake_mps2);
            r->v = 0;
        } else {
            r->x += r->v * dt - 0.5 * c->brake_mps2 * dt * dt;
            r->v -= c->brake_mps2 * dt;
        }
    } else {
        r->x += r->v * dt;
    }
    r->last_ns = now;
}

static void robot_decide(struct robot *r, const struct tw_config *c)
{
    if (r->brake) {
        return;
    }
    double d_stop = r->v * r->v / (2.0 * c->brake_mps2) + c->margin_m;
    if (d_stop >= c->stop_line_m - r->x) {
        r->brake = 1;
    }
}

void *controller_main(void *arg)
{
    struct tw_shared *sh = arg;
    const struct tw_config *c = &sh->cfg;
    tw_pin_self(sh, &sh->log_ctl, "controller", c->rt_core);

    struct robot r = {.x = 0.0, .v = c->cruise_mps, .brake = 0, .last_ns = sh->t0};
    int64_t release = sh->t0;
    int64_t idx = 0;
    sh->brake_t_ns = -1;

    for (;;) {
        tw_sleep_until(release);
        int64_t start = tw_now_ns();

        /* Releases that passed with no execution are misses, not silent resyncs. */
        int skipped = 0;
        int64_t late = start - release;
        if (late >= c->period_ns) {
            skipped = (int)(late / c->period_ns);
            release += (int64_t)skipped * c->period_ns;
            idx += skipped;
        }

        int final = (start - sh->t0) >= c->duration_ns || atomic_load(&sh->stop);
        int was_braking = r.brake;
        robot_advance(&r, c, start);
        robot_decide(&r, c);
        if (r.brake && !was_braking) {
            sh->brake_t_ns = start - sh->t0;
        }
        if (!final) {
            tw_burn_cpu_ns(c->ctrl_work_ns);
        }
        int64_t end = tw_now_ns();

        struct tw_event ev;
        memset(&ev, 0, sizeof ev);
        ev.type = EV_CYCLE;
        ev.t_ns = end - sh->t0;
        ev.u.cyc.idx = idx;
        ev.u.cyc.release = release - sh->t0;
        ev.u.cyc.start = start - sh->t0;
        ev.u.cyc.end = end - sh->t0;
        ev.u.cyc.jitter = start - release;
        ev.u.cyc.lateness = end - (release + c->deadline_ns);
        ev.u.cyc.miss = ev.u.cyc.lateness > 0;
        ev.u.cyc.missed_releases = skipped;
        ev.u.cyc.x = r.x;
        ev.u.cyc.v = r.v;
        ev.u.cyc.brake = r.brake;
        tw_log_push(&sh->log_ctl, &ev);

        if (final) {
            break;
        }
        release += c->period_ns;
        idx++;
    }

    sh->final_x = r.x;
    sh->final_v = r.v;
    sh->final_brake = r.brake;
    /* Where the robot comes to rest, given the last command it received. */
    sh->stop_x = r.brake ? r.x + r.v * r.v / (2.0 * c->brake_mps2) : INFINITY;
    return NULL;
}
