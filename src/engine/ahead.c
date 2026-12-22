/* ahead.c: run-ahead (6.28; docs/api.md section 1.1). After a real update the
 * game's kept memory is saved, the game is stepped on with the same devices
 * held, and the picture is drawn from there; before the next real update all
 * of it is put back. The engine knows nothing of what the memory holds: the
 * game says which it is. What a step ahead does to the engine's own objects is
 * undone where they are (picture.c, sound.c), and what would leave the game
 * (sound, saves, the window) is not done in one at all. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "host.h"

typedef struct {
    uint8_t *p;
    size_t bytes, cap;          /* cap: what saved and guess hold */
    const char *name;
    uint8_t *saved, *guess;
    int has_saved, has_guess;
} Keep;
typedef struct { void (*save)(void), (*restore)(void); int has_saved; } Calls;
typedef struct { uint8_t *p; size_t bytes, at; } Log;

int eng_ahead;                  /* the step ahead that is running, from 1; 0 none */

static uint32_t most, steps;    /* what the game may run ahead; what it does now */
static void (*step)(const nshvc_input *);
static int live;                /* the world is one run ahead: the real one is saved */
static uint32_t done;           /* the steps it is ahead */
static int stop;                /* the running step asked not to be shown */
static double ms;

static Keep *keeps;
static size_t nkeeps, cap_keeps;
static Calls *calls;
static size_t ncalls, cap_calls;
static Log *logs;
static size_t nlogs, cap_logs;
static uint8_t *log_data;
static size_t log_used, cap_log_data;

/* --state, --ahead-check */
static FILE *state_file;
static int checking, guessed;
static nshvc_input guess_input;
static uint64_t compared, differed;

static void *more(void *p, size_t *cap, size_t want, size_t size)
{
    size_t c = *cap ? *cap : 64;
    void *n;
    if (want <= *cap)
        return p;
    while (c < want)
        c *= 2;
    if (!(n = realloc(p, c * size))) {
        fprintf(stderr, "nativeshvc: no memory to run ahead\n");
        exit(70);
    }
    *cap = c;
    return n;
}

void eng_ahead_start(const nshvc_game *g, int asked, const char *state_path, int check)
{
    most = steps = g->run_ahead;
    step = g->ahead ? g->ahead : g->update;
    if (asked >= 0 && (uint32_t)asked < most)
        steps = (uint32_t)asked;
    checking = check && steps;
    if (state_path && !(state_file = fopen(state_path, "wb")))
        fprintf(stderr, "nativeshvc: cannot write %s\n", state_path);
}

int eng_ahead_may(void) { return most != 0; }
uint32_t eng_ahead_done(void) { return done; }
double eng_ahead_ms(void) { return ms; }

/* ---- the game's memory ---- */
static void save(void)
{
    size_t i;
    for (i = 0; i < nkeeps; i++) {
        Keep *k = &keeps[i];
        if (k->cap < k->bytes || !k->saved) {
            free(k->saved);
            free(k->guess);
            k->saved = (uint8_t *)malloc(k->bytes);
            k->guess = checking ? (uint8_t *)malloc(k->bytes) : NULL;
            if (!k->saved || (checking && !k->guess)) {
                fprintf(stderr, "nativeshvc: no memory to run ahead\n");
                exit(70);
            }
            k->cap = k->bytes;
        }
        memcpy(k->saved, k->p, k->bytes);
        k->has_saved = 1;
    }
    for (i = 0; i < ncalls; i++) {
        calls[i].save();
        calls[i].has_saved = 1;
    }
    nlogs = log_used = 0;
}

static void put_back(void)
{
    size_t i;
    for (i = nlogs; i-- > 0;)
        memcpy(logs[i].p, log_data + logs[i].at, logs[i].bytes);
    nlogs = log_used = 0;
    for (i = 0; i < nkeeps; i++)
        if (keeps[i].has_saved) {
            memcpy(keeps[i].p, keeps[i].saved, keeps[i].bytes);
            keeps[i].has_saved = 0;
        }
    eng_picture_undo();
    eng_sound_undo();
    for (i = 0; i < ncalls; i++)
        if (calls[i].has_saved) {
            calls[i].has_saved = 0;
            calls[i].restore();
        }
    live = 0;
    done = 0;
}

void eng_ahead_back(void)
{
    if (live)
        put_back();
}

/* the first step ahead, kept to hold the next real update against */
static void guess(const nshvc_input *in)
{
    size_t i;
    guess_input = *in;
    for (i = 0; i < nkeeps; i++)
        if ((keeps[i].has_guess = keeps[i].has_saved))
            memcpy(keeps[i].guess, keeps[i].p, keeps[i].bytes);
    guessed = 1;
}

static void compare(const nshvc_input *in, uint64_t update)
{
    size_t i, at;
    int differs = 0;
    guessed = 0;
    if (memcmp(in, &guess_input, sizeof *in))
        return;                 /* the devices changed: the step ahead could not have known */
    compared++;
    for (i = 0; i < nkeeps; i++) {
        const Keep *k = &keeps[i];
        if (!k->has_guess || !memcmp(k->guess, k->p, k->bytes))
            continue;
        for (at = 0; k->guess[at] == k->p[at]; at++)
            ;
        if (differed < 20)
            fprintf(stderr, "nativeshvc: --ahead-check: update %llu: %s, byte %zu of %zu: %02x, and %02x when run ahead\n",
                    (unsigned long long)update, k->name, at, k->bytes, k->p[at], k->guess[at]);
        differs = 1;
    }
    differed += (uint64_t)differs;
}

