/* loop.c: the engine's loop and its threads.
 *
 * The system thread (the process's main) owns the window and its events. The
 * game thread calls the game: update at its fixed rate in real time, as many
 * as are due, and draw once for each picture the render thread asks for. The
 * render thread never holds up the game: when it has not asked for a picture,
 * the game thread waits only for the next update's time.
 *
 * Two pictures are in flight (6.23): the render thread asks for the next
 * picture as soon as it takes one, so the game updates and draws picture N+1
 * while N is recorded and on the GPU, and the backends keep two frames' worth
 * of what they write (rr.h). The game is never more than one picture ahead:
 * a picture is drawn at most one picture longer before it is shown.
 *
 * Game state depends on the update count and the input alone. A machine too
 * slow for the update rate catches up on at most MAX_BACKLOG_NS of real time;
 * older time is dropped, so it runs slower instead of falling further behind.
 *
 * A game may be run ahead (6.28, ahead.c): once the updates due have run, it is
 * stepped on for the picture, and put back before its next update.
 *
 * Headless, real time is not used at all: one update, then one draw, the
 * next update while that picture is drawn; every picture drawn and shot in
 * order, so the shots are the same however the two threads run.
 */
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "host.h"
#include "inspect.h"
#include "pace.h"
#include "picture.h"
#include "rr.h"

#define MAX_BACKLOG_NS 250000000ull
#define NS_PER_S 1000000000ull

static nshvc_game game;
static int headless;
static uint64_t max_updates = UINT64_MAX;
static const char *sound_path, *heard_path, *input_path, *inspect_path, *shots_dir, *state_path;
static int ahead_asked = -1, ahead_check, real_time;
static const char *net_lag;

/* the game thread's own */
static uint64_t updates;
static uint64_t started_ns;
static int paused;
static uint64_t paused_at, paused_total;
static int returned;          /* the next update is the first after the background */

/* the threads' handshake, all under hs_lock */
static host_mutex *hs_lock;
static host_cond *game_wake, *render_wake;
static int hs_want, hs_ready, hs_quit;
static int hs_busy;          /* the render thread is using the renderer: drawing a picture, or letting go of a window */
static int hs_reading;       /* the game thread is reading the last picture from the renderer */
static int hs_window;        /* the window went, came or changed since the render thread last looked */
static int hs_inited;        /* the game's init has returned */
static int hs_shown;         /* the system thread has shown the window, after init */
static int hs_gone;          /* the render thread has ended: no picture sent is drawn after */
static uint64_t hs_updates;  /* the game's updates so far */
static int hs_paced;         /* the refreshes of the display that paced the last picture shown each is on it for; 0: none did */
static rr_frame *hs_packet;

static atomic_int quit_asked;
static atomic_int full_screen_asked = -1;
static atomic_int away;      /* the app is in the background (HOST_EV_AWAY) */
static int away_holds;       /* nshvc_background_hold; the game thread's own */

static void ask_quit(void)
{
    atomic_store(&quit_asked, 1);
    host_mutex_lock(hs_lock);
    hs_quit = 1;
    host_cond_broadcast(game_wake);
    host_cond_broadcast(render_wake);
    host_mutex_unlock(hs_lock);
}

/* ---- calls for the game ---- */

/* the world's own count: past the real one by the steps it is ahead */
uint64_t nshvc_updates(void) { return eng_on("nshvc_updates", ENG_GAME) ? updates + eng_ahead_done() : 0; }

double nshvc_seconds(void)
{
    if (!eng_on("nshvc_seconds", ENG_GAME))
        return 0;
    return (double)(host_ticks_ns() - started_ns) / (double)NS_PER_S;
}

void nshvc_quit(void)
{
    if (eng_on("nshvc_quit", ENG_GAME) && !eng_ahead)
        atomic_store(&quit_asked, 1);
}

void nshvc_pause(int on)
{
    if (!eng_on("nshvc_pause", ENG_GAME) || eng_ahead)
        return;
    on = on != 0;
    if (on == paused)
        return;
    if (on)
        paused_at = host_ticks_ns();
    else
        paused_total += host_ticks_ns() - paused_at;
    paused = on;
}

void nshvc_background_hold(int on)
{
    if (eng_on("nshvc_background_hold", ENG_GAME) && !eng_ahead)
        away_holds = on != 0;
}

