/* cathode.c: Cathode, the picture shader that is a slot-mask television (render/shaders/cathode). It takes the scene a texel a
 * dot, or on the tube's own raster where anything lies between dots, and never at the window's size: only its last pass draws
 * at the window's pixels. This is what each pass is given, and when the beam crosses the screen. */
#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "host.h"
#include "picture_shader.h"

static rr_frame *F;             /* the picture being drawn (plan) */
static const eng_picture *P;
static int on_dots, on_points;  /* its lines are a texel a dot; it is drawn on a raster of single texels, many to a dot one way or both */

/* its light targets: the lines, the same with a layer on every other dot evened out, the guns' drive, what the beam left on the
   phosphor in this picture and the one before (they change places), the drive a texel a dot, the glass's spread along the lines
   and down them too, all the glass gives back (two also), where the picture is finer than its dots, and what is looked at for
   dithers: the dots, the wave of every other one, how much of one each is in, and what the trap made of them where the picture has edges between dots.
   Then
   the drive with what the game lays over it, and in place of the last from which dots of a line of whole ones that is reached.
   And what the beam leaves of a scene that stands still, without the glow of what was there before; and the tube's light at the
   window's pixels, in this picture and the one before, for a beam that takes several refreshes to cross the screen */
enum { LINES, VEIL, DRIVE, PHOSPHOR, NEAR = PHOSPHOR + 2, ACROSS, SPREAD, GLASS, FINER = GLASS + 2, WEAVE, WAVE, RAN, LAID, WOVEN, LANDED, TUBE, LAID_NEAR = RAN };
#define LIGHT_OF(k) (RR_TEX_LIGHT0 - (k))
enum { SAMPLES = 1920, LINES_MOST = 576 };      /* along a line, to a picture height; the most lines a set is given */
enum { PARTS = 3 };             /* a dot is looked at in this many places where edges lie between dots: what is a third of one wide has one */
enum { POINT_ROWS = 10 };       /* to a line, where the raster is of single texels: as there are samples to a dot along it */

static int stretches;           /* the drawings of the scene that make up its lines, and how much of a line each is; 0: they are rows of one */
static float part[ENG_STRETCHES];

static int turn;                /* which of the two phosphor targets this picture draws */
static int steady;              /* RR_STEADY: a supply without fault, for tests that compare pictures */
static int tubed;               /* the light of the picture before is in the other of TUBE's two */
static int shape[3];            /* the size the other was drawn at in the picture before; 0 none was */
static double before_at;        /* the game's time at the picture before, in seconds */

/* The beam's crossing. On a display that shows at least two pictures while the game makes one, and shows the game's twice, the
   television draws each as a set does, from the top down, over a whole number of refreshes (a fraction would pulse), so what
   moves stays sharp. Off wherever that cannot be kept up or would not help: a picture held is then steady. */
#define SCAN_LEAST_HZ 50.0      /* a crossing seen fewer times a second than this flickers: a slower game's pictures are each drawn more than once */
#define SCAN_MOST 16            /* refreshes to a crossing */
#define SCAN_CREEPS 960.0       /* crossings in which the beam's start moves on by one refresh, so that no row of a liquid crystal
                                   screen is always lit on the same one of two refreshes, which can leave a ghost of the picture on it */
static struct {
    int on, over;               /* over: the refreshes a crossing takes */
    double end, step;           /* the refresh being drawn's end, in crossings from this one's start, and how long it is */
    unsigned missed;            /* eng_display_missed as last seen */
    int steady, rest, wait;     /* pictures in a row that could be scanned; pictures to wait before another try, and how long the next wait is */
    int seen, lost;             /* pictures and missed refreshes, of the last few seconds */
    uint64_t update, hash;      /* the picture before: its game update, and what it drew */
    int moves, holds, glides;   /* updates whose pictures differed among themselves, and did not; the game draws between its updates */
    int differed, repeated;
    uint64_t was;               /* the update before's last hash */
} scan;


static struct { int there, times; uint64_t update, hash; } held;    /* the picture before (same_picture); times: how often it has been asked for again */

/* the scene as the beam last had it drawn (scene_still): what its passes drew, whether any texture was written since with
   something else, or drawn into, and the pictures since. draws: this picture draws into one */
static struct { int there, changed, draws, since, landed; uint64_t hash; } scene;     /* landed: LANDED is this scene's */
enum { KEPT_FOR = 60 };         /* pictures, at the most: a renderer lets a target go that is not drawn into for twice that */

/* what is known to lie in the textures, by the writes that put it there, in order; one that was made holds nothing known */
enum { WRITES_MOST = 1024 };
typedef struct { uint32_t id, x, y, w, h; int made; uint64_t hash; } Written;
static Written written[WRITES_MOST];
static int nwritten;