void eng_ahead_updated(const nshvc_input *in, uint64_t update)
{
    if (guessed)
        compare(in, update);
    if (state_file) {
        uint64_t h = 0xcbf29ce484222325ull;
        size_t i, b;
        for (i = 0; i < nkeeps; i++)
            for (b = 0; b < keeps[i].bytes; b++)
                h = (h ^ keeps[i].p[b]) * 0x100000001b3ull;
        fprintf(state_file, "%llu %016llx\n", (unsigned long long)update, (unsigned long long)h);
    }
}

void eng_ahead_run(const nshvc_input *real)
{
    nshvc_input in = *real;
    uint64_t t;
    uint32_t i;
    ms = 0;
    if (!steps)
        return;
    t = host_ticks_ns();
    /* the devices as held: nothing newly pressed, let go, moved or turned */
    memset(in.keys_pressed, 0, sizeof in.keys_pressed);
    memset(in.keys_released, 0, sizeof in.keys_released);
    in.pointer.dx = in.pointer.dy = in.pointer.wheel_x = in.pointer.wheel_y = 0;
    for (i = 0; i < sizeof in.controller / sizeof in.controller[0]; i++)
        in.controller[i].pressed = in.controller[i].released = 0;
    save();
    live = 1;
    stop = 0;
    for (i = 0; i < steps && !stop; i++) {
        nshvc_input each = in;
        eng_ahead = (int)i + 1;
        step(&each);
        eng_ahead = 0;
        done = i + 1;
        if (checking && !i && !stop)
            guess(&in);
    }
    if (stop)
        put_back();
    ms = (double)(host_ticks_ns() - t) / 1e6;
}

int eng_ahead_end(void)
{
    if (state_file)
        fclose(state_file);
    state_file = NULL;
    if (!checking)
        return 0;
    fprintf(stderr, "nativeshvc: --ahead-check: %llu updates compared, %llu differ\n", (unsigned long long)compared,
            (unsigned long long)differed);
    return differed != 0;
}

/* ---- calls ---- */
/* the game thread, or any before nshvc_run (a static's own constructor), outside a step ahead */
static int may_keep(const char *call)
{
    if (eng_role && !eng_on(call, ENG_GAME))
        return 0;
    if (eng_ahead) {
        eng_report(call, "called in a step ahead");
        return 0;
    }
    return 1;
}

void nshvc_ahead_keep(void *p, size_t bytes, const char *name)
{
    static const char call[] = "nshvc_ahead_keep";
    size_t i;
    if (!may_keep(call))
        return;
    if (!p) {
        eng_report(call, "no memory given");
        return;
    }
    for (i = 0; i < nkeeps && keeps[i].p != p; i++)
        ;
    if (!bytes) {
        if (i < nkeeps) {
            free(keeps[i].saved);
            free(keeps[i].guess);
            memmove(&keeps[i], &keeps[i + 1], (--nkeeps - i) * sizeof *keeps);
        }
        return;
    }
    if (i == nkeeps) {
        keeps = (Keep *)more(keeps, &cap_keeps, nkeeps + 1, sizeof *keeps);
        memset(&keeps[nkeeps++], 0, sizeof *keeps);
        keeps[i].p = (uint8_t *)p;
    } else if (keeps[i].bytes != bytes) {
        keeps[i].has_saved = keeps[i].has_guess = 0;
    }
    keeps[i].bytes = bytes;
    keeps[i].name = name ? name : "kept memory";
}

void nshvc_ahead_keep_calls(void (*save_fn)(void), void (*restore_fn)(void))
{
    static const char call[] = "nshvc_ahead_keep_calls";
    if (!may_keep(call))
        return;
    if (!save_fn || !restore_fn) {
        eng_report(call, "both calls are needed");
        return;
    }
    calls = (Calls *)more(calls, &cap_calls, ncalls + 1, sizeof *calls);
    calls[ncalls].save = save_fn;
    calls[ncalls].restore = restore_fn;
    calls[ncalls++].has_saved = 0;
}

void nshvc_ahead_log(void *p, size_t bytes)
{
    if (!eng_on("nshvc_ahead_log", ENG_GAME) || !eng_ahead || !p || !bytes)
        return;
    logs = (Log *)more(logs, &cap_logs, nlogs + 1, sizeof *logs);
    log_data = (uint8_t *)more(log_data, &cap_log_data, log_used + bytes, 1);
    logs[nlogs].p = (uint8_t *)p;
    logs[nlogs].bytes = bytes;
    logs[nlogs++].at = log_used;
    memcpy(log_data + log_used, p, bytes);
    log_used += bytes;
}

void nshvc_ahead_set(uint32_t n)
{
    static const char call[] = "nshvc_ahead_set";
    if (!eng_on(call, ENG_GAME) || eng_ahead)
        return;
    if (n > most) {
        eng_report(call, "%u steps: nshvc_game.run_ahead is %u", n, most);
        n = most;
    }
    steps = n;
}

uint32_t nshvc_ahead(void) { return eng_on("nshvc_ahead", ENG_GAME | ENG_JOB) ? (uint32_t)eng_ahead : 0; }

int nshvc_ahead_stop(void)
{
    if (!eng_on("nshvc_ahead_stop", ENG_GAME) || !eng_ahead)
        return 0;
    stop = 1;
    return 1;
}