nshvc_display nshvc_display_info(void)
{
    nshvc_display d;
    float l = 0, t = 0, r = 0, b = 0, pw = 0, ph = 0;
    memset(&d, 0, sizeof d);
    if (!eng_on("nshvc_display_info", ENG_GAME))
        return d;
    host_window_sizes(&d.width, &d.height, &pw, &ph);   /* from the same resize */
    host_safe_area(&l, &t, &r, &b);
    if (pw > 0 && ph > 0) {
        d.safe_left = l * (float)d.width / pw;
        d.safe_right = r * (float)d.width / pw;
        d.safe_top = t * (float)d.height / ph;
        d.safe_bottom = b * (float)d.height / ph;
    }
    d.scale = host_display_scale();
    if (!(d.scale > 0))
        d.scale = 1;
    d.keyboard = host_keyboard_attached() != 0;
    d.full_screen_switch = host_full_screen_switch() != 0;
    {
        int asked = atomic_load(&full_screen_asked);
        d.full_screen = (uint8_t)(asked >= 0 ? asked : host_window_full_screen() != 0);
    }
    return d;
}

/* the game asks; the system thread, which owns the window, switches it
   (full_screen_asked: -1 nothing asked, else on, kept until switched) */
void nshvc_full_screen(int on)
{
    if (eng_on("nshvc_full_screen", ENG_GAME) && !eng_ahead && host_full_screen_switch())
        atomic_store(&full_screen_asked, on != 0);
}

void nshvc_text_input(int on)
{
    if (eng_on("nshvc_text_input", ENG_GAME) && !eng_ahead)
        host_text_input(on);
}

void nshvc_knock(float strength)
{
    if (eng_on("nshvc_knock", ENG_GAME) && !eng_ahead && !headless && strength > 0)
        host_knock(strength < 1 ? strength : 1);
}

/* ---- the render thread ---- */

/* the picture drawn and shown; with no display to pace it, a real-time run
   takes one a millisecond */
static double render_ms;
static uint64_t shots;

static void write_shot(void)
{
    static uint32_t *px;
    static size_t cap;
    char path[1200];
    FILE *f;
    int w = 0, h = 0, x, y;
    if (!rr_read(NULL, &w, &h) || !w || !h)
        return;
    if ((size_t)w * h > cap) {
        free(px);
        cap = (size_t)w * h;
        if (!(px = (uint32_t *)malloc(cap * 4)))
            exit(70);
    }
    rr_read(px, &w, &h);
    snprintf(path, sizeof path, "%s/%06llu.ppm", shots_dir, (unsigned long long)shots++);
    if (!(f = fopen(path, "wb"))) {
        fprintf(stderr, "nativeshvc: cannot write %s\n", path);
        return;
    }
    fprintf(f, "P6\n%d %d\n255\n", w, h);
    for (y = 0; y < h; y++)
        for (x = 0; x < w; x++) {
            uint32_t c = px[(size_t)y * w + x];
            putc((int)(c >> 16 & 255), f);
            putc((int)(c >> 8 & 255), f);
            putc((int)(c & 255), f);
        }
    fclose(f);
}

/* the picture drawn and shown; what rr_draw gives */
static int show(rr_frame *p)
{
    uint64_t t = host_ticks_ns();
    int paced = rr_draw(p);
    uint64_t handed = host_ticks_ns();
    host_mutex_lock(hs_lock);
    render_ms = (double)(handed - t) / 1e6;
    host_mutex_unlock(hs_lock);
    if (shots_dir)
        write_shot();
    return paced;
}

/* the host's word that the window went, came or changed (any thread) */
static void window_changed(void)
{
    host_mutex_lock(hs_lock);
    hs_window = 1;
    host_cond_broadcast(render_wake);
    host_mutex_unlock(hs_lock);
}

