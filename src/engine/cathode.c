/* cathode.c: Cathode, the picture shader that is a slot-mask television (render/shaders/cathode). It takes the scene a texel a
 * dot, or on the tube's own raster where anything lies between dots, and never at the window's size: only its last pass draws
 * at the window's pixels. This is what each pass is given, and when the beam crosses the screen. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "host.h"
#include "picture_shader.h"

static rr_frame *F;             /* the picture being drawn (plan) */
static const eng_picture *P;
static int on_dots, on_points;  /* its lines are a texel a dot; it is drawn on a raster of single texels, many to a dot one way or both */

/* its light targets: the lines, the same with a layer on every other dot evened out, the guns' drive, what the beam left on the
   phosphor in this picture and the one before (they change places; two each, gun.frag), the drive a texel a dot, the glass's spread along the lines
   and down them too, all the glass gives back (two also), where the picture is finer than its dots, and what is looked at for
   dithers: the dots, the wave of every other one, how much of one each is in, and what the trap made of them where the picture has edges between dots.
   Then
   the drive with what the game lays over it, and in place of the last from which dots of a line of whole ones that is reached.
   And what the beam leaves of a scene that stands still, without the glow of what was there before (two); the tube's light at the
   window's pixels, its upper half and its lower, for a beam that takes several refreshes to cross the screen, in this picture and
   those before it (RR_KEEPS); and the light each line gives the window's pixels (three, beam.frag), and that again for a game that reads the
   picture, which has no light above its white */
enum { LINES, VEIL, DRIVE, PHOSPHOR, NEAR = PHOSPHOR + 4, ACROSS, SPREAD, GLASS, FINER = GLASS + 2, WEAVE, WAVE, RAN, LAID, WOVEN, LANDED, TUBE = LANDED + 2, BEAM = TUBE + 2 * RR_KEEPS, BEAM_READ = BEAM + 3, LAID_NEAR = RAN };
#define LIGHT_OF(k) (RR_TEX_LIGHT0 - (k))
enum { SAMPLES = 1920, SAMPLES_LEAST = 1344, LINES_MOST = 576 };    /* along a line, to a picture height (samples_of); the most lines a set is given */
enum { PARTS = 3 };             /* a dot is looked at in this many places where edges lie between dots: what is a third of one wide has one */
enum { POINT_ROWS = 10, POINT_ROWS_LEAST = 6 };       /* to a line, where the raster is of single texels: as there are samples to a dot along it */

enum { BEYOND = 9 };            /* the rows beam.frag has past the lines, at either end (mask.glsl) */

static int in_pieces;           /* the scene has a row a line, drawn once for each stretch of one (eng_scene_stretches) */

static int turn;                /* which of the two phosphor targets this picture draws */
static int steady;              /* RR_STEADY: a supply without fault, for tests that compare pictures */
static int keep;                /* which of TUBE's and of what lies round the picture is this one's (rr_pass.keep) */
static int tubed;               /* the light of the picture before is in the one before that */
static int shape[3];            /* the size the other was drawn at in the picture before; 0 none was */
static double before_at;        /* the game's time at the picture before, in seconds */

/* The beam's crossing. A television draws a picture from the top down, so what moves stays sharp, and a display that shows several
   refreshes to a picture can do the same, over a whole number of them (a fraction would pulse). Only where the game asks for it
   (nshvc_cathode_beam_scan), as its player does: a refresh that lasts longer than the others is a flash, some of the screen lit twice and
   some not at all, and no system promises that none will be. And only while the display is at 120 Hz or more, as a window can be
   moved to a slower one. The renderer runs the beam's pass at every refresh by itself, from the last pictures finished, so a
   picture that is late is only late (render/rr_scan.h). With no window, a test's RR_SCAN=N has a picture here for each refresh. */
#define SCAN_LEAST_HZ 50.0      /* a crossing seen fewer times a second than this flickers: a slower game's pictures are each drawn more than once */
#define SCAN_MOST 16            /* refreshes to a crossing */
static struct {
    int on, over;               /* over: the refreshes a crossing takes */
    int at;                     /* a test's: the refresh of the crossing this picture is, from 1 */
} scan;
static int beam_scan;           /* the game's (nshvc_cathode_beam_scan) */

