/* rr_scan.h: a window's pass that the display runs again at every refresh (rr_pass.refreshes), whatever the game does: a television's
 * beam. The backends' own.
 *
 * The beam is on a thread of its own. It waits for each refresh, draws nothing but that pass, from the newest picture that is
 * finished, and shows it. The render thread draws the pictures that it reads, in the time that is left. A picture that is not
 * finished when a crossing starts leaves the one before for that whole crossing: what moves is a moment late, and the light is
 * what it always is. So the light never waits for a game, or for a picture.
 *
 * Two pictures are being shown at most (what is left of the last one, and this one), and two drawn, so a pass has RR_KEEPS sets of
 * the targets it reads, taken in turn (rr_pass.keep), and none is drawn into while it is shown (rr_scan_room).
 *
 * The beam's place is counted in refreshes shown, not read off a clock. Should the system miss one after all, a clock would leave a part
 * of the screen unlit for the whole crossing; counted, all of it is lit, and a moment later.
 *
 * When the beam ends (the shader is off, the display slower, the window gone), its last refresh has all of a crossing's light at once:
 * what stays on the screen until the next picture is whole.
 *
 * A backend gives a picture's number of its own (`mark`), and says whether the GPU has finished it. The refreshes are numbered too
 * (rr_scan_shown), so that it can wait until the GPU has finished the last one that read a set of targets. */
#ifndef RR_SCAN_H
#define RR_SCAN_H

#include "host.h"
#include "rr.h"
#include "rr_window.h"

#include <math.h>
#include <string.h>

#define RR_SCAN_CREEPS 960.0        /* crossings in which the beam's start moves on by one refresh, so that no row of a liquid crystal
                                       screen is always lit on the same one of two refreshes, which can leave a ghost of the picture on it */
#define RR_SCAN_CMDS 2              /* the most draws such a pass has */
#define RR_SCAN_WAIT_NS 250000000ull        /* a crossing not begun in this long is not waited for: nothing shows them */

typedef struct {
    enum { RR_KEEP_FREE, RR_KEEP_DRAWN, RR_KEEP_SHOWN } state;
    uint64_t no, mark, last;        /* in the order they were drawn; the backend's; the last refresh that reads it */
    int refreshes, count;
    float from_hz;
    rr_cmd cmds[RR_SCAN_CMDS];
    rr_uniform uniforms[RR_SCAN_CMDS];      /* without what the backend adds (rr_scan_uniform) */
    float clear[4], aspect;
    rr_glow glow;
    uint64_t update;                /* rr_frame's */
    float between;
} rr_scan_picture;

static struct {
    host_mutex *lock;
    host_cond *moved;               /* a crossing began, or the thread is to end */
    host_thread *thread;
    int run, now, was;              /* now, was: the picture this crossing draws and the one before it (rr_pass.keep); -1 none yet */
    uint64_t crossings, seen, drawn, shown;         /* begun; as many as the render thread has waited for; pictures given; refreshes */
    int over;                       /* the last refresh is being drawn */
    double end, step;               /* the refresh being drawn's end, in crossings from this one's start, and how long it is */
    int refreshes;                  /* that `step` is for */
    rr_scan_picture keep[RR_KEEPS];
} rr_scan = { .now = -1, .was = -1 };

/* the frame's pass that is run at every refresh; NULL none */
static inline const rr_pass *rr_scan_pass(const rr_frame *f)
{
    size_t p;
    for (p = f->npasses; p-- > 0;)
        if (f->passes[p].target == RR_TARGET_WINDOW && f->passes[p].refreshes > 1 && f->passes[p].count && f->passes[p].count <= RR_SCAN_CMDS)
            return &f->passes[p];
    return NULL;
}

static inline int rr_scan_on(void) { return rr_scan.thread != NULL; }