static void render_thread(void *arg)
{
    (void)arg;
    eng_role = ENG_RENDER;
    host_thread_interactive();
    host_mutex_lock(hs_lock);
    /* the first picture asked for; each later one as the one before it is taken */
    hs_want = 1;
    host_cond_broadcast(game_wake);
    host_mutex_unlock(hs_lock);
    for (;;) {
        rr_frame *p;
        uint64_t drawn, began;
        int paced, tried;
        host_mutex_lock(hs_lock);
        for (;;) {
            /* the renderer is the game thread's while it reads the picture: a
               picture to draw, a window change and the end all wait for that */
            while (hs_reading || (!hs_ready && !hs_quit && !hs_window))
                host_cond_wait(render_wake, hs_lock, HOST_WAIT_FOREVER);
            if (hs_ready || hs_quit)
                break;
            /* the window went or came while waiting for it (during the game's
               init, say): anything kept on one that went let go now, the
               picture still asked for; a read waits meanwhile */
            hs_window = 0;
            hs_busy = 1;
            host_mutex_unlock(hs_lock);
            rr_window();
            host_mutex_lock(hs_lock);
            hs_busy = 0;
            host_cond_broadcast(game_wake);
        }
        if (!hs_ready) {
            hs_gone = 1;
            host_cond_broadcast(game_wake);
            host_mutex_unlock(hs_lock);
            return;
        }
        hs_ready = 0;
        hs_busy = 1;
        p = hs_packet;
        drawn = p->update;
        tried = p->try_w;
        /* the next picture asked for now (6.23): the game updates and draws it while this one is drawn and on the GPU */
        hs_want = 1;
        host_cond_broadcast(game_wake);
        host_mutex_unlock(hs_lock);
        began = host_ticks_ns();
        paced = show(p);
        host_mutex_lock(hs_lock);
        hs_busy = 0;
        hs_paced = paced;
        host_cond_broadcast(game_wake);
        /* nothing showed it and nothing paced it (no window, one minimised, a
           host that shows nothing): the next picture (drawn already, as it was
           asked for when this one was taken) taken once the game has moved on,
           the window has changed, or a game update's time has passed since
           this one began, so pictures go on while paused at the game's own
           rate, never faster */
        if (!paced && !headless && !tried) {
            uint64_t until = began + NS_PER_S / game.update_hz, now;   /* at least 1 ns: nshvc_run takes no faster rate */
            while (hs_updates == drawn && !hs_window && !hs_quit && (now = host_ticks_ns()) < until)
                host_cond_wait(render_wake, hs_lock, until - now);
        }
        host_mutex_unlock(hs_lock);
    }
}

/* ---- the game thread ---- */

static double last_update_ms, last_draw_ms, last_engine_ms;

/* the game's own zones, a frame's worth */
static struct { const char *name; uint64_t ns; } zones[NSHVC_PROFILE_ZONES];
static uint32_t nzones;
static struct { uint32_t zone; uint64_t at; } zone_stack[16];
static uint32_t zone_depth;

static void zone_clear(void)
{
    nzones = 0;
    zone_depth = 0;
}

void nshvc_profile_begin(const char *zone)
{
    uint32_t i;
    if (!eng_on("nshvc_profile_begin", ENG_GAME) || !zone)
        return;
    for (i = 0; i < nzones; i++)
        if (zones[i].name == zone)
            break;
    if (i == nzones) {
        if (nzones == NSHVC_PROFILE_ZONES)
            return;
        zones[i].name = zone;
        zones[i].ns = 0;
        nzones++;
    }
    if (zone_depth < 16) {
        zone_stack[zone_depth].zone = i;
        zone_stack[zone_depth].at = host_ticks_ns();
    }
    zone_depth++;
}

void nshvc_profile_end(void)
{
    if (!eng_on("nshvc_profile_end", ENG_GAME) || !zone_depth)
        return;
    zone_depth--;
    if (zone_depth < 16)
        zones[zone_stack[zone_depth].zone].ns += host_ticks_ns() - zone_stack[zone_depth].at;
}

nshvc_profile nshvc_profile_frame(void)
{
    nshvc_profile r;
    uint32_t i;
    memset(&r, 0, sizeof r);
    if (!eng_on("nshvc_profile_frame", ENG_GAME))
        return r;
    r.update_ms = last_update_ms;
    r.draw_ms = last_draw_ms;
    r.engine_ms = last_engine_ms;
    r.ahead_ms = eng_ahead_ms();
    host_mutex_lock(hs_lock);
    r.render_ms = render_ms;
    host_mutex_unlock(hs_lock);
    r.audio_ms = eng_sound_cost_ms();
    r.zone_count = nzones;
    for (i = 0; i < nzones; i++) {
        r.zones[i].name = zones[i].name;
        r.zones[i].ms = (double)zones[i].ns / 1e6;
    }
    return r;
}