void nshvc_cathode_beam_scan(int on)
{
    if (eng_on("nshvc_cathode_beam_scan", ENG_GAME) && !eng_ahead)
        beam_scan = on != 0;
}

static struct { int there, times; uint64_t update, hash; } held;    /* the picture before (same_picture); times: how often it has been asked for again */

/* the scene as the beam last had it drawn (scene_still): what its passes drew, whether any texture was written since with
   something else, or drawn into, and the pictures since. draws: this picture draws into one */
static struct { int there, changed, draws, since, landed; uint64_t hash; } scene;     /* landed: LANDED is this scene's */
enum { KEPT_FOR = 60 };         /* pictures, at the most: a renderer lets a target go that is not drawn into for twice that */

/* what the game lays over the picture, as it was last drawn (over_still) */
enum { LAID_MOST = 16 };
static struct { int there, since, ntex; uint32_t tex[LAID_MOST]; uint64_t hash; } laid;      /* tex: the textures it is drawn from, watched at every picture (same_picture) */

/* what is known to lie in the textures, by the writes that put it there, in order; one that was made holds nothing known */
enum { WRITES_MOST = 1024 };
typedef struct { uint32_t id, x, y, w, h; int made; uint64_t hash; } Written;
static Written written[WRITES_MOST];
static int nwritten;
static uint32_t wrote[WRITES_MOST];      /* the textures that this picture changes */
static int nwrote;                       /* -1: too many to know */

/* nothing of any picture before is known */
static void forget(void)
{
    held.there = scene.there = laid.there = nwritten = 0;
    memset(&scan, 0, sizeof scan);
}

/* four sums side by side, as a movie's picture is megabytes; each step of one can be undone, so no single change is lost in it */
static uint64_t hash_on(uint64_t h, const void *from, size_t size)
{
    const char *p = (const char *)from;
    uint64_t sum[4] = { h, h ^ 1, h ^ 2, h ^ 3 }, v[4];
    int k;
    for (; size; p += sizeof v) {
        const size_t n = size < sizeof v ? size : sizeof v;
        if (n < sizeof v)
            memset(v, 0, sizeof v);
        memcpy(v, p, n);
        for (k = 0; k < 4; k++) {
            sum[k] = (sum[k] ^ v[k]) * 1099511628211u;
            sum[k] ^= sum[k] >> 29;
        }
        size -= n;
    }
    for (k = 0; k < 4; k++) {
        h = (h ^ sum[k]) * 1099511628211u;
        h ^= h >> 29;
    }
    return h;
}

/* what the picture being composed draws, not how: the same for two pictures of one update of a game that only repeats it */
static uint64_t scene_hash(void)
{
    return hash_on(hash_on(1469598103934665603u, F->uniforms, F->nuniforms * sizeof *F->uniforms), F->data, F->data_words * 4);
}

/* Whether this picture's writes leave every texture as it was. A picture always sends its palette, and a game may write in its
   draw what it wrote a refresh ago: each that lasts, no later one of the picture's lying over it, is held against the last
   write there. */
static int textures_same(void)
{
    int same = 1, k, kept;
    size_t i, j;
    if (F->ntexops > WRITES_MOST) {         /* too many to know (a game's art as it loads) */
        nwritten = 0;
        nwrote = -1;
        return 0;
    }
    nwrote = 0;
    for (i = 0; i < F->ntexops; i++) {
        const rr_tex_op *o = &F->texops[i];
        const Written *w = NULL;
        Written n = { o->id, o->x, o->y, o->w, o->h, o->op == RR_TEX_CREATE, 0 };
        for (j = i + 1; j < F->ntexops; j++) {
            const rr_tex_op *l = &F->texops[j];
            if (l->id == o->id && l->op == RR_TEX_WRITE && !n.made && l->x <= o->x && l->y <= o->y && l->x + l->w >= o->x + o->w && l->y + l->h >= o->y + o->h)
                break;
        }
        if (j < F->ntexops)
            continue;
        if (n.made)
            n.x = n.y = 0, n.w = n.h = ~0u;
        else
            n.hash = hash_on(1469598103934665603u, F->upload + o->at, o->bytes);
        for (k = nwritten; k-- > 0 && !w;)
            if (written[k].id == n.id && written[k].x < n.x + n.w && n.x < written[k].x + written[k].w &&
                written[k].y < n.y + n.h && n.y < written[k].y + written[k].h)
                w = &written[k];
        if (w && !w->made && !n.made && w->x == n.x && w->y == n.y && w->w == n.w && w->h == n.h && w->hash == n.hash)
            continue;
        same = 0;
        wrote[nwrote++] = n.id;
        /* what lies wholly under it is gone */
        for (k = kept = 0; k < nwritten; k++)
            if (written[k].id != n.id || written[k].x < n.x || written[k].y < n.y ||
                (!n.made && (written[k].made || written[k].x + written[k].w > n.x + n.w || written[k].y + written[k].h > n.y + n.h)))
                written[kept++] = written[k];
        nwritten = kept < WRITES_MOST ? kept : 0;       /* no room: all of it is forgotten, and so taken for new */
        written[nwritten++] = n;
    }
    return same;
}