/* the render thread: ends the beam's thread; the backend's window is its own again */
static inline void rr_scan_stop(void)
{
    int k;
    if (!rr_scan.thread)
        return;
    host_mutex_lock(rr_scan.lock);
    rr_scan.run = 0;
    host_cond_broadcast(rr_scan.moved);
    host_mutex_unlock(rr_scan.lock);
    host_thread_join(rr_scan.thread);
    rr_scan.thread = NULL;
    rr_scan.now = rr_scan.was = -1;
    rr_scan.refreshes = rr_scan.over = 0;
    for (k = 0; k < RR_KEEPS; k++)
        rr_scan.keep[k].state = RR_KEEP_FREE;
}

/* and nothing of it is left: the backend closes */
static inline void rr_scan_close(void)
{
    rr_scan_stop();
    memset(rr_scan.keep, 0, sizeof rr_scan.keep);
    rr_scan.crossings = rr_scan.seen = rr_scan.drawn = rr_scan.shown = 0;
}

/* the render thread, before it draws into a pass's targets: they are free, neither shown nor waiting to be, once the GPU has finished
   the refresh whose number this gives */
static inline uint64_t rr_scan_room(int keep)
{
    if (!rr_scan.thread)
        return rr_scan.keep[keep].last;
    host_mutex_lock(rr_scan.lock);
    while (rr_scan.keep[keep].state != RR_KEEP_FREE)
        host_cond_wait(rr_scan.moved, rr_scan.lock, HOST_WAIT_FOREVER);
    host_mutex_unlock(rr_scan.lock);
    return rr_scan.keep[keep].last;
}

/* the render thread: the picture drawn, or being drawn on the GPU; `thread` shows it, started with the first */
static inline void rr_scan_give(const rr_frame *f, const rr_pass *ps, float aspect, rr_glow glow, uint64_t mark, void (*thread)(void *))
{
    rr_scan_picture *k;
    size_t i;
    if (!rr_scan.lock) {
        rr_scan.lock = host_mutex_new();
        rr_scan.moved = host_cond_new();
    }
    host_mutex_lock(rr_scan.lock);
    k = &rr_scan.keep[ps->keep];
    k->state = RR_KEEP_DRAWN;
    k->no = ++rr_scan.drawn;
    k->mark = mark;
    k->refreshes = ps->refreshes;
    k->from_hz = ps->from_hz;
    k->count = (int)ps->count;
    for (i = 0; i < ps->count; i++) {
        k->cmds[i] = f->cmds[ps->first + i];
        k->uniforms[i] = f->uniforms[k->cmds[i].uniform];
    }
    memcpy(k->clear, ps->clear, sizeof k->clear);
    k->aspect = aspect;
    k->glow = glow;
    k->update = f->update;
    k->between = f->between;
    host_mutex_unlock(rr_scan.lock);
    if (!rr_scan.thread) {
        rr_scan.run = 1;
        rr_scan.seen = rr_scan.crossings;
        rr_scan.thread = host_thread_start(thread, NULL, "beam");
    }
}

/* the render thread: until the next crossing begins, so that a picture is asked for once for each; the refreshes it takes, 0 if none came */
static inline int rr_scan_wait(int refreshes)
{
    const uint64_t until = host_ticks_ns() + RR_SCAN_WAIT_NS;
    uint64_t t;
    int came;
    host_mutex_lock(rr_scan.lock);
    while (rr_scan.crossings == rr_scan.seen && (t = host_ticks_ns()) < until)
        host_cond_wait(rr_scan.moved, rr_scan.lock, until - t);
    came = rr_scan.crossings != rr_scan.seen;
    rr_scan.seen = rr_scan.crossings;
    host_mutex_unlock(rr_scan.lock);
    return came ? refreshes : 0;
}

/* the beam's thread, when it hands on a refresh drawn from these: its number, from 1 */
static inline uint64_t rr_scan_shown(rr_scan_picture *now, rr_scan_picture *was)
{
    return now->last = was->last = ++rr_scan.shown;
}

/* The beam's thread, once for each refresh: what it draws, and the part of the crossing it lasts, from..till. The pictures are left as
   they are until the next call. 0: the thread is to end; -1: there is no picture yet. finished: whether the GPU is past a mark */