const uint32_t *nshvc_picture_read(int *width, int *height)
{
    static uint32_t *px;
    static size_t cap;
    int w = 0, h = 0;
    if (!eng_on("nshvc_picture_read", ENG_GAME))
        return NULL;
    /* the last picture this thread sent, finished: once the render thread has
       drawn every picture sent (6.23: one may wait to be taken while another
       is drawn) and is done with the renderer (a picture, or a window let
       go), which it always is in time, the run ending or not. While this
       thread reads (hs_reading) the render thread touches the renderer for
       nothing, so the two never use it at once (from update, draw or
       shutdown alike) */
    host_mutex_lock(hs_lock);
    while (hs_busy || (hs_ready && !hs_gone))
        host_cond_wait(game_wake, hs_lock, HOST_WAIT_FOREVER);
    hs_reading = 1;
    host_mutex_unlock(hs_lock);
    if (rr_read(NULL, &w, &h) && w && h) {
        if ((size_t)w * h > cap) {
            free(px);
            cap = (size_t)w * h;
            if (!(px = (uint32_t *)malloc(cap * 4)))
                exit(70);
        }
        if (!rr_read(px, &w, &h))
            w = h = 0;
    } else {
        w = h = 0;
    }
    host_mutex_lock(hs_lock);
    hs_reading = 0;
    host_cond_broadcast(render_wake);
    host_mutex_unlock(hs_lock);
    if (!w || !h)
        return NULL;
    if (width)
        *width = w;
    if (height)
        *height = h;
    return px;
}


static nshvc_input in;          /* the last real update's */

static void one_update(void)
{
    uint64_t t;
    eng_ahead_back();
    eng_input_sample(&in, updates, headless);
    if (returned)
        in.returned = 1;
    returned = 0;
    t = host_ticks_ns();
    game.update(&in);
    last_update_ms = (double)(host_ticks_ns() - t) / 1e6;
    eng_ahead_updated(&in, updates);
    updates++;
}

/* the world run ahead for the picture, once the updates due have run: not while paused, and not past the end */
static void run_ahead(void)
{
    if (!paused && !atomic_load(&quit_asked))
        eng_ahead_run(&in);
}

static void one_draw(float between)
{
    rr_frame *p;
    uint64_t t0, t1;
    eng_picture_begin();
    zone_clear();
    t0 = host_ticks_ns();
    game.draw(between);
    t1 = host_ticks_ns();
    eng_shader_at(updates, between);
    p = eng_picture_end();
    last_draw_ms = (double)(t1 - t0) / 1e6;
    last_engine_ms = (double)(host_ticks_ns() - t1) / 1e6;
    p->update = updates;
    p->between = between;
    p->try_w = 0;
    host_mutex_lock(hs_lock);
    hs_packet = p;
    hs_ready = 1;
    host_cond_broadcast(render_wake);
    host_mutex_unlock(hs_lock);
}

static int ended(void) { return atomic_load(&quit_asked) || updates >= max_updates; }

/* until the render thread has asked for the next picture (taking the last); 0 if the run ended */
static int wait_for_render(void)
{
    int ok;
    host_mutex_lock(hs_lock);
    while (!hs_want && !hs_quit)
        host_cond_wait(game_wake, hs_lock, HOST_WAIT_FOREVER);
    ok = hs_want;
    hs_want = 0;
    host_mutex_unlock(hs_lock);
    return ok;
}

static void run_headless(void)
{
    uint64_t began = host_ticks_ns();
    const char *e = getenv("RR_DRAWS");     /* a test's: so many pictures to an update, as a faster display asks for */
    int draws = e ? atoi(e) : 1, k;
    while (!ended() && wait_for_render()) {
        if (real_time) {
            uint64_t due = began + updates * NS_PER_S / game.update_hz, now = host_ticks_ns();
            if (now > due + MAX_BACKLOG_NS)
                began += now - due;
            else if (now < due)
                host_sleep_ms((uint32_t)((due - now + 999999) / 1000000));
        }
        one_update();
        run_ahead();
        eng_sound_advance(updates, game.update_hz);
        for (k = 1; k < draws; k++) {
            one_draw(0);
            if (!wait_for_render())
                break;
        }
        one_draw(0);
    }
    /* every picture drawn (and shot) before the game shuts down */
    host_mutex_lock(hs_lock);
    while ((hs_busy || hs_ready) && !hs_gone)
        host_cond_wait(game_wake, hs_lock, HOST_WAIT_FOREVER);
    host_mutex_unlock(hs_lock);
}