/* Whether the picture is the very one before it: the same update's, drawn the same way, with nothing new in any texture. It is
   on the tube already, and a set would not draw it twice either. But not for good: a game that is paused has one update for as long as
   it likes, and the tube goes on in time after a second or less of it, so its light stays drawn and what was moving settles. */
static int same_picture(void)
{
    const uint64_t update = eng_shader_time()->update, h = scene_hash();
    const int drawn = held.there && update == held.update && h == held.hash, same = textures_same() && !F->nshaders;
    size_t i;
    int k;
    held.times = same && drawn ? held.times + 1 : 0;
    held.there = 1;
    held.update = update;
    held.hash = h;
    for (scene.draws = 0, i = 0; i < F->npasses; i++)
        scene.draws |= F->passes[i].target == RR_TARGET_TEXTURE;
    scene.changed |= !same || scene.draws;
    if (nwrote < 0 || scene.draws)
        laid.there = 0;
    for (i = 0; laid.there && i < (size_t)nwrote; i++)
        for (k = 0; k < laid.ntex; k++)
            laid.there &= laid.tex[k] != wrote[i];
    scene.since++;
    laid.since++;
    return held.times > 0 && held.times < KEPT_FOR;
}

/* The scene's passes, all there are so far, are in the frame. If they draw what the last ones drawn did, to the bit, what those
   left for the beam is there still: they are taken out again, and only what goes on in time is worked out, the phosphor's last
   glow and the supply. A movie's picture stands for several of the game's updates, and so does much else. */
static int scene_still(void)
{
    uint64_t h = scene_hash();
    size_t i, kept = 0;
    int size[2] = { 0, 0 };
    float points[2];
    host_window_sizes(&size[0], &size[1], &points[0], &points[1]);      /* the picture's shape can be the window's */
    h = hash_on(hash_on(hash_on(h, F->cmds, F->ncmds * sizeof *F->cmds), F->passes, F->npasses * sizeof *F->passes), size, sizeof size);
    h = hash_on(h, &F->aspect, sizeof F->aspect);
    if (scene.there && !scene.changed && h == scene.hash && scene.since < KEPT_FOR) {
        for (i = 0; i < F->npasses; i++)
            if (!F->passes[i].width)            /* those of a size of their own are the scene's: what lies round it is the window's */
                F->passes[kept++] = F->passes[i];
        F->npasses = kept;
        return 1;
    }
    scene.there = 1;
    scene.changed = scene.draws;
    scene.since = scene.landed = 0;
    scene.hash = h;
    return 0;
}

/* The pass that draws what the game lays over the picture, `at` of the frame's. Its buttons seldom change while the scene under them
   always does, and it is the largest target of all: what was drawn is there still, so it is taken out if it is the same again. */