/* the scan as it is before any picture; how long a machine that did not keep up rests from it outlasts the shader being off */
static void scan_reset(void)
{
    const int rest = scan.rest, wait = scan.wait;
    held.there = scene.there = nwritten = 0;
    memset(&scan, 0, sizeof scan);
    scan.rest = rest;
    scan.wait = wait ? wait : 600;
    scan.missed = eng_display_missed();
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
        return 0;
    }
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

/* A game that places what moves for each refresh is as sharp as the display allows already, and the beam would show only some of
   its pictures. Known by its pictures: of the updates that moved anything, most have pictures that differ. */
static void scan_watch(void)
{
    const uint64_t update = eng_shader_time()->update;
    uint64_t h;
    if (scan.glides)
        return;
    h = held.hash;
    if (update == scan.update) {
        scan.repeated = 1;
        scan.differed |= h != scan.hash;
    } else {
        if (scan.repeated && (scan.differed || scan.hash != scan.was)) {
            if (scan.differed)
                scan.moves++;
            else
                scan.holds++;
            if (scan.moves + scan.holds >= 60) {
                scan.glides = scan.moves > scan.holds;
                scan.moves = scan.holds = 0;
            }
        }
        scan.was = scan.hash;
        scan.repeated = scan.differed = 0;
        scan.update = update;
    }
    scan.hash = h;
}

/* Whether the picture is the very one before it: the same update's, drawn the same way, with nothing new in any texture. It is
   on the tube already, and a set would not draw it twice either. But not for good: a game that is paused has one update for as long as
   it likes, and the tube goes on in time after a second or less of it, so its light stays drawn and what was moving settles. */