/* the game's clock: real time, stopped while paused */
static uint64_t game_ns(void)
{
    return (paused ? paused_at : host_ticks_ns()) - paused_total;
}

/* The app is in the background and the game wants to be held there: until it is back nothing runs, no picture is made and the
   device asks for no sound. The game's clock stands still, and its first update comes before the sound, which that may
   have silenced. */
static void hold_while_away(void)
{
    uint64_t from = host_ticks_ns();
    host_audio_hold(1);
    host_mutex_lock(hs_lock);
    while (atomic_load(&away) && !hs_quit && !atomic_load(&quit_asked))
        host_cond_wait(game_wake, hs_lock, HOST_WAIT_FOREVER);
    host_mutex_unlock(hs_lock);
    if (!paused)
        paused_total += host_ticks_ns() - from;
    returned = 1;
    if (!paused && !ended())
        one_update();
    host_audio_hold(0);
}

/* on the system thread */
static void went_away(int on)
{
    host_mutex_lock(hs_lock);
    atomic_store(&away, on);
    host_cond_broadcast(game_wake);
    host_mutex_unlock(hs_lock);
}

static void run_live(void)
{
    uint64_t base_ns = game_ns(), base_n = 0;
    const uint64_t hz = game.update_hz;
    int stepped = 0;            /* an update has run since the last picture */
#define DUE(n) (base_ns + ((n) - base_n) * NS_PER_S / hz)
/* how far time t is past the next update's, in updates */
#define LAG(t) ((double)(int64_t)((t) - DUE(updates)) * (double)hz / (double)NS_PER_S)
    while (!ended()) {
        uint64_t now;
        int take = 0, asked, steady;
        if (away_holds && atomic_load(&away))
            hold_while_away();
        host_mutex_lock(hs_lock);
        asked = hs_want;
        steady = hs_paced;
        host_mutex_unlock(hs_lock);
        steady = steady && pace_same(host_display_hz() / steady, (double)hz);
        now = game_ns();
        if (!paused) {
            if (now > DUE(updates) + MAX_BACKLOG_NS) {
                base_n = updates;
                base_ns = now - MAX_BACKLOG_NS;
            }
            uint64_t before = updates;
            if (steady) {
                /* a picture an update (pace.h) */
                while (!ended() && pace_due(LAG(now), asked, stepped)) {
                    one_update();
                    stepped = 1;
                }
            } else {
                while (DUE(updates) <= now && !ended())
                    one_update();
            }
            if (updates != before)
                run_ahead();
        }
        host_mutex_lock(hs_lock);
        if (hs_updates != updates) {
            hs_updates = updates;
            host_cond_broadcast(render_wake);
        }
        if (!hs_want && !hs_quit && !atomic_load(&quit_asked)) {
            if (paused) {
                host_cond_wait(game_wake, hs_lock, HOST_WAIT_FOREVER);
            } else {
                uint64_t t = game_ns(), due = DUE(updates) + (steady ? (uint64_t)(PACE_BEHIND * (double)NS_PER_S / (double)hz) : 0);
                if (due > t)
                    host_cond_wait(game_wake, hs_lock, due - t);
            }
        }
        /* once the run has ended the render thread's request stands: no picture is drawn after */
        if (hs_want && (asked || !steady || paused) && !ended()) {
            hs_want = 0;
            take = 1;
        }
        host_mutex_unlock(hs_lock);
        if (take) {
            float between = 0;
            if (updates) {
                uint64_t from = DUE(updates - 1), to = DUE(updates), t = game_ns();
                /* (updates - 1 can be before base_n just after dropped time;
                   unsigned arithmetic would wrap, so such a picture is at 0) */
                if (updates > base_n && t > from && to > from) {
                    double b = (double)(t - from) / (double)(to - from);
                    between = b >= 1 ? 1.0f : (float)b;
                }
            }
            if (steady)
                between = 1;            /* a picture an update: each at the same place between two */
            one_draw(between);
            if (steady && !paused && !eng_net_is_open())
                base_ns = (uint64_t)((double)base_ns + pace_slide(LAG(game_ns())) * (double)NS_PER_S / (double)hz);
            stepped = 0;
        }
    }
#undef LAG
#undef DUE
}