static void over_still(size_t at)
{
    const rr_pass *ps = &F->passes[at];
    uint64_t h = hash_on(1469598103934665603u, &F->aspect, sizeof F->aspect);
    int size[2] = { 0, 0 }, k, ntex = 0;
    uint32_t tex[LAID_MOST];
    float points[2];
    size_t i;
    host_window_sizes(&size[0], &size[1], &points[0], &points[1]);
    h = hash_on(hash_on(hash_on(h, size, sizeof size), &ps->width, sizeof ps->width), &ps->height, sizeof ps->height);
    for (i = ps->first; i < ps->first + ps->count; i++) {
        rr_cmd c = F->cmds[i];
        h = hash_on(h, &F->uniforms[c.uniform], sizeof *F->uniforms);
        c.uniform = 0;
        h = hash_on(h, &c, sizeof c);
        for (k = 0; k < RR_TEX_SLOTS; k++)
            if (c.tex[k] > 0 && ntex++ < LAID_MOST)
                tex[ntex - 1] = (uint32_t)c.tex[k];
    }
    if (laid.there && laid.since < KEPT_FOR && h == laid.hash) {
        memmove(&F->passes[at], &F->passes[at + 1], (F->npasses - at - 1) * sizeof *F->passes);
        F->npasses--;
        return;
    }
    laid.there = ntex <= LAID_MOST;         /* more than can be watched */
    laid.since = 0;
    laid.ntex = laid.there ? ntex : 0;
    laid.hash = h;
    memcpy(laid.tex, tex, (size_t)laid.ntex * sizeof *tex);
}

/* RR_SCAN=N: the refreshes a crossing takes, under 2 for no beam, whatever the game asks for; never in a window */
static int scan_test(void)
{
    const char *e = host_windowed() ? NULL : getenv("RR_SCAN");
    return e ? atoi(e) : 0;
}
/* and RR_SCAN_PART=P, a test's too: how much of a refresh, 0 to 1, the crossings begin after one does, as they come to in a window
   (rr_scan.h RR_SCAN_CREEPS) */
static float scan_part(void)
{
    const char *e = scan_test() ? getenv("RR_SCAN_PART") : NULL;
    return e ? (float)atof(e) : 0.0f;
}
/* the refreshes a crossing would take on the window's display, for a game of this rate; under 2 there can be no beam (any thread) */
static int scan_fits(void)
{
    const double hz = eng_shader_time()->hz, rate = host_display_rate();
    double crossings = hz;
    if (!host_windowed() || host_phone() || !(rate >= RR_SCAN_FROM_HZ))
        return 0;
    while (crossings < SCAN_LEAST_HZ)
        crossings += hz;
    return (int)(1.03 * rate / crossings);
}

int nshvc_cathode_beam_offered(void) { return eng_on("nshvc_cathode_beam_offered", ENG_GAME) && scan_fits() >= 2; }

/* the refreshes a crossing takes; under 2 there is no beam */
static int scan_over(void)
{
    const int over = host_windowed() ? beam_scan ? scan_fits() : 0 : scan_test();
    return over > SCAN_MOST ? SCAN_MOST : over;
}

/* 1 if this is a new picture, 0 if it is one more refresh of the last (scan_test) */
static int scan_step(void)
{
    const int over = scan_over(), was = scan.on ? scan.over : 0;
    scan.on = over >= 2;
    scan.over = over;
    scan.at = over != was || scan.at >= over ? 1 : scan.at + 1;
    return !scan.on || !scan_test() || scan.at == 1;
}

typedef struct { int wide, dots, lines; float units[2], seconds; int kept, sampled; } Tube;     /* wide: samples along a line; dots: the picture's own; units: the picture's, across and down; sampled: the glass has the dots' light from the raster's */

/* a pass of the tube's, into light target `light` of w x h, or into the window (light < 0) */
static rr_uniform *tube_pass(const Tube *t, int program, int light, int w, int h, const int32_t tex[3], int32_t other)
{
    rr_uniform *u;
    rr_cmd *d = eng_shader_pass(program, light, w, h, &u);
    memcpy(d->tex, tex, 3 * sizeof *tex);
    d->tex[9] = other;
    memcpy(u->f[1], t->units, sizeof t->units);
    u->f[1][2] = (float)t->lines;
    u->f[2][0] = t->seconds;
    u->f[2][1] = (float)t->kept;
    u->f[2][2] = (float)steady;
    u->f[4][0] = (float)(on_dots != 0);
    return u;
}