static int same_picture(void)
{
    const uint64_t update = eng_shader_time()->update, h = scene_hash();
    const int drawn = held.there && update == held.update && h == held.hash, same = textures_same() && !F->nshaders;
    size_t i;
    held.times = same && drawn ? held.times + 1 : 0;
    held.there = 1;
    held.update = update;
    held.hash = h;
    for (scene.draws = 0, i = 0; i < F->npasses; i++)
        scene.draws |= F->passes[i].target == RR_TARGET_TEXTURE;
    scene.changed |= !same || scene.draws;
    scene.since++;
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

/* moves the beam on by a refresh; 1 if it starts a new picture, as every refresh does while it does not scan */
static int scan_step(void)
{
    const char *e = getenv("RR_SCAN");
    unsigned missed = eng_display_missed(), lost = missed - scan.missed;
    uint64_t ns = eng_display_refresh_ns();
    const double hz = eng_shader_time()->hz;
    double crossings = hz;
    int over = 0;
    scan.missed = missed;
    if (ns) {
        while (crossings < SCAN_LEAST_HZ)
            crossings += hz;
        over = (int)(1.03 * 1e9 / (double)ns / crossings);
        if (over > 1)
            scan_watch();
    } else if (e) {
        over = atoi(e);
        lost = 0;
    }
    if (over > SCAN_MOST)
        over = SCAN_MOST;
    if (scan.glides)
        over = 0;
    /* more than a missed refresh a second or so, each a flash, is a machine that does not keep up: steady for a while, longer each time */
    scan.lost += scan.on ? (int)lost : 0;
    if (++scan.seen >= 480)
        scan.seen = scan.lost = 0;
    if (scan.on && !e && (over < 2 || scan.lost > 6)) {
        scan.on = scan.steady = scan.lost = 0;
        if (!scan.glides) {
            scan.rest = scan.wait;
            scan.wait = scan.wait < 100000 ? 2 * scan.wait : scan.wait;
        }
    }
    if (scan.rest > 0) {
        scan.rest--;
        return 1;
    }
    if (over < 2) {
        scan.on = scan.steady = 0;
        return 1;
    }
    if (!scan.on || over != scan.over) {
        scan.steady = over == scan.over ? scan.steady + 1 : 0;
        scan.over = over;
        if (scan.steady < (e && !ns ? 0 : 120)) {
            scan.on = 0;
            return 1;
        }
        scan.on = 1;
        scan.step = 1.0 / ((double)over * (1.0 + (ns ? 1.0 / ((double)over * SCAN_CREEPS) : 0.0)));
        scan.end = scan.step;
        return 1;
    }
    scan.end += scan.step * (double)(1 + lost);
    if (scan.end <= 1.0 + 1e-6)
        return 0;
    scan.end -= floor(scan.end - 1e-6);
    return 1;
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
    t->wide = (int)(across * (float)SAMPLES / 64.0f + 0.5f) * 64;
    t->wide = t->wide < 512 ? 512 : t->wide > 4096 ? 4096 : t->wide;
    t->dots = on_dots ? P->w : (int)(t->units[0] + 0.5f);
    t->dots = t->dots < 16 ? 16 : t->dots > t->wide ? t->wide : t->dots;
}

/* How this picture is sent to the beam: a texel a dot where every layer is on whole ones. Else on
   a raster of ten samples to a dot, so that a dot lies as near where it is, and only the way that something is between dots:
   what moves along the rows needs no more of those, and what moves down them no more samples in each. The beam takes either the same way (gun.frag), so a
   scene that scrolls may go from one to the other at any picture. */
static void plan(rr_frame *f, const eng_picture *p)
{
    Tube t;
    int ways, rows;
    F = f;
    P = p;
    ways = P->h <= LINES_MOST ? eng_scene_between() : 3;
    on_points = ways && P->h <= 300 && eng_scene_points();
    on_dots = !ways || (on_points && ways == 2);
    tube_size(&t);
    if (!ways)
        eng_scene_dots_only();
    rows = !on_points ? t.lines > 300 ? 2 : 4 : ways & 2 ? POINT_ROWS : 1;
    eng_scene_raster(on_dots ? P->w : t.wide, t.lines * rows, on_points);
    stretches = on_points && t.lines == P->h ? eng_scene_stretches(part) : 0;
    if (stretches)
        eng_scene_raster(on_dots ? P->w : t.wide, t.lines, on_points);
}

/* the scene is drawn: the beam, the phosphor and the glass */
static void show(rr_frame *f, const eng_picture *p)
{
    Tube t;
    const int again = same_picture();
    int fresh = scan_step(), now, before, kept;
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
    }
    now = !turn;
    before = turn;

    eng_scene_divert(fresh);
    if (fresh) {
        const int32_t picture[3] = { eng_scene_picture(0), stretches > 1 ? eng_scene_picture(1) : 0, stretches > 2 ? eng_scene_picture(2) : 0 };
        eng_behind behind;
        int even = t.lines == P->h && eng_scene_behind(on_dots ? P->w : on_points ? t.wide : 4 * P->w, &behind);
        const int32_t finer = on_dots ? 0 : eng_scene_finer(FINER, t.wide, t.lines);
        const int across = on_dots ? t.dots : t.wide;
        int32_t drive[3], dots, over = 0, reached = 0;
        int still;
        u = tube_pass(&t, RR_CATHODE_LINES, LINES, across, t.lines, picture, stretches > 3 ? eng_scene_picture(3) : 0);
        u->f[3][0] = (float)on_points;
        u->f[3][1] = (float)stretches;
        memcpy(u->f[5], part, sizeof part);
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
        if ((over = eng_scene_over(t.wide, t.lines * (t.lines > 300 ? 2 : POINT_ROWS)))) {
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
                tube_pass(&t, RR_CATHODE_GUN, LANDED, t.wide, 2 * t.lines, drive, 0)->f[3][0] = (float)(over != 0);
            scene.landed = 1;
            drive[1] = LIGHT_OF(LANDED);
        }
        t.seconds = seconds;
        t.kept = kept;
        u = tube_pass(&t, RR_CATHODE_GUN, PHOSPHOR + now, t.wide, 2 * t.lines, drive, LIGHT_OF(PHOSPHOR + before));
        u->f[3][0] = (float)(over != 0);
        u->f[3][1] = (float)still;
        tube_glass(&t, GLASS_SUM, GLASS + now, LIGHT_OF(SPREAD), dots, LIGHT_OF(GLASS + before), 0.0f, 0);
        tubed = scan.on ? tubed + 1 : 0;
        if (scan.on) {
            const int32_t light[3] = { 0, LIGHT_OF(PHOSPHOR + now), LIGHT_OF(GLASS + now) };
            tube_pass(&t, RR_CATHODE_TUBE, TUBE + now, 0, 0, light, 0);
        }
    }
    {
        const int32_t shown[3] = { eng_scene_round(), LIGHT_OF(PHOSPHOR + now), LIGHT_OF(GLASS + now) };
        u = tube_pass(&t, RR_CATHODE_SCREEN, -1, 0, 0, shown, 0);
        if (scan.on) {
            /* with none before it, as if it had been there already */
            F->cmds[F->ncmds - 1].tex[9] = LIGHT_OF(TUBE + (tubed > 1 ? before : now));
            F->cmds[F->ncmds - 1].tex[10] = LIGHT_OF(TUBE + now);
            u->f[5][0] = (float)(scan.end - scan.step);
            u->f[5][1] = (float)scan.end;
            u->f[5][2] = 1.0f;
        }
    }
}

/* the picture after one it showed is not: the next has nothing on the phosphor */
static void stop(void)
{
    shape[0] = shape[1] = 0;
    tubed = 0;
    scan_reset();
}

static void start(void)
{
    turn = 0;
    steady = getenv("RR_STEADY") != NULL;
    before_at = 0;
    stop();
}

const eng_picture_shader eng_cathode = { "Cathode", 1, start, plan, show, stop };