/* Whether Cathode's beam can be had here, found once as the game starts and never again: settings.txt has it as somebody wants it, or
   else the display is looked at and the computer tried. Cathode's whole work for a picture is drawn as large as the display, some
   times over, and not shown. If the GPU gets through it in a refresh of 120 Hz, with a scene that costs as much as any, it can do
   that all day: in play it has two of those for each picture. A GPU at rest runs slowly, so it is given a while to wake up. */
#define TRY_MS (1000.0 / 120.0)
#define TRY_RUN 3               /* so many in a row, which one lucky one is not */
#define TRY_NS 500000000ull     /* the longest it takes, from the first on, whose programs are made ready first */
static int beam_try(int w, int h)
{
    uint64_t since = 0;
    int run = 0;
    eng_shader_try(1);
    while (run < TRY_RUN && (!since || host_ticks_ns() - since < TRY_NS) && wait_for_render()) {
        rr_frame *p;
        eng_picture_begin();
        eng_shader_at(updates, 0);
        p = eng_picture_end();
        p->update = updates;
        p->between = 0;
        p->try_w = w;
        p->try_h = h;
        p->try_ms = 0;
        host_mutex_lock(hs_lock);
        hs_packet = p;
        hs_ready = 1;
        host_cond_broadcast(render_wake);
        while ((hs_ready || hs_busy) && !hs_gone)
            host_cond_wait(game_wake, hs_lock, HOST_WAIT_FOREVER);
        host_mutex_unlock(hs_lock);
        run = p->try_ms > 0 && p->try_ms < TRY_MS ? run + 1 : 0;
        if (!since)
            since = host_ticks_ns();
    }
    eng_shader_try(0);
    return run >= TRY_RUN;
}

static void beam_find(void)
{
    eng_beam_asked how = ENG_BEAM_OFF;
    if (!headless && !host_phone()) {
        how = eng_settings_beam();
        if (how == ENG_BEAM_AUTO) {
            int w, h;
            host_display_pixels(&w, &h);
            if (host_display_rate() < RR_SCAN_FROM_HZ || w < 1 || h < 1 || !beam_try(w, h))
                how = ENG_BEAM_OFF;
        }
    }
    eng_beam_is(how);
}

static void game_thread(void *arg)
{
    (void)arg;
    eng_role = ENG_GAME;
    host_thread_interactive();
    started_ns = host_ticks_ns();
    if (game.init)
        game.init();
    /* the window is shown once init has said how (full screen, say): nothing is drawn before */
    if (!headless) {
        host_mutex_lock(hs_lock);
        hs_inited = 1;
        while (!hs_shown && !hs_quit)
            host_cond_wait(game_wake, hs_lock, HOST_WAIT_FOREVER);
        host_mutex_unlock(hs_lock);
    }
    beam_find();
    eng_sound_start(&game.music, headless, sound_path, heard_path);
    if (headless)
        run_headless();
    else
        run_live();
    eng_sound_stop();
    eng_ahead_back();
    if (game.shutdown)
        game.shutdown();
    ask_quit();
}

/* ---- the system thread ---- */

static int id_ok(const char *id)
{
    if (!id || !*id)
        return 0;
    for (; *id; id++)
        if (!((*id >= 'a' && *id <= 'z') || (*id >= 'A' && *id <= 'Z') || (*id >= '0' && *id <= '9') || *id == '-'))
            return 0;
    return 1;
}