/* the light of each line, from the scene */
static void tube_lines(const Tube *t, int across)
{
    eng_across across_;
    const int32_t dots = in_pieces ? eng_scene_dots(&across_) : 0, picture[3] = { eng_scene_picture(), dots };
    rr_uniform *u = tube_pass(t, RR_CATHODE_LINES, LINES, across, t->lines, picture, 0);
    const eng_piece *piece;
    int k, j, only[4];
    u->f[3][0] = (float)on_points;
    for (k = 0; in_pieces && (piece = eng_scene_piece(k, across, t->lines, only)) != NULL; k++) {
        if (k) {
            rr_cmd *d = eng_shader_more(&u);
            for (j = 0; j < 4; j++)
                d->only[j] = (uint16_t)only[j];
        }
        u->f[3][1] = (float)piece->n;
        u->f[3][2] = (float)piece->first;
        u->f[3][3] = (float)piece->equal;
        u->f[4][1] = (float)(!k && dots);
        if (!k && dots) {
            u->i[0][0] = across_.n;
            for (j = 0; j < 3; j++)
                u->i[0][1 + j] = across_.at[j];
        }
        memcpy(u->f[5], piece->part, sizeof piece->part);
    }
}

/* one axis of the glass's spread: `wide` its standard deviation in picture heights */
enum { GLASS_AXIS, GLASS_SUM, GLASS_DOTS };     /* or, glass.frag's others: all of it added up, and the samples of each dot */
static void tube_glass(const Tube *t, int step, int light, int32_t from, int32_t near, int32_t before, float wide, int down)
{
    const int32_t tex[3] = { from, from, before };
    rr_uniform *u = tube_pass(t, RR_CATHODE_GLASS, light, t->dots, t->lines, tex, near);
    u->f[4][0] = (float)!t->sampled;
    u->f[3][0] = wide;
    u->f[3][1] = (float)down;
    u->f[3][2] = (float)step;
}

/* the light each line of phosphor `now` gives the window's pixels, into light target `light` and the two after it */
static void tube_beam(const Tube *t, int now, int light)
{
    const int32_t tex[3] = { LIGHT_OF(GLASS + now), LIGHT_OF(PHOSPHOR + 2 * now), LIGHT_OF(GLASS + now) };
    tube_pass(t, RR_CATHODE_BEAM, light, 0, 0, tex, LIGHT_OF(PHOSPHOR + 2 * now + 1));
    F->passes[F->npasses - 1].rows = (uint32_t)(t->lines + 2 * BEYOND);
}

/* a pass of that light at the window's pixels: into a light target, or the window */
static rr_uniform *tube_lit(const Tube *t, int program, int light, int now, int beam)
{
    const int32_t tex[3] = { eng_scene_round(keep), LIGHT_OF(beam), LIGHT_OF(beam + 1) };
    rr_uniform *u = tube_pass(t, program, light, 0, light < 0 ? 0 : 2, tex, LIGHT_OF(PHOSPHOR + 2 * now));
    F->cmds[F->ncmds - 1].tex[10] = LIGHT_OF(beam + 2);
    return u;
}

/* A picture of lists drawn in the window's own pixels, filling it: a movie, say. The screen's units then say nothing of
   rows, and what a game lays over it has the size its screen has, 256 x 224 at 4:3, in the middle and as large as fits.
   The set's lines are that screen's, on past it where the window is taller. */
static int tube_fills(Tube *t)
{
    const eng_list *l;
    float wide;
    if (!P->plain || !P->nlists || F->aspect >= 0.0f)
        return 0;
    l = &eng_lists_of[P->lists[0]];
    if (!l->w || !l->h || (l->w == (uint32_t)P->w && l->h == (uint32_t)P->h))
        return 0;
    wide = (float)l->w / (float)l->h;
    t->lines = wide >= 4.0f / 3.0f ? 224 : 2 * (int)(112.0f * (4.0f / 3.0f) / wide + 0.5f);
    if (t->lines > LINES_MOST)
        t->lines = LINES_MOST;
    t->units[0] = (float)t->lines * wide * (256.0f / 224.0f) / (4.0f / 3.0f);
    t->units[1] = (float)t->lines;
    return 1;
}

/* the window's pixels in the picture's height; 0 not known */
static float window_tall(float across)
{
    int w = 0, h = 0;
    float points[2];
    const char *e = getenv("RR_SIZE");
    host_window_sizes(&w, &h, &points[0], &points[1]);
    if (w < 1 || h < 1)
        if (!e || sscanf(e, "%dx%d", &w, &h) != 2)
            return 0.0f;
    return (float)h < (float)w / across ? (float)h : (float)w / across;
}