static inline int rr_scan_next(int (*finished)(uint64_t mark), rr_scan_picture **now, rr_scan_picture **was, float *from, float *till)
{
    int k, best = -1, end, begins;
    host_mutex_lock(rr_scan.lock);
    if (!rr_scan.run && (rr_scan.over || rr_scan.now < 0)) {
        host_mutex_unlock(rr_scan.lock);
        return 0;
    }
    rr_scan.end += rr_scan.step;
    begins = rr_scan.now < 0 || rr_scan.end > 1.0 + 1e-6;
    end = rr_scan.over = !rr_scan.run && begins;         /* the crossing it is in is finished first */
    if (begins) {
        for (k = 0; k < RR_KEEPS; k++)
            if (rr_scan.keep[k].state == RR_KEEP_DRAWN && (best < 0 || rr_scan.keep[k].no > rr_scan.keep[best].no) && finished(rr_scan.keep[k].mark))
                best = k;
        for (k = 0; best >= 0 && k < RR_KEEPS; k++)         /* an older one is past its time */
            if (rr_scan.keep[k].state == RR_KEEP_DRAWN && rr_scan.keep[k].no < rr_scan.keep[best].no)
                rr_scan.keep[k].state = RR_KEEP_FREE;
        if (rr_scan.was >= 0 && rr_scan.was != rr_scan.now)
            rr_scan.keep[rr_scan.was].state = RR_KEEP_FREE;
        rr_scan.was = rr_scan.now;
        if (best >= 0) {
            rr_scan.now = best;
            rr_scan.keep[best].state = RR_KEEP_SHOWN;
            if (rr_scan.was < 0)
                rr_scan.was = best;         /* with none before it, as if it had been there already */
        }
        if (rr_scan.now >= 0) {
            const int over = rr_scan.keep[rr_scan.now].refreshes;
            if (over != rr_scan.refreshes) {
                rr_scan.refreshes = over;
                rr_scan.step = rr_scan.end = 1.0 / ((double)over * (1.0 + 1.0 / ((double)over * RR_SCAN_CREEPS)));
            } else {
                rr_scan.end -= floor(rr_scan.end - 1e-6);
            }
        }
        rr_scan.crossings++;
        host_cond_broadcast(rr_scan.moved);
    }
    if (rr_scan.now >= 0) {
        *now = &rr_scan.keep[rr_scan.now];
        *was = &rr_scan.keep[rr_scan.was];
    }
    *from = (float)(rr_scan.end - rr_scan.step);
    *till = (float)rr_scan.end;
    if (end || (rr_scan.now >= 0 && host_display_rate() < rr_scan.keep[rr_scan.now].from_hz)) {
        /* the last, or the display is slower as of now: all of a crossing's light at once, as bright and steady, until a picture comes
           without a beam */
        *from = 0.0f;
        *till = 1.0f;
    }
    host_mutex_unlock(rr_scan.lock);
    return rr_scan.now >= 0 ? 1 : -1;
}

/* a draw of such a pass where the backend runs it once after all, as any other (it can have no thread for it): all of a crossing's
   light, steady */
static inline void rr_scan_still(rr_uniform *u, const rr_pass *ps)
{
    if (ps->refreshes > 1) {
        u->f[5][0] = 0.0f;
        u->f[5][1] = 1.0f;
    }
}

/* a refresh's time, for a thread that no display paces */
static inline uint32_t rr_scan_rest_ms(void) { return (uint32_t)(1000.0 / RR_SCAN_FROM_HZ); }

/* a draw's block for this refresh, in a window of ow x oh; code: the orientation's (rr.h f[0]) */
static inline rr_uniform rr_scan_uniform(const rr_scan_picture *now, const rr_scan_picture *was, int draw, int ow, int oh, int code, float from, float till)
{
    rr_uniform u = now->uniforms[draw];
    u.f[0][0] = (float)ow;
    u.f[0][1] = (float)oh;
    u.f[0][2] = 1.0f;
    u.f[0][3] = (float)code;
    u.f[3][1] = (float)(now - rr_scan.keep);
    u.f[3][2] = (float)(was - rr_scan.keep);
    u.f[5][0] = from;
    u.f[5][1] = till;
    rr_place(&u, &now->cmds[draw], now->aspect, ow, oh, code, now->glow);
    return u;
}

#endif