int nshvc_run(const nshvc_game *g, int argc, char **argv)
{
    static const char call[] = "nshvc_run";
    host_thread *game_t, *render_t;
    int i;

    eng_role = ENG_SYSTEM;
    if (!g || !g->update || !g->draw || !g->update_hz || g->update_hz > NS_PER_S || !id_ok(g->id)) {
        fprintf(stderr, "nativeshvc: %s: a game needs update, draw, update_hz (1 to 1000000000) and an id of letters, digits and dashes\n",
                call);
        return 2;
    }
    if (g->run_ahead > NSHVC_AHEAD_MOST) {
        fprintf(stderr, "nativeshvc: %s: run_ahead %u: %d at most\n", call, g->run_ahead, NSHVC_AHEAD_MOST);
        return 2;
    }
    game = *g;
    eng_shader_start(game.update_hz);
    for (i = 1; i < argc; i++) {
        if (!strcmp(argv[i], "--headless"))
            headless = 1;
        else if (!strcmp(argv[i], "--updates") && i + 1 < argc)
            max_updates = strtoull(argv[++i], NULL, 10);
        else if (!strcmp(argv[i], "--sound") && i + 1 < argc)
            sound_path = argv[++i];
        else if (!strcmp(argv[i], "--sound-heard") && i + 1 < argc)
            heard_path = argv[++i];
        else if (!strcmp(argv[i], "--input") && i + 1 < argc)
            input_path = argv[++i];
        else if (!strcmp(argv[i], "--inspect") && i + 1 < argc)
            inspect_path = argv[++i];
        else if (!strcmp(argv[i], "--shots") && i + 1 < argc)
            shots_dir = argv[++i];
        else if (!strcmp(argv[i], "--state") && i + 1 < argc)
            state_path = argv[++i];
        else if (!strcmp(argv[i], "--ahead") && i + 1 < argc)
            ahead_asked = atoi(argv[++i]);
        else if (!strcmp(argv[i], "--ahead-check"))
            ahead_check = 1;
        else if (!strcmp(argv[i], "--real-time"))
            real_time = 1;
        else if (!strcmp(argv[i], "--net-lag") && i + 1 < argc)
            net_lag = argv[++i];
    }

    host_set_app_name(game.id, game.title ? game.title : game.id);
    host_set_save_in_game_folder(game.save_in_game_folder);
    host_init(argc, argv);
    hs_lock = host_mutex_new();
    game_wake = host_cond_new();
    render_wake = host_cond_new();
    host_window_watch(window_changed);
    eng_ahead_start(&game, ahead_asked, state_path, ahead_check);
    eng_jobs_start();
    eng_inspect_start(inspect_path);
    eng_input_start(input_path);
    eng_files_start();
    eng_net_start(net_lag);
    if (!headless && !host_window_open(game.window_aspect > 0.0f ? (int)(222.0f * game.window_aspect + 0.5f) : 296, 222, game.title ? game.title : game.id)) {
        host_message_box("The window could not be opened.", game.title ? game.title : game.id);
        return 1;
    }

    if (!rr_open()) {
        host_message_box("The renderer could not start on this computer.", game.title ? game.title : game.id);
        return 1;
    }
    eng_picture_init();
    render_t = host_thread_start(render_thread, NULL, "nshvc render");
    game_t = host_thread_start(game_thread, NULL, "nshvc game");

    if (!headless) {
        for (;;) {
            host_event e;
            int closed = 0, show = 0;
            host_mutex_lock(hs_lock);
            closed = hs_quit;
            show = hs_inited && !hs_shown;
            host_mutex_unlock(hs_lock);
            if (closed)
                break;
            {
                /* cleared only after the switch, so a read meanwhile sees what was asked; asked again
                   in between, it stays for the next pass */
                int asked = atomic_load(&full_screen_asked);
                if (asked >= 0) {
                    host_window_set_full_screen(asked);
                    atomic_compare_exchange_strong(&full_screen_asked, &asked, -1);
                }
            }
            if (show) {
                /* after the switch above: a game that asked in init opens full screen */
                host_window_show();
                host_mutex_lock(hs_lock);
                hs_shown = 1;
                host_cond_broadcast(game_wake);
                host_mutex_unlock(hs_lock);
            }
            if (host_poll_event(&e, 4)) {
                if (e.type == HOST_EV_CLOSE)
                    ask_quit();
                else if (e.type == HOST_EV_AWAY)
                    went_away(e.down);
                else {
                    if (e.type == HOST_EV_KEY && e.down && e.vk == 0x7B)
                        eng_inspect_ask();
                    eng_input_event(&e);
                }
            }
            eng_input_look();
        }
    }

    host_thread_join(game_t);
    host_thread_join(render_t);
    eng_jobs_stop();
    eng_net_stop();
    eng_files_stop();
    eng_inspect_stop();
    rr_close();
    if (!headless)
        host_window_close();
    host_shutdown();
    return eng_ahead_end();
}