/* The samples along a line, to a picture height: as many as the window has pixels there, as no more of them are seen, between
   seven to a dot and ten. */
static float samples_of(float across)
{
    const float tall = window_tall(across);
    if (tall <= 0.0f)
        return (float)SAMPLES;
    return tall < (float)SAMPLES_LEAST ? (float)SAMPLES_LEAST : tall > (float)SAMPLES ? (float)SAMPLES : tall;
}

/* the tube's raster for this picture: its lines, and the samples along each */
static void tube_size(Tube *t)
{
    float across = F->aspect > 0.0f ? F->aspect : 4.0f / 3.0f;
    /* a scanline for each row of the picture (two, interlaced: the finer rows modes 5 and 6 have); more rows than any set has lines are drawn on a set's 480 */
    if (!tube_fills(t)) {
        t->lines = P->interlace && !P->plain ? 2 * P->h : P->h;
        if (t->lines > LINES_MOST)
            t->lines = 480;
        t->units[0] = (float)P->w;
        t->units[1] = (float)P->h;
    }
    t->wide = (int)(across * samples_of(across) / 64.0f + 0.5f) * 64;
    t->wide = t->wide < 512 ? 512 : t->wide > 4096 ? 4096 : t->wide;
    t->dots = on_dots ? P->w : (int)(t->units[0] + 0.5f);
    t->dots = t->dots < 16 ? 16 : t->dots > t->wide ? t->wide : t->dots;
}

/* the rows of single texels to a line: as many as the window has pixels in one, as no more of them are seen, within reason,
   and an even number (laid.frag reads two at a time) */
static int point_rows(const Tube *t)
{
    const float tall = window_tall(F->aspect > 0.0f ? F->aspect : 4.0f / 3.0f);
    const int rows = tall > 0.0f ? 2 * (int)ceilf(0.5f * tall / (float)t->lines) : POINT_ROWS;
    return rows < POINT_ROWS_LEAST ? POINT_ROWS_LEAST : rows > POINT_ROWS ? POINT_ROWS : rows;
}

/* How this picture is sent to the beam: a texel a dot where every layer is on whole ones. Else on
   a raster of seven to ten samples to a dot, so that a dot lies as near where it is, and only the way that something is between dots:
   what moves along the rows needs no more of those, and what moves down them no more samples in each. The beam takes either the same way (gun.frag), so a
   scene that scrolls may go from one to the other at any picture. */
static void plan(rr_frame *f, const eng_picture *p)
{
    Tube t;
    int ways, rows, coarse;
    F = f;
    P = p;
    ways = P->h <= LINES_MOST ? eng_scene_between() : 3;
    on_points = ways && P->h <= 300 && eng_scene_points();
    on_dots = !ways || (on_points && ways == 2);
    tube_size(&t);
    if (!ways)
        eng_scene_dots_only();
    /* what is not of single texels has four samples to each pixel (rr_samples): half as many pixels either way then have as many places
       in them for an edge as the raster has. A game's shader is run for each, and one that turns its ground takes longer than all
       the rest */
    coarse = !on_dots && !on_points && rr_samples() >= 4 ? 2 : 1;
    rows = !on_points ? (t.lines > 300 ? 2 : 4) / coarse : ways & 2 ? point_rows(&t) : 1;
    eng_scene_raster(on_dots ? P->w : t.wide / coarse, t.lines * rows, on_points);
    in_pieces = on_points && t.lines == P->h;
    if (in_pieces) {
        eng_scene_raster(on_dots ? P->w : t.wide, t.lines, on_points);
        eng_scene_stretches(rows);
    }
}

