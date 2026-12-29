/* picture_shader.c: the picture shaders the engine has, which one the game shows its picture through, and what they all go
 * by: the game's time, and the display's rate. */
#include <math.h>
#include <stdatomic.h>

#include "engine.h"
#include "picture_shader.h"

/* in nshvc_picture_shader's order. NULL is the plain window */
static const eng_picture_shader *const shaders[] = {
    [NSHVC_SHADER_NONE] = NULL,
    [NSHVC_SHADER_CATHODE] = &eng_cathode,
};
_Static_assert(sizeof shaders / sizeof *shaders == NSHVC_SHADERS, "a picture shader for each nshvc_picture_shader");

static const eng_picture_shader *chosen, *showed;      /* the game's; and the one the last picture was shown through */
static eng_time now;

const eng_picture_shader *eng_shader_now(void) { return chosen; }
int eng_shader_smooths(void) { return chosen && chosen->smooths; }
const eng_time *eng_shader_time(void) { return &now; }

void eng_shader_shown(const eng_picture_shader *d)
{
    if (showed && showed != d)
        showed->stop();
    showed = d;
}

void eng_shader_start(unsigned hz)
{
    int k;
    chosen = showed = NULL;
    now.update = 0;
    now.at = 0;
    now.hz = hz ? hz : 60;
    for (k = 0; k < NSHVC_SHADERS; k++)
        if (shaders[k])
            shaders[k]->start();
}

void eng_shader_at(uint64_t update, float between)
{
    now.update = update;
    now.at = ((double)update + (double)between) / now.hz;
}

static int known(nshvc_picture_shader d) { return (int)d >= 0 && (int)d < NSHVC_SHADERS; }

void nshvc_picture_shader_set(nshvc_picture_shader shader)
{
    if (!eng_on("nshvc_picture_shader_set", ENG_GAME) || eng_ahead)
        return;
    if (!known(shader)) {
        eng_report("nshvc_picture_shader_set", "unknown picture shader %d", (int)shader);
        return;
    }
    chosen = shaders[shader];
}

void nshvc_display_filter(nshvc_filter filter) { nshvc_picture_shader_set(filter); }

const char *nshvc_picture_shader_name(nshvc_picture_shader shader)
{
    return !known(shader) ? NULL : shaders[shader] ? shaders[shader]->name : "None";
}

/* ---- the display's rate ---- */
#define PACE 32                 /* the refreshes it is taken from */
static _Atomic uint64_t pace_ns;        /* one refresh of the display, from how the pictures are taken; 0 not known, or not steady */
static _Atomic unsigned pace_missed;    /* refreshes that showed the picture before again */
uint64_t eng_display_refresh_ns(void) { return atomic_load(&pace_ns); }
unsigned eng_display_missed(void) { return atomic_load(&pace_missed); }

/* The render thread. The rate is the middle one of the last PACE intervals, if their mean agrees: pictures handed on in bursts,
   or a machine that keeps up only now and then, give none. */
void eng_display_paced(uint64_t ns, int paced)
{
    static uint64_t ring[PACE], last;
    static double due;
    static unsigned n, late;
    uint64_t sorted[PACE], sum = 0, middle;
    unsigned i, k;
    uint64_t gap = ns - last;
    last = ns;
    if (!paced || gap > 250000000u) {
        n = late = 0;
        atomic_store(&pace_ns, 0);
        return;
    }
    ring[n++ % PACE] = gap;
    if (n < PACE)
        return;
    if (n == PACE)
        due = (double)ns;
    for (i = 0; i < PACE; i++) {
        uint64_t v = ring[i];
        sum += v;
        for (k = i; k && sorted[k - 1] > v; k--)
            sorted[k] = sorted[k - 1];
        sorted[k] = v;
    }
    middle = (sorted[PACE / 2 - 1] + sorted[PACE / 2]) / 2;
    if (!middle || fabs((double)sum / PACE / (double)middle - 1.0) > 0.2) {
        atomic_store(&pace_ns, 0);
        due = (double)ns;
        return;
    }
    atomic_store(&pace_ns, middle);
    /* one late by most of a refresh, and the next as late: a refresh went by with nothing new (one alone is the thread woken late) */
    due += (double)middle;
    {
        double behind = ((double)ns - due) / (double)middle;
        late = behind > 0.6 ? late + 1 : 0;
        if (late >= 2) {
            atomic_fetch_add(&pace_missed, (unsigned)(behind + 0.4));
            due = (double)ns;
            late = 0;
        } else if (behind < -0.6) {
            due = (double)ns;
        } else if (!late) {
            due += 0.05 * behind * (double)middle;
        }
    }
}