/* the scene is drawn: the beam, the phosphor and the glass */
static void show(rr_frame *f, const eng_picture *p)
{
    Tube t;
    const int again = same_picture();
    int fresh = scan_step(), now, before, kept, k;
    const double at = eng_shader_time()->at;
    float seconds = 0.0f;
    rr_uniform *u;
    (void)f;
    (void)p;

    tube_size(&t);
    t.seconds = 0.0f;           /* the scene's passes are given nothing of when they are drawn (scene_still) */
    t.kept = 0;
    kept = shape[0] == t.wide && shape[1] == t.lines && shape[2] == t.dots;
    if (again && !scan.on)
        fresh = 0;
    if (!kept)
        fresh = 1, scene.there = 0;
    if (fresh) {
        /* the time the phosphor has had to fade. Pictures drawn at one moment are still a refresh apart on the screen */
        seconds = (float)(at - before_at);
        if (!(seconds > 1.0f / 240.0f))
            seconds = 1.0f / 240.0f;
        before_at = at;
        shape[0] = t.wide;
        shape[1] = t.lines;
        shape[2] = t.dots;
        turn = !turn;
        keep = scan.on ? (keep + 1) % RR_KEEPS : 0;
    }
    now = !turn;
    before = turn;

    eng_scene_divert(fresh, keep);
    if (fresh) {
        eng_behind behind;
        int even = t.lines == P->h && eng_scene_behind(on_dots ? P->w : on_points ? t.wide : 4 * P->w, &behind);
        const int32_t finer = on_dots ? 0 : eng_scene_finer(FINER, t.wide, t.lines);
        const int across = on_dots ? t.dots : t.wide;
        int32_t drive[3], dots, over = 0, reached = 0;
        size_t over_at = 0;
        int still;
        tube_lines(&t, across);
        if (even) {
            const int32_t veil[3] = { LIGHT_OF(LINES), behind.who, behind.under };
            u = tube_pass(&t, RR_CATHODE_VEIL, VEIL, across, t.lines, veil, behind.behind);
            u->f[3][0] = (float)(finer != 0);
            F->cmds[F->ncmds - 1].tex[10] = finer;
        }
        {
            const int parts = on_dots ? 1 : PARTS, grid = on_dots ? t.dots : PARTS * (int)(t.units[0] + 0.5f);
            const int32_t lit = LIGHT_OF(even ? VEIL : LINES), weave[3] = { lit }, wave[3] = { LIGHT_OF(WEAVE) }, count[3] = { LIGHT_OF(WEAVE), LIGHT_OF(WAVE) }, trap[3] = { LIGHT_OF(WEAVE), LIGHT_OF(WAVE), LIGHT_OF(WOVEN) };
            const int32_t lay[3] = { lit, LIGHT_OF(WEAVE), finer };
            tube_pass(&t, RR_CATHODE_WEAVE, WEAVE, grid, t.lines, weave, 0)->f[3][0] = (float)parts;
            tube_pass(&t, RR_CATHODE_WAVE, WAVE, grid, t.lines, wave, 0)->f[3][0] = (float)parts;
            tube_pass(&t, RR_CATHODE_WOVEN, WOVEN, grid, t.lines, count, 0)->f[3][0] = (float)parts;
            tube_pass(&t, RR_CATHODE_DOTS, on_dots ? DRIVE : RAN, grid, t.lines, trap, 0)->f[3][0] = (float)parts;
            if (!on_dots)
                tube_pass(&t, RR_CATHODE_VIDEO, DRIVE, t.wide, t.lines, lay, LIGHT_OF(RAN))->f[3][0] = (float)(finer != 0);
        }
        if ((over = eng_scene_over(t.wide, t.lines * (t.lines > 300 ? 2 : point_rows(&t))))) {
            over_at = F->npasses - 1;
            const int32_t lay[3] = { over, 0, over }, mark[3] = { LIGHT_OF(LAID), LIGHT_OF(LAID) };
            tube_pass(&t, RR_CATHODE_LAID, LAID, t.wide, t.lines, lay, LIGHT_OF(DRIVE));
            if (on_dots) {
                tube_pass(&t, RR_CATHODE_LAID, LAID_NEAR, t.dots, t.lines, mark, 0)->f[3][0] = 1.0f;
                reached = LIGHT_OF(LAID_NEAR);
            }
        }
        drive[0] = LIGHT_OF(DRIVE);
        drive[1] = over ? LIGHT_OF(LAID) : LIGHT_OF(DRIVE);
        drive[2] = reached;
        dots = drive[1];
        t.sampled = !on_dots || over;
        if (t.sampled) {
            tube_glass(&t, GLASS_DOTS, NEAR, dots, 0, 0, 0.0f, 0);
            dots = LIGHT_OF(NEAR);
        }
        tube_glass(&t, GLASS_AXIS, ACROSS, dots, 0, 0, 0.0095f, 0);
        tube_glass(&t, GLASS_AXIS, SPREAD, LIGHT_OF(ACROSS), 0, 0, 0.0095f, 1);
        still = scene_still();
        if (still) {
            /* what the beam leaves is the same too, and worked out once more, without the glow, to be kept */
            if (!scene.landed)
                tube_pass(&t, RR_CATHODE_GUN, LANDED, t.wide, t.lines, drive, 0)->f[3][0] = (float)(over != 0);
            scene.landed = 1;
            drive[1] = LIGHT_OF(LANDED);
            drive[2] = LIGHT_OF(LANDED + 1);
        } else if (over) {
            over_still(over_at);
        }
        t.seconds = seconds;
        t.kept = kept;
        u = tube_pass(&t, RR_CATHODE_GUN, PHOSPHOR + 2 * now, t.wide, t.lines, drive, LIGHT_OF(PHOSPHOR + 2 * before));
        F->cmds[F->ncmds - 1].tex[10] = LIGHT_OF(PHOSPHOR + 2 * before + 1);
        u->f[3][0] = (float)(over != 0);
        u->f[3][1] = (float)still;
        tube_glass(&t, GLASS_SUM, GLASS + now, LIGHT_OF(SPREAD), dots, LIGHT_OF(GLASS + before), 0.0f, 0);
        tube_beam(&t, now, BEAM);
        tubed = !scan.on ? 0 : tubed + 1;
        if (scan.on)                /* in two halves, so that no one pass is long: the beam cannot come in the middle of one */
            for (k = 0; k < 2; k++) {
                u = tube_lit(&t, RR_CATHODE_TUBE, TUBE + 2 * keep + k, now, BEAM);
                u->f[3][0] = (float)k;
                u->f[3][1] = (float)keep;       /* rr_window.h rr_tube_held */
            }
    }
    if (scan.on) {
        const int was = tubed > 1 ? (keep + RR_KEEPS - 1) % RR_KEEPS : keep;        /* with none before it, as if it had been there already */
        const int32_t none[3] = { eng_scene_round(keep), 0, 0 };
        rr_cmd *d;
        rr_pass *ps;
        u = tube_pass(&t, RR_CATHODE_SCAN, -1, 0, 0, none, LIGHT_OF(TUBE + 2 * was));
        ps = &F->passes[F->npasses - 1];
        ps->when = RR_SHOWN;
        ps->refreshes = (uint8_t)scan.over;
        ps->keep = (uint8_t)keep;
        ps->from_hz = RR_SCAN_FROM_HZ;
        u->f[5][0] = ((float)(scan.at - 1) - scan_part()) / (float)scan.over;
        u->f[5][1] = ((float)scan.at - scan_part()) / (float)scan.over;
        u->f[3][0] = 1.0f;
        u->f[3][1] = (float)keep;
        u->f[3][2] = (float)was;
        F->cmds[F->ncmds - 1].tex[10] = LIGHT_OF(TUBE + 2 * keep);
        d = eng_shader_more(&u);
        u->f[3][0] = 2.0f;
        d->tex[9] = LIGHT_OF(TUBE + 2 * was + 1);
        d->tex[10] = LIGHT_OF(TUBE + 2 * keep + 1);
    } else {
        tube_lit(&t, RR_CATHODE_SCREEN, -1, now, BEAM);
        F->passes[F->npasses - 1].when = RR_SHOWN;
    }
    /* and as a game reads it: steady, and no brighter than its white */
    tube_beam(&t, now, BEAM_READ);
    F->passes[F->npasses - 1].when = RR_READ;
    tube_lit(&t, RR_CATHODE_SCREEN, -1, now, BEAM_READ);
    F->passes[F->npasses - 1].when = RR_READ;
}

/* the picture after one it showed is not: the next has nothing on the phosphor */
static void stop(void)
{
    shape[0] = shape[1] = 0;
    tubed = 0;
    forget();
}

static void start(void)
{
    turn = beam_scan = 0;
    steady = getenv("RR_STEADY") != NULL;
    before_at = 0;
    stop();
}

const eng_picture_shader eng_cathode = { "Cathode", 1, start, plan, show, stop };
