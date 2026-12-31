/* compose.c: the engine's standard picture as native draws on the renderer
 * (rr.h), at the window's resolution. Each capability a game calls becomes
 * geometry and GPU state:
 *
 *   tile layers   a rectangle for each stretch of tiles of one class (kept
 *                 when the game writes the tile: blank, solid or mixed) and
 *                 priority the screen shows, found in the map here; the
 *                 fragment stage finds each pixel's tile. The solid ones
 *                 (tiles_solid) reject nothing, so the GPU skips what they
 *                 hide; the mixed (tiles); blank ones are not drawn. A layer
 *                 whose columns move on their own (offset-per-tile), or of
 *                 very many stretches, is drawn whole, once a priority
 *   mosaic        a rectangle for each priority, each block of the one texel
 *                 it shows (blocks)
 *   Mode 7        a quad textured through the matrix (mode7), from a plane drawn
 *                 into a texture from its map and tiles when they change
 *                 (plane); where it is smaller than its texels, the plane in
 *                 colour with its smaller levels, filtered (tint)
 *   sprites       an instance for each, in pieces where the limits or the wrap
 *                 cut it (sprites); the first sprite in priority order that
 *                 shows a pixel keeps it: a stencil bit
 *   images        a quad (image); draw lists: their own triangles, and lines
 *                 as quads a list pixel wide (list, lines)
 *   priorities    depth and the depth test, the screen's draws front to back
 *   windows       stencil bits, set from rectangles made from the window edges
 *   by line       strips: the rows (and columns) where a capability's values
 *                 are the same are drawn together, with those values; a draw
 *                 list's or the sprites' strips of one state are drawn once,
 *                 kept to them by a stencil bit
 *   colour maths  done where a layer's colour is written (maths.glsl): on its
 *                 own pixel and what the other screen shows there (the sub
 *                 screen, or on a hires row's even half-columns the main
 *                 alone), each drawn into a target of its own before the main
 *                 screen when the maths need it; a draw has one set of the
 *                 settings, the colour window read from a bit table
 *   the picture   one pass into the window: the main screen, the black outside
 *                 the part shown, the overlays; a draw list with fewer samples
 *                 than that pass has, or a depth of its own, is drawn first
 *                 into a side target of its own and placed where its layer is;
 *                 but one reversed list with a depth of its own on the main
 *                 screen alone is drawn first in that pass (inpass_list)
 *   hires         the sub screen in the main's even half-columns: a stencil
 *                 bit; the first half-column black, drawn nearest
 *   lists alone   (6.25) none of the above: the game's lists into the window one after another, each with the whole of
 *                 the depth, cleared between them (lists_picture)
 *   whole dots    a picture whose every layer and sprite lies on whole dots
 *                 is drawn dot for dot at its own size, one sample a pixel,
 *                 and enlarged into the window by one draw (dots): what it
 *                 costs does not grow with its layers times the window
 *   between dots  and one whose layers lie by parts of a dot is drawn once for
 *                 each part of a dot that differs, a pixel a dot, and the
 *                 window made of those (cells_plan, image_cells)
 *   interlace     drawn progressive: every picture has all its rows, both of
 *                 what the console showed as two fields, and none is kept
 *                 from the picture before
 *
 * Pixels texels cover are drawn whole; only the pixel an edge falls in is
 * mixed (common.glsl, and the samples at geometry's edges). Nothing of a layer
 * is worked out per pixel but the texels the pixel shows. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "host.h"
#include "picture.h"
#include "picture_shader.h"
#include "shaders/programs.h"

static rr_frame *F;
static const eng_picture *P;
static uint32_t rows_at;        /* each row's palette versions in the frame's words (common.glsl row_palette) */
/* A picture shader's raster of a row a line, where some of the scene lies between lines (eng_scene_stretches). A line is then a few
   stretches, each the same all through, and as many as what lies in that part of the picture makes of it: the first piece is all of
   the picture, with its layers alone, and each other a rectangle of it with sprites between dots in it, none over another. A piece is
   drawn once for each of its stretches (its rows at that height in the lines), one drawing below another in the raster */
#define AREAS 12
typedef struct { int dots[4]; eng_piece of; float at[ENG_STRETCHES], ends[ENG_STRETCHES]; } Area;   /* the middle of each stretch, and its end */
static Area areas[AREAS + 1];
static int nareas;         /* 0: the raster is one drawing */
static int stacked;         /* the drawings the raster has room for */
static int apart;           /* the first is not drawn on the raster, but a pixel a dot (DOTS_MAIN): */
static float beside_at[4];  /* the middle of each of: */
static eng_across beside;   /* once for each stretch of a dot along the line, as its layers make them, in each stretch of the lines */
static int raster_points;       /* the raster is of single texels, many to a dot (eng_scene_points) */
static int raster_w, raster_h;  /* the size the scene is drawn at for a picture shader (eng_scene_raster); 0 the window's */
static int32_t sub_tex;         /* the texture the colour maths read the sub screen from (dots_picture has one of its own) */
static uint32_t win_at;         /* the colour window's bit table in the frame's words (maths.glsl); its first word is stored in the word before the rows table */

static void *grow(void *p, size_t *cap, size_t want, size_t size)
{
    size_t c;
    void *n;
    if (want <= *cap)
        return p;
    c = *cap ? *cap : 256;
    while (c < want)
        c *= 2;
    if (!(n = realloc(p, c * size))) {
        eng_report("nativeshvc", "no memory for %zu items", c);
        exit(70);
    }
    *cap = c;
    return n;
}

/* ---- the frame ---- */
static uint32_t words(size_t n)
{
    size_t at = F->data_words;
    F->data = (uint32_t *)grow(F->data, &F->data_cap, at + n, 4);
    F->data_words = at + n;
    return (uint32_t)at;
}

static void wordf(uint32_t at, float v) { memcpy(&F->data[at], &v, 4); }

/* a draw, its uniforms returned in *u (valid until the next draw) */
static rr_cmd *draw(int program, rr_uniform **u)
{
    rr_cmd *c;
    F->cmds = (rr_cmd *)grow(F->cmds, &F->cap_cmds, F->ncmds + 1, sizeof *F->cmds);
    F->uniforms = (rr_uniform *)grow(F->uniforms, &F->cap_uniforms, F->nuniforms + 1, sizeof *F->uniforms);
    c = &F->cmds[F->ncmds++];
    memset(c, 0, sizeof *c);
    c->program = (uint8_t)program;
    c->blend = RR_BLEND_REPLACE;
    c->space = RR_SPACE_VIEW;
    c->uniform = (uint32_t)F->nuniforms;
    c->vertices = 6;
    c->instances = 1;
    *u = &F->uniforms[F->nuniforms++];
    memset(*u, 0, sizeof **u);
    (*u)->f[1][0] = (float)P->w;
    (*u)->f[1][1] = (float)P->h;
    (*u)->i[7][3] = (int32_t)rows_at;
    return c;
}

static void rect_of(rr_uniform *u, float x0, float y0, float x1, float y1)
{
    u->f[2][0] = x0;
    u->f[2][1] = y0;
    u->f[2][2] = x1;
    u->f[2][3] = y1;
}

static void pass_begin(int target, uint32_t texture)
{
    rr_pass *p;
    F->passes = (rr_pass *)grow(F->passes, &F->cap_passes, F->npasses + 1, sizeof *F->passes);
    p = &F->passes[F->npasses++];
    memset(p, 0, sizeof *p);
    p->target = (uint8_t)target;
    p->texture = texture;
    p->first = F->ncmds;
}

static void pass_end(void) { F->passes[F->npasses - 1].count = F->ncmds - F->passes[F->npasses - 1].first; }

/* rectangles for one fill draw, gathered */
static float *rects;
static size_t nrects, cap_rects;

static void rect_add(float x0, float y0, float x1, float y1)
{
    rects = (float *)grow(rects, &cap_rects, (nrects + 1) * 4, 4);
    rects[nrects * 4] = x0;
    rects[nrects * 4 + 1] = y0;
    rects[nrects * 4 + 2] = x1;
    rects[nrects * 4 + 3] = y1;
    nrects++;
}

/* the gathered rectangles as one draw of program (P_FILL, P_FIELD), or none */
static rr_cmd *rects_draw(int program, rr_uniform **u)
{
    uint32_t at;
    rr_cmd *c;
    if (!nrects)
        return NULL;
    at = words(nrects * 4);
    memcpy(&F->data[at], rects, nrects * 16);
    c = draw(program, u);
    (*u)->i[0][0] = (int32_t)at;
    c->instances = (uint32_t)nrects;
    nrects = 0;
    return c;
}

static rr_cmd *fill_rects(rr_uniform **u) { return rects_draw(P_FILL, u); }

static rr_cmd *fill(float x0, float y0, float x1, float y1, rr_uniform **u)
{
    rect_add(x0, y0, x1, y1);
    return fill_rects(u);
}

/* ---- the console's rules, as values ---- */
static const uint8_t bpp_of[8][4] = {
    { 2, 2, 2, 2 }, { 4, 4, 2, 0 }, { 4, 4, 0, 0 }, { 8, 4, 0, 0 }, { 8, 2, 0, 0 }, { 4, 2, 0, 0 }, { 4, 0, 0, 0 }, { 8, 0, 0, 0 }
};

/* priority: higher in front */
static int zbg(const eng_state *s, int n, int prio)
{
    int mode = s->m;
    if (mode == 0)
        return n == 0 ? (prio ? 11 : 8) : n == 1 ? (prio ? 10 : 7) : n == 2 ? (prio ? 5 : 2) : (prio ? 4 : 1);
    if (mode == 1) {
        if (n == 0)
            return prio ? 9 : 6;
        if (n == 1)
            return prio ? 8 : 5;
        return prio ? (s->b3 ? 11 : 3) : 1;
    }
    if (mode == 7)
        return n == 0 ? 3 : (prio ? 5 : 1);
    return n == 0 ? (prio ? 7 : 3) : (prio ? 5 : 1);
}

/* where a layer's draw list lies: as its cells of priority 0, or of 1 (draw_list_place, 6.38) */
static int zlist(const eng_state *s, int n) { return zbg(s, n, s->l[n].draw_list_place == NSHVC_LIST_FRONT); }

static int zobj(int mode, int prio)
{
    if (mode == 0)
        return 3 + 3 * prio;
    if (mode == 1)
        return prio == 0 ? 2 : prio == 1 ? 4 : prio == 2 ? 7 : 10;
    if (mode == 7)
        return prio == 0 ? 2 : prio == 1 ? 4 : prio == 2 ? 6 : 7;
    return 2 + 2 * prio;
}

/* priority z as depth: the backdrop (0) farthest, at 1; or in a pass whose depth is reversed (greater, 6.21: a list drawn
   in it with a depth of its own, inpass_list), nearer greater: the backdrop at 0. The same levels either way, exact */
static int greater;
static float depth_of(int z) { return greater ? (float)z / 16.0f : (float)(16 - z) / 16.0f; }
/* the nearest depth there is */
static float depth_nearest(void) { return greater ? 1.0f : 0.0f; }

static int hires_of(const eng_state *s) { return s->hires || s->m == 5 || s->m == 6; }
static int maths_of(const eng_state *s) { return (s->b.layers & 63) != 0; }
/* a sub screen that shows only its backdrop, which is the fixed colour: every pixel of it reads as transparent, so the
   maths take the fixed colour there and do not halve (maths.glsl), which is the fixed colour's own maths with no halving.
   Its draws are then made so, and it is not drawn: a window-sized multisampled target, its clear and resolve, saved
   each picture. Not on a hires row, whose even half-columns read the aux target and the sub screen one dot back */
static int sub_bare(const eng_state *s)
{
    int n;
    if (hires_of(s) || s->sprites_sub)
        return 0;
    for (n = 0; n < 4; n++)
        if (s->l[n].enabled_sub)
            return 0;
    return 1;
}
/* the fixed colour in place of the sub screen: as asked, or for a bare sub screen */
static int fixed_of(const eng_state *s) { return s->b.use_fixed || sub_bare(s); }
static int need_sub(const eng_state *s) { return !s->blank && maths_of(s) && !fixed_of(s); }
/* the main screen alone is read on a hires row for the even half-columns' partners and flags, so also with the fixed colour */
static int need_aux(const eng_state *s) { return !s->blank && maths_of(s) && hires_of(s); }

static void colour_of(uint32_t bgra, float *c)
{
    c[0] = (float)((bgra >> 16) & 255) / 255.0f;
    c[1] = (float)((bgra >> 8) & 255) / 255.0f;
    c[2] = (float)(bgra & 255) / 255.0f;
}

static uint32_t pal0(const eng_state *s) { return P->palettes[(size_t)s->pal * 256]; }

/* ---- views: a screen drawn into a target ---- */
enum {
    V_MAIN,     /* the main screen, into the frame (odd half-columns on a hires row) */
    V_SUBM,     /* the sub screen, into the frame's even half-columns on a hires row */
    V_SUB,      /* the sub screen, into extra target 0, for the colour maths */
    V_WHO,      /* the main screen, for a picture shader: its colours without the maths, and as its alpha the layer each dot shows, from 1, in eighths */
    V_AUX       /* the main screen, into extra target 1: on a hires row an even half-column's partner and flag (alpha: whether its layer takes part in the maths) */
};

typedef struct { int view, n; } Ctx;

static int sub_screen(int v) { return v == V_SUBM || v == V_SUB; }
static int in_frame(int v) { return v == V_MAIN || v == V_SUBM; }

static int view_on(int v, const eng_state *s)
{
    if (s->blank)
        return 0;
    switch (v) {
    case V_MAIN: return 1;
    case V_SUBM: return hires_of(s);
    case V_SUB: return need_sub(s);
    case V_WHO: return 1;
    default: return need_aux(s);
    }
}

static int enabled(const nshvc_layer *l, int v) { return sub_screen(v) ? l->enabled_sub != 0 : l->enabled_main != 0; }

/* the alpha a layer (0-3 BG, 4 sprites, 5 backdrop) writes: in the frame and
   in the aux target, 1 if it takes part in the colour maths (the aux's is read
   for a hires row's even half-columns); in the sub screen's, 1, that a layer
   is there */
static int noting;      /* the main screen is being drawn with the layer each dot shows as its alpha, as V_WHO has it (maths.glsl nshvc_noted) */
static float flag_of(int v, const eng_state *s, int bit)
{
    if (v == V_SUB)
        return 1.0f;
    if (v == V_WHO)
        return (float)(bit + 1) / 8.0f;
    return ((s->b.layers >> bit) & 1 ? 1.0f : 0.0f) + (noting && v == V_MAIN ? (float)(bit + 1) / 16.0f : 0.0f);
}

/* ---- the colour maths and the palette, as a draw's settings ---- */

/* whether the colour window's regions (the clip, the prevent) are read for state s */
static int uses_cwin(const eng_state *s)
{
    int clip = s->b.clip & 3, prevent = s->b.prevent & 3;
    if (s->blank)
        return 0;
    return clip == 1 || clip == 2 || (maths_of(s) && (prevent == 1 || prevent == 2));
}

/* a draw's colour settings on view v for state s, as the bits 0-14 maths.glsl
   reads (0 for a draw that is no main screen's) */
static int32_t colour_word(int v, const eng_state *s)
{
    const nshvc_blend *b = &s->b;
    int maths = maths_of(s);
    if (!in_frame(v) || s->blank)
        return 0;
    /* a bare sub screen's maths: the fixed colour, not halved (sub_bare) */
    int bare = !b->use_fixed && sub_bare(s);
    return 1 | (maths && b->subtract) << 1 | (maths && b->half && !bare) << 2 | (maths && fixed_of(s)) << 3 | maths << 4 | (b->clip & 3) << 5 |
           (maths ? (b->prevent & 3) : 0) << 7 | (15 - (s->bright & 15)) << 9 | (v == V_SUBM) << 13 | uses_cwin(s) << 14 | (hires_of(s) != 0) << 15 |
           ((s->bright & 15) < 15 ? s->bright_sub & 255 : 0) << 16;
}

/* the fixed colour a draw's maths reads, 15-bit BGR; 0x8000 where it fades from row to row (fade_table), and 0x10000 times the
   set of rows it is in */
static int32_t colour_fixed(int v, const eng_state *s)
{
    return !in_frame(v) || s->blank || !maths_of(s) ? 0 : s->fade ? 0x8000 + (s->fade - 1) * 0x10000 : (int32_t)(s->b.fixed_bgr15 & 0x7FFF);
}

/* whether two states have the same colour settings on view v */
static int colour_same(int v, const eng_state *a, const eng_state *b)
{
    return colour_word(v, a) == colour_word(v, b) && colour_fixed(v, a) == colour_fixed(v, b);
}

/* a draw's colour maths: its settings, and the other screen's texture where
   it reads one (the sub screen, or on a hires row's even half-columns the aux) */
static void colour_set(rr_uniform *u, rr_cmd *d, int v, const eng_state *s)
{
    u->f[1][2] = (float)colour_word(v, s);     /* small whole numbers, exact as floats */
    u->f[1][3] = (float)colour_fixed(v, s);
    if (in_frame(v) && !s->blank && maths_of(s)) {
        if (v == V_SUBM)
            d->tex[10] = RR_TEX_EXTRA1;     /* the previous dot's main pixel and flag */
        if (!fixed_of(s))
            d->tex[9] = sub_tex;      /* the sub screen: the partner, or the previous dot's transparency */
    }
}

/* the palette version every pixel of the rectangle shows, as its rows have
   it (common.glsl row_palette: a row's first part from its left edge, its
   last to its right); -1 where more than one */
static int pal_over(int x0, int y0, int x1, int y1)
{
    int r, pal = -1;
    if (y0 < 0) y0 = 0;
    if (y1 > P->h) y1 = P->h;
    for (r = y0; r < y1; r++) {
        const eng_row *row = &P->rows[r];
        uint32_t i;
        for (i = 0; i < row->count; i++) {
            const eng_part *pt = &P->parts[row->first + i];
            int p;
            if ((i + 1 < row->count && P->parts[row->first + i + 1].x0 <= x0) || (i > 0 && pt->x0 >= x1))
                continue;
            p = P->states[pt->state].pal;
            if (pal >= 0 && p != pal)
                return -1;
            pal = p;
        }
    }
    return pal;
}

/* the palette version of a draw over the rectangle, where it is one (u.i[7].x, one more than the version; 0: by row) */
static void pal_set(rr_uniform *u, int x0, int y0, int x1, int y1)
{
    int p = pal_over(x0, y0, x1, y1);
    u->i[7][0] = p >= 0 ? p + 1 : 0;
}

static int peeling;     /* the scene is being drawn without the layer each dot shows: the stencil keeps every layer from its own dots */

/* whether layer L (0-4) is hidden inside its window on this view's screen */
static int windowed(const eng_state *s, int L, int v)
{
    int on = sub_screen(v) ? s->w.mask_sub[L] : s->w.mask_main[L];
    return on && (s->w.layer_use[L] & (NSHVC_WIN1 | NSHVC_WIN2));
}

/* whether some of layer L is kept from a view by the stencil */
static int masked(const eng_state *s, int L, int v) { return peeling || windowed(s, L, v); }

/* the stencil test for a draw of layer L (-1 none) on a view */
static void stencil_of(rr_cmd *c, int v, const eng_state *s, int L)
{
    uint8_t rm = 0, ref = 0;
    if (in_frame(v) && hires_of(s)) {
        rm |= SB_STRIPE;
        if (v == V_SUBM)
            ref |= SB_STRIPE;
    }
    if (L >= 0 && masked(s, L, v))
        rm |= (uint8_t)(SB_LAYER0 << L);
    c->stencil = rm ? RR_STENCIL_EQUAL : RR_STENCIL_OFF;
    c->read_mask = rm;
    c->ref = ref;
}

/* a layer kept to the original's 256 x lines: the rectangle cut; 0 when empty */
static int clip_layer(int L, int *x0, int *y0, int *x1, int *y1)
{
    if (!P->limits.layer_clip[L])
        return *x0 < *x1 && *y0 < *y1;
    if (*x0 < P->ox) *x0 = P->ox;
    if (*x1 > P->ox + 256) *x1 = P->ox + 256;
    if (*y0 < P->oy) *y0 = P->oy;
    if (*y1 > P->oy + P->lines) *y1 = P->oy + P->lines;
    return *x0 < *x1 && *y0 < *y1;
}

/* ---- strips ---- */
/* an eq holds between a state and itself (every one compares whole numbers the state makes), so a part of the same
   state as its neighbour's is not compared */
typedef int (*eq_fn)(const Ctx *c, const eng_state *a, const eng_state *b);
typedef void (*emit_fn)(const Ctx *c, const eng_state *s, int x0, int y0, int x1, int y1);
typedef struct { int x0, x1, y0; const eng_state *s; } Seg;
static Seg *open_s, *cur_s;
static size_t cap_open, cap_cur;

/* by row, 1 where its parts (their columns and states) are the row above's, made once a picture (rows_mark). Such a
   row makes what the row above made, so where a pass over the rows (strips, window_rects) carries its open
   rectangles on through the row above it carries them through this one too: the pass skips it */
static uint8_t *row_same;
static size_t cap_row_same;

static void rows_mark(void)
{
    int r;
    row_same = (uint8_t *)grow(row_same, &cap_row_same, (size_t)P->h + 1, 1);
    for (r = 0; r < P->h; r++) {
        const eng_row *a = &P->rows[r], *b = &P->rows[r > 0 ? r - 1 : 0];
        uint32_t i;
        int same = r > 0 && a->count == b->count;
        for (i = 0; same && i < a->count; i++)
            same = P->parts[a->first + i].x0 == P->parts[b->first + i].x0 && P->parts[a->first + i].state == P->parts[b->first + i].state;
        row_same[r] = (uint8_t)same;
    }
}

/* the picture's rows in rectangles where eq holds for neighbouring parts and
   rows, emit called for each with its state */
static void strips(const Ctx *c, eq_fn eq, emit_fn emit)
{
    size_t nopen = 0, ncur, k;
    int r;
    for (r = 0; r <= P->h; r++) {
        int same;
        if (r < P->h && row_same[r])
            continue;
        ncur = 0;
        if (r < P->h) {
            const eng_row *row = &P->rows[r];
            uint32_t i;
            for (i = 0; i < row->count; i++) {
                const eng_part *pt = &P->parts[row->first + i];
                const eng_state *s = &P->states[pt->state];
                int x0 = pt->x0, x1 = i + 1 < row->count ? P->parts[row->first + i + 1].x0 : P->w;
                if (x0 < 0) x0 = 0;
                if (x1 > P->w) x1 = P->w;
                if (x1 <= x0)
                    continue;
                if (ncur && cur_s[ncur - 1].x1 == x0 && (cur_s[ncur - 1].s == s || eq(c, cur_s[ncur - 1].s, s))) {
                    cur_s[ncur - 1].x1 = x1;
                    continue;
                }
                cur_s = (Seg *)grow(cur_s, &cap_cur, ncur + 1, sizeof *cur_s);
                cur_s[ncur].x0 = x0;
                cur_s[ncur].x1 = x1;
                cur_s[ncur].s = s;
                ncur++;
            }
        }
        same = r < P->h && ncur == nopen;
        for (k = 0; same && k < ncur; k++)
            same = cur_s[k].x0 == open_s[k].x0 && cur_s[k].x1 == open_s[k].x1 && (open_s[k].s == cur_s[k].s || eq(c, open_s[k].s, cur_s[k].s));
        if (same)
            continue;
        for (k = 0; k < nopen; k++)
            emit(c, open_s[k].s, open_s[k].x0, open_s[k].y0, open_s[k].x1, r);
        open_s = (Seg *)grow(open_s, &cap_open, ncur + 1, sizeof *open_s);
        for (k = 0; k < ncur; k++) {
            open_s[k] = cur_s[k];
            open_s[k].y0 = r;
        }
        nopen = ncur;
    }
}

/* ---- groups: the strips of one state, drawn once ---- */
typedef struct { const eng_state *s; int x0, y0, x1, y1, done; } Strip;
static Strip *gs;
static size_t ngs, cap_gs;

static void gather(const eng_state *st, int x0, int y0, int x1, int y1)
{
    gs = (Strip *)grow(gs, &cap_gs, ngs + 1, sizeof *gs);
    gs[ngs].s = st;
    gs[ngs].x0 = x0;
    gs[ngs].y0 = y0;
    gs[ngs].x1 = x1;
    gs[ngs].y1 = y1;
    gs[ngs].done = 0;
    ngs++;
}

/* the gathered strips, in sets that eq holds between: each set drawn once by
   fn, kept to the set's strips by the stencil's SB_GROUP bit, set over them
   before and cleared after; box their bounds */
typedef void (*group_fn)(const Ctx *c, const eng_state *s, const float *box);
static void groups(const Ctx *c, eq_fn eq, group_fn fn)
{
    size_t i, j;
    for (i = 0; i < ngs; i++) {
        float box[4];
        size_t n;
        uint32_t at;
        rr_uniform *u;
        rr_cmd *d;
        if (gs[i].done)
            continue;
        box[0] = (float)gs[i].x0;
        box[1] = (float)gs[i].y0;
        box[2] = (float)gs[i].x1;
        box[3] = (float)gs[i].y1;
        nrects = 0;
        for (j = i; j < ngs; j++) {
            if (gs[j].done || (gs[i].s != gs[j].s && !eq(c, gs[i].s, gs[j].s)))
                continue;
            gs[j].done = 1;
            rect_add((float)gs[j].x0, (float)gs[j].y0, (float)gs[j].x1, (float)gs[j].y1);
            if ((float)gs[j].x0 < box[0]) box[0] = (float)gs[j].x0;
            if ((float)gs[j].y0 < box[1]) box[1] = (float)gs[j].y0;
            if ((float)gs[j].x1 > box[2]) box[2] = (float)gs[j].x1;
            if ((float)gs[j].y1 > box[3]) box[3] = (float)gs[j].y1;
        }
        n = nrects;
        d = fill_rects(&u);
        at = (uint32_t)u->i[0][0];
        d->blend = RR_BLEND_NOCOLOUR;
        d->stencil = RR_STENCIL_SET;
        d->write_mask = SB_GROUP;
        d->ref = 0xFF;
        fn(c, gs[i].s, box);
        d = draw(P_FILL, &u);
        u->i[0][0] = (int32_t)at;
        d->instances = (uint32_t)n;
        d->blend = RR_BLEND_NOCOLOUR;
        d->stencil = RR_STENCIL_SET;
        d->write_mask = SB_GROUP;
        d->ref = 0;
    }
    ngs = 0;
}

/* a draw kept to its group's strips */
static void in_group(rr_cmd *d)
{
    d->stencil = d->stencil == RR_STENCIL_OFF ? RR_STENCIL_EQUAL : d->stencil;
    d->read_mask |= SB_GROUP;
    d->ref |= SB_GROUP;
}

/* ---- windows: stencil bits ---- */

/* whether column x is inside the windows `use` names */
static int inside(const nshvc_windows *w, int use, int x)
{
    int e1 = use & NSHVC_WIN1, e2 = use & NSHVC_WIN2, logic = (use >> 4) & 3, w1, w2;
    if (!e1 && !e2)
        return 0;
    w1 = x >= w->w[0].left && x <= w->w[0].right;
    w2 = x >= w->w[1].left && x <= w->w[1].right;
    if (use & NSHVC_WIN1_INVERT)
        w1 ^= 1;
    if (use & NSHVC_WIN2_INVERT)
        w2 ^= 1;
    if (e1 && !e2)
        return w1;
    if (e2 && !e1)
        return w2;
    if (logic == 0)
        return w1 | w2;
    if (logic == 1)
        return w1 & w2;
    if (logic == 2)
        return w1 ^ w2;
    return !(w1 ^ w2);
}

typedef struct { int x0, x1, y0; } Span;
static Span *wopen, *wcur;
static size_t cap_wopen, cap_wcur;

static int cmp_int(const void *a, const void *b) { return *(const int *)a - *(const int *)b; }

/* the columns inside window use `use` (layer_use[L]) on each row, as rectangles, gathered */
static void window_rects(int L)
{
    size_t nopen = 0, ncur, k;
    int r;
    for (r = 0; r <= P->h; r++) {
        int same;
        if (r < P->h && row_same[r])
            continue;
        ncur = 0;
        if (r < P->h) {
            const eng_row *row = &P->rows[r];
            uint32_t i;
            for (i = 0; i < row->count; i++) {
                const eng_part *pt = &P->parts[row->first + i];
                const eng_state *s = &P->states[pt->state];
                int x0 = pt->x0, x1 = i + 1 < row->count ? P->parts[row->first + i + 1].x0 : P->w, b[6], nb = 0, j;
                if (x0 < 0) x0 = 0;
                if (x1 > P->w) x1 = P->w;
                if (x1 <= x0 || !(s->w.layer_use[L] & (NSHVC_WIN1 | NSHVC_WIN2)) || (peeling && !windowed(s, L, V_MAIN)))
                    continue;
                /* where the windows' edges fall in this part, then each run between */
                b[nb++] = x0;
                if (s->w.w[0].left > x0 && s->w.w[0].left < x1) b[nb++] = s->w.w[0].left;
                if (s->w.w[0].right + 1 > x0 && s->w.w[0].right + 1 < x1) b[nb++] = s->w.w[0].right + 1;
                if (s->w.w[1].left > x0 && s->w.w[1].left < x1) b[nb++] = s->w.w[1].left;
                if (s->w.w[1].right + 1 > x0 && s->w.w[1].right + 1 < x1) b[nb++] = s->w.w[1].right + 1;
                qsort(b, (size_t)nb, sizeof *b, cmp_int);
                b[nb] = x1;
                for (j = 0; j < nb; j++) {
                    if (b[j + 1] <= b[j] || !inside(&s->w, s->w.layer_use[L], b[j]))
                        continue;
                    if (ncur && wcur[ncur - 1].x1 == b[j]) {
                        wcur[ncur - 1].x1 = b[j + 1];
                        continue;
                    }
                    wcur = (Span *)grow(wcur, &cap_wcur, ncur + 1, sizeof *wcur);
                    wcur[ncur].x0 = b[j];
                    wcur[ncur].x1 = b[j + 1];
                    ncur++;
                }
            }
        }
        same = r < P->h && ncur == nopen;
        for (k = 0; same && k < ncur; k++)
            same = wcur[k].x0 == wopen[k].x0 && wcur[k].x1 == wopen[k].x1;
        if (same)
            continue;
        for (k = 0; k < nopen; k++)
            rect_add((float)wopen[k].x0, (float)wopen[k].y0, (float)wopen[k].x1, (float)r);
        wopen = (Span *)grow(wopen, &cap_wopen, ncur + 1, sizeof *wopen);
        for (k = 0; k < ncur; k++) {
            wopen[k] = wcur[k];
            wopen[k].y0 = r;
        }
        nopen = ncur;
    }
}

/* stencil bit `bit` set inside the windows of L (0-4 layers, 5 colour) */
static void window_bits(int L, int bit)
{
    rr_uniform *u;
    rr_cmd *c;
    window_rects(L);
    if (!(c = fill_rects(&u)))
        return;
    c->blend = RR_BLEND_NOCOLOUR;
    c->stencil = RR_STENCIL_SET;
    c->write_mask = (uint8_t)bit;
    c->ref = 0xFF;
}

/* ---- the hires rows' even half-columns: a stencil bit ---- */
static int eq_hires(const Ctx *c, const eng_state *a, const eng_state *b) { (void)c; return hires_of(a) == hires_of(b) && a->blank == b->blank; }

static void emit_stripes(const Ctx *c, const eng_state *s, int x0, int y0, int x1, int y1)
{
    int x;
    (void)c;
    if (!hires_of(s) || s->blank)
        return;
    for (x = x0; x < x1; x++)
        rect_add((float)x, (float)y0, (float)x + 0.5f, (float)y1);
}

/* ---- the backdrop ---- */
static uint32_t backdrop_colour(int v, const eng_state *s)
{
    /* the main screen's backdrop is palette colour 0 (the aux target holds the main screen: the partner a hires row's
       even half-column takes is its colour, backdrop included); the sub screen's is the fixed colour */
    if (in_frame(v) || v == V_AUX)
        return pal0(s);
    {
        uint32_t f = s->b.fixed_bgr15, r = f & 31, g = (f >> 5) & 31, b = (f >> 10) & 31;
        return (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
    }
}

static int eq_backdrop(const Ctx *c, const eng_state *a, const eng_state *b)
{
    int v = c->view, on = view_on(v, a);
    if (on != view_on(v, b))
        return 0;
    if (!on)
        return 1;
    return hires_of(a) == hires_of(b) && backdrop_colour(v, a) == backdrop_colour(v, b) && flag_of(v, a, 5) == flag_of(v, b, 5) &&
           colour_same(v, a, b);
}

static void emit_backdrop(const Ctx *c, const eng_state *s, int x0, int y0, int x1, int y1)
{
    rr_uniform *u;
    rr_cmd *d;
    int v = c->view;
    if (!view_on(v, s))
        return;
    d = fill((float)x0, (float)y0, (float)x1, (float)y1, &u);
    colour_of(backdrop_colour(v, s), u->f[3]);
    u->f[3][3] = v == V_SUB ? 0.0f : flag_of(v, s, 5);     /* the sub screen's backdrop is no layer */
    u->f[4][0] = depth_of(0);
    colour_set(u, d, v, s);
    d->depth = RR_DEPTH_LEQUAL;
    stencil_of(d, v, s, -1);
}

/* ---- tile layers, images and draw lists ---- */
enum { K_NONE, K_TILES, K_IMAGE, K_LIST };

static int kind_of(const eng_state *s, int n)
{
    const nshvc_layer *a = &s->l[n];
    if (a->image.id && a->image.id < eng_nimages)
        return K_IMAGE;
    if (a->draw_list.id && a->draw_list_place != NSHVC_LIST_OFF && a->draw_list.id < eng_nlists && eng_lists_of[a->draw_list.id].w)
        return K_LIST;
    if (a->tiles.id && a->tiles.id < eng_ntiles && a->map.id && a->map.id < eng_nmaps && bpp_of[s->m][n])
        return K_TILES;
    return K_NONE;
}

static int bg_on(int v, const eng_state *s, int n) { return view_on(v, s) && s->m != 7 && enabled(&s->l[n], v) && kind_of(s, n) != K_NONE; }

/* offset-per-tile: on for BG1 and BG2 with its map and BG3's (or with a table of its own, 6.14), on lines in a mode
   that has it (2, 4 and 6, as the console's; a line changed to another mode draws the layer as that mode does, without
   the offsets) */
static int opt_on(const eng_state *s, int n)
{
    const nshvc_layer *a = &s->l[n];
    return n < 2 && (s->m == 2 || s->m == 4 || s->m == 6) && a->offset_per_tile.id && a->offset_per_tile.id < eng_nmaps &&
           (a->offset_per_tile_own || (s->l[2].map.id && s->l[2].map.id < eng_nmaps));
}

static int eq_bg(const Ctx *c, const eng_state *a, const eng_state *b)
{
    int v = c->view, n = c->n, on = bg_on(v, a, n), k;
    const nshvc_layer *p = &a->l[n], *q = &b->l[n];
    if (on != bg_on(v, b, n))
        return 0;
    if (!on)
        return 1;
    /* the plain fields first, the derived ones after: a pure test either way */
    if (a->m != b->m || a->b3 != b->b3)
        return 0;
    k = kind_of(a, n);
    if ((k == K_LIST && (p->draw_list.id != q->draw_list.id || p->draw_list_place != q->draw_list_place)) || (k == K_IMAGE && p->image.id != q->image.id))
        return 0;
    if (k == K_TILES &&
        (p->tiles.id != q->tiles.id || p->map.id != q->map.id || (p->tile_size == 16) != (q->tile_size == 16) || p->scroll_x != q->scroll_x ||
         p->scroll_y != q->scroll_y || p->scroll_x_sub != q->scroll_x_sub || p->scroll_y_sub != q->scroll_y_sub || p->wrap != q->wrap ||
         p->direct_colour != q->direct_colour ||
         (p->mosaic > 1 ? p->mosaic : 1) != (q->mosaic > 1 ? q->mosaic : 1) || (p->mosaic > 1 && a->anchor[n] != b->anchor[n])))
        return 0;
    if (k != kind_of(b, n) || hires_of(a) != hires_of(b) || flag_of(v, a, n) != flag_of(v, b, n) || masked(a, n, v) != masked(b, n, v) ||
        !colour_same(v, a, b))
        return 0;
    /* the palette's version splits nothing: it is read by row (row_palette) where a draw has more than one */
    if (k != K_TILES)
        return 1;
    if (opt_on(a, n) != opt_on(b, n))
        return 0;
    if (opt_on(a, n)) {
        if (p->offset_per_tile.id != q->offset_per_tile.id || p->offset_per_tile_own != q->offset_per_tile_own)
            return 0;
        return p->offset_per_tile_own ||
               (a->l[2].map.id == b->l[2].map.id && a->l[2].scroll_x == b->l[2].scroll_x && a->l[2].scroll_y == b->l[2].scroll_y);
    }
    return 1;
}

/* the fields tiles and blocks share: how screen pixels become layer pixels, the map, the tiles, offset-per-tile */
static void tile_fields(rr_uniform *u, rr_cmd *d, const eng_state *s, int n)
{
    const nshvc_layer *a = &s->l[n];
    const eng_tiles *t = &eng_tiles_of[a->tiles.id];
    const eng_map *m = &eng_maps_of[a->map.id];
    int lhires = s->m == 5 || s->m == 6, sxs = lhires ? 2 : 1, sys = lhires && P->interlace ? 2 : 1, big = a->tile_size == 16;
    int bpp = bpp_of[s->m][n];
    u->f[4][0] = (float)sxs;
    u->f[4][1] = (float)sys;
    u->f[4][2] = (float)(sxs * (a->scroll_x - P->ox));
    u->f[4][3] = (float)(sys * (1 - P->oy) + a->scroll_y);
    if (!(a->mosaic > 1)) {             /* (6.10) the scroll's fraction, where the layer is drawn: not under mosaic */
        u->f[4][2] += (float)sxs * (float)a->scroll_x_sub / 256.0f;
        u->f[4][3] += (float)a->scroll_y_sub / 256.0f;
    }
    u->i[1][0] = (int32_t)m->w;
    u->i[1][1] = (int32_t)m->h;
    u->i[1][2] = lhires || big ? 16 : 8;
    u->i[1][3] = big ? 16 : 8;
    u->i[2][0] = (int32_t)t->tpp;
    u->i[2][1] = (int32_t)t->cols;
    u->i[2][2] = a->wrap != 0;
    u->i[3][0] = bpp;
    u->i[3][1] = s->m == 0 ? n * 32 : 0;
    u->i[3][2] = bpp == 8 && a->direct_colour;
    d->tex[0] = (int32_t)P->palette_tex;
    d->tex[3] = (int32_t)t->tex;
    d->tex[4] = (int32_t)m->tex;
    if (opt_on(s, n)) {
        const eng_map *o = &eng_maps_of[a->offset_per_tile.id];
        u->i[3][3] = s->m == 4 ? 2 : 1;
        if (a->offset_per_tile_own == 2)
            u->i[3][3] |= 4;            /* (6.15) the first offset column takes an entry too: column c reads the table's c */
        if (a->offset_per_tile_own) {
            /* (6.14) a table of its own: read as BG3's map would be at scroll (0, 0), in the table's own size (the
               shaders then read row 0, row 1 and column c - 1) */
            u->i[4][0] = (int32_t)o->w;
            u->i[4][1] = (int32_t)o->h;
            u->i[4][2] = 0;
            u->i[4][3] = 0;
        } else {
            const eng_map *m3 = &eng_maps_of[s->l[2].map.id];
            u->i[4][0] = (int32_t)(m3->w < o->w ? m3->w : o->w);
            u->i[4][1] = (int32_t)(m3->h < o->h ? m3->h : o->h);
            u->i[4][2] = s->l[2].scroll_x;
            u->i[4][3] = s->l[2].scroll_y;
        }
        u->i[5][0] = 19 + n;
        u->i[5][1] = a->scroll_x;
        u->i[5][2] = a->scroll_y;
        u->i[5][3] = lhires;
        d->tex[5] = (int32_t)o->tex;
    }
    u->f[3][1] = depth_of(zbg(s, n, 0));
    u->f[3][2] = depth_of(zbg(s, n, 1));
}

static int floordiv(int a, int b) { return a >= 0 ? a / b : -((-a + b - 1) / b); }

/* What of a tile layer a rectangle shows: the stretches of tiles along each row that are of one class and one priority, a stretch
   joined to the one above it that is as wide and alike. Blank tiles are in none, so nothing is drawn where a layer is empty, and
   a solid stretch rejects nothing, so the GPU skips what it hides. Kept by priority and class: [0] solid, [1] mixed. 0: they are
   more than STRETCHES_MOST, and the layer is better drawn whole */
#define STRETCHES_MOST 512
#define STRETCH_COLS 2048
typedef struct { uint16_t c0, r0, c1, r1; } Stretch;
static Stretch stretches[2][2][STRETCHES_MOST];
static int nstretches[2][2];
static uint16_t stretch_at[2][2][STRETCH_COLS];     /* the last stretch that starts at a column */
static int stretches_find(const nshvc_layer *a, const rr_uniform *u, int c0, int r0, int cols, int rows)
{
    const eng_tiles *t = &eng_tiles_of[a->tiles.id];
    const uint32_t *map = eng_map_entries(a->map.id);
    int mw = u->i[1][0], mh = u->i[1][1], tw = u->i[1][2] / 8, th = u->i[1][3] / 8, wrap = u->i[2][2], r, c, n = 0;
    memset(nstretches, 0, sizeof nstretches);
    if (!map || cols > STRETCH_COLS || rows > 0xFFFF)
        return 0;
    for (r = 0; r < rows; r++) {
        int from = 0, was = -1;
        int ty = floordiv(r0 + r, th), sy = r0 + r - ty * th;
        if (wrap)
            ty = ((ty % mh) + mh) % mh;
        for (c = 0; c <= cols; c++) {
            int is = -1;        /* the char's priority * 2 + mixed; -1 blank, or past the row's end */
            if (c < cols) {
                int tx = floordiv(c0 + c, tw), sx = c0 + c - tx * tw;
                if (wrap)
                    tx = ((tx % mw) + mw) % mw;
                if (tx >= 0 && ty >= 0 && tx < mw && ty < mh) {
                    uint32_t e = map[(size_t)ty * (size_t)mw + (size_t)tx], tile, cls;
                    tile = (e & 0xFFFF) + (uint32_t)((e >> 20) & 1 ? tw - 1 - sx : sx) + 16u * (uint32_t)((e >> 21) & 1 ? th - 1 - sy : sy);
                    cls = tile < t->count ? (t->cls[tile >> 4] >> ((tile & 15) * 2)) & 3u : ENG_TILE_BLANK;
                    if (cls != ENG_TILE_BLANK)
                        is = (int)((e >> 19) & 1) * 2 + (cls == ENG_TILE_MIXED);
                }
            }
            if (is == was)
                continue;
            if (was >= 0) {
                Stretch *list = stretches[was >> 1][was & 1];
                int *count = &nstretches[was >> 1][was & 1], k = stretch_at[was >> 1][was & 1][from];
                if (k < *count && list[k].c0 == from && list[k].c1 == c && list[k].r1 == r) {
                    list[k].r1 = (uint16_t)(r + 1);
                } else {
                    if (++n > STRETCHES_MOST)
                        return 0;
                    k = (*count)++;
                    stretch_at[was >> 1][was & 1][from] = (uint16_t)k;
                    list[k].c0 = (uint16_t)from;
                    list[k].c1 = (uint16_t)c;
                    list[k].r0 = (uint16_t)r;
                    list[k].r1 = (uint16_t)(r + 1);
                }
            }
            from = c;
            was = is;
        }
    }
    return 1;
}

/* a tile layer over a rectangle: its stretches of solid tiles by tiles_solid, then of mixed ones by tiles, those of each priority
   a draw; or the whole rectangle for each priority. All with the same uniforms, stencil, colour settings and palette. Under
   mosaic, one draw of blocks */
static void emit_tiles(int v, const eng_state *s, int n, int x0, int y0, int x1, int y1)
{
    const nshvc_layer *a = &s->l[n];
    rr_uniform *u;
    rr_cmd *d;
    int mosaic = a->mosaic > 1 ? a->mosaic : 1;
    if (mosaic > 1) {
        int gx = P->ox, gy = P->oy + s->anchor[n];
        d = draw(P_BLOCKS, &u);
        tile_fields(u, d, s, n);
        u->f[6][0] = (float)mosaic;
        u->f[6][1] = (float)gx;
        u->f[6][2] = (float)gy;
        d->instances = 2;           /* one a priority */
    } else {
        int k, whole, c0 = 0, r0 = 0;
        rr_uniform at;
        rr_cmd to;
        memset(&at, 0, sizeof at);
        memset(&to, 0, sizeof to);
        tile_fields(&at, &to, s, n);
        whole = opt_on(s, n);
        if (!whole) {
            /* the chars the rectangle's layer pixels fall in, from the first pixel's to the last's */
            double sx = at.f[4][0], sy = at.f[4][1], ox = at.f[4][2], oy = at.f[4][3];
            c0 = (int)floor((sx * x0 + ox) / 8.0);
            r0 = (int)floor((sy * y0 + oy) / 8.0);
            whole = !stretches_find(a, &at, c0, r0, (int)ceil((sx * x1 + ox) / 8.0) - c0, (int)ceil((sy * y1 + oy) / 8.0) - r0);
        }
        for (k = 0; k < (whole ? 2 : 4); k++) {
            int mixed = whole || k >= 2, high = k & 1;
            if (!whole && !nstretches[high][mixed])
                continue;
            d = draw(mixed ? P_TILES : P_TILES_SOLID, &u);
            tile_fields(u, d, s, n);
            u->i[6][0] = whole;
            u->i[6][2] = (int32_t)eng_tiles_of[a->tiles.id].count;
            u->i[6][3] = high;
            if (!whole) {
                uint32_t w = words((size_t)nstretches[high][mixed] * 2);
                memcpy(&F->data[w], stretches[high][mixed], (size_t)nstretches[high][mixed] * sizeof(Stretch));
                u->i[0][0] = c0;
                u->i[0][1] = r0;
                u->i[6][1] = (int32_t)w;
                d->instances = (uint32_t)nstretches[high][mixed];
            }
            rect_of(u, (float)x0, (float)y0, (float)x1, (float)y1);
            u->f[3][0] = flag_of(v, s, n);
            colour_set(u, d, v, s);
            pal_set(u, x0, y0, x1, y1);
            d->depth = RR_DEPTH_LEQUAL;
            stencil_of(d, v, s, n);
        }
        return;
    }
    rect_of(u, (float)x0, (float)y0, (float)x1, (float)y1);
    u->f[3][0] = flag_of(v, s, n);
    colour_set(u, d, v, s);
    pal_set(u, x0, y0, x1, y1);
    d->depth = RR_DEPTH_LEQUAL;
    stencil_of(d, v, s, n);
}

static void emit_image(int v, const eng_state *s, int n, int x0, int y0, int x1, int y1)
{
    const eng_image *im = &eng_images_of[s->l[n].image.id];
    rr_uniform *u;
    rr_cmd *d = draw(P_IMAGE, &u);
    int rgba = im->format == NSHVC_IMAGE_RGBA;
    rect_of(u, (float)x0, (float)y0, (float)x1, (float)y1);
    u->f[3][0] = flag_of(v, s, n);
    u->f[3][1] = depth_of(zbg(s, n, 0));
    u->f[4][0] = (float)im->w / (float)P->w;
    u->f[4][1] = (float)im->h / (float)P->h;
    u->i[0][0] = (int32_t)im->w;
    u->i[0][1] = (int32_t)im->h;
    u->i[0][2] = rgba;
    d->tex[0] = (int32_t)P->palette_tex;
    d->tex[rgba ? 1 : 3] = (int32_t)im->tex;
    colour_set(u, d, v, s);
    pal_set(u, x0, y0, x1, y1);
    d->depth = RR_DEPTH_LEQUAL;
    stencil_of(d, v, s, n);
}

/* ---- lists with fewer samples than the screens: a side target each ---- */
#define LIST_SIDES 8                    /* the side targets the layers' lists have; those up to IMAGE_SIDES are the images' (image_passes) */
#define IMAGE_SIDES 16                  /* and those from there the scene's on a picture shader's raster (below) */
enum { SCENE_MAIN = IMAGE_SIDES, SCENE_SUB, SCENE_AUX, SCENE_ROUND, SCENE_OVER = SCENE_ROUND + RR_KEEPS, SUB_WIDE };
static uint8_t list_side[ENG_LISTS];    /* by list: 1 + its side target, or 0 (drawn in the screens' passes) */
static uint8_t side_samples[LIST_SIDES], side_own[LIST_SIDES];     /* side_own: 0 none, 1 a depth of its own with NEAR_0, 2 with NEAR_1 */
static uint32_t side_list[LIST_SIDES];
static int nsides;
/* (6.21) the list drawn in the main screen's pass with a depth of its own, not in a side target: 0 none. One a picture,
   reversed (NSHVC_DEPTH_NEAR_1), at the screens' samples, on one layer of the main screen alone, its rows of one group (no
   hires row, no sub screen that shows it), where the screens' depth is float. That pass's depth is then reversed too
   (greater): the list is drawn first in it, its z kept as it is but scaled by a power of two no greater than its
   priority's depth (rr_cmd.depth_max), so its order and steps are as exact as in a target of its own; the samples it
   covers, marked by a stencil bit, are then set to its priority's depth, as a placed list's are. A multisampled
   window-sized target, its clear and resolve, saved each picture */
static uint32_t inpass_list;
static int inpass_n;

/* the samples a list is drawn with: as many as asked that the device has, no more than the screens' */
static int list_samples(const eng_list *l)
{
    int n = rr_samples_at_most((int)l->samples);
    return n < rr_samples() ? n : rr_samples();
}

static int lists_in(const eng_state *s, int n) { return kind_of(s, n) == K_LIST && !s->blank && (s->l[n].enabled_main || s->l[n].enabled_sub); }

/* whether list id can be drawn in the main screen's pass (inpass_list): every state that shows it, on layer n alone, shows
   it on the main screen, on no hires row and no sub screen drawn, its settings those of the first (one group) */
static int inpass_can(uint32_t id, int n)
{
    const eng_list *l = &eng_lists_of[id];
    const eng_state *first = NULL;
    Ctx c = { V_MAIN, 0 };
    int r;
    if (!l->own || l->order != NSHVC_DEPTH_NEAR_1 || list_samples(l) < rr_samples() || !rr_depth_float() || !rr_depth_own())
        return 0;
    c.n = n;
    for (r = 0; r < P->h; r++) {
        uint32_t i;
        for (i = 0; i < P->rows[r].count; i++) {
            const eng_state *s = &P->states[P->parts[P->rows[r].first + i].state];
            int k;
            for (k = 0; k < 4; k++)
                if (lists_in(s, k) && s->l[k].draw_list.id == id && k != n)
                    return 0;
            if (!lists_in(s, n) || s->l[n].draw_list.id != id)
                continue;
            if (hires_of(s) || bg_on(V_SUB, s, n) || !bg_on(V_MAIN, s, n))
                return 0;
            if (!first)
                first = s;
            else if (!eq_bg(&c, first, s))
                return 0;
        }
    }
    return first != NULL;
}

/* the lists this picture draws with fewer samples than the screens' own, or with a depth of their own, each given a side
   target (more than LIST_SIDES: the rest said so, and drawn in the screens' passes, with the picture's depth) */
static void side_lists(void)
{
    int r, said = 0;
    memset(list_side, 0, sizeof list_side);
    nsides = 0;
    inpass_list = 0;
    for (r = 0; r < P->h; r++) {
        uint32_t i;
        for (i = 0; i < P->rows[r].count; i++) {
            const eng_state *s = &P->states[P->parts[P->rows[r].first + i].state];
            int n;
            for (n = 0; n < 4; n++) {
                uint32_t id;
                int c;
                if (!lists_in(s, n))
                    continue;
                id = s->l[n].draw_list.id;
                if (id == inpass_list)
                    continue;
                if (!inpass_list && !list_side[id] && inpass_can(id, n)) {
                    inpass_list = id;
                    inpass_n = n;
                    continue;
                }
                c = list_samples(&eng_lists_of[id]);
                int own = eng_lists_of[id].own != 0;
                if (own && !rr_depth_own()) {
                    static int said_depth;
                    if (!said_depth++)
                        eng_report("nativeshvc", "no 32-bit float depth here: a list's own depth is not made, its shared depth is used");
                    own = 0;
                }
                if (list_side[id] || (c >= rr_samples() && !own))
                    continue;
                if (nsides == LIST_SIDES) {
                    if (!said++)
                        eng_report("nativeshvc", "more than %d draw lists with fewer samples than the picture's in one picture: the rest are drawn with its", LIST_SIDES);
                    continue;
                }
                list_side[id] = (uint8_t)(1 + nsides);
                side_samples[nsides] = (uint8_t)c;
                side_own[nsides] = (uint8_t)(own ? 1 + (eng_lists_of[id].order == NSHVC_DEPTH_NEAR_1) : 0);
                side_list[nsides++] = id;
            }
        }
    }
}

/* each list's vertices in this frame's words, once: seven words a vertex */
static uint32_t list_at[ENG_LISTS], list_mw_at[ENG_LISTS];   /* and its meshes' view and instance words */
static uint8_t list_put[ENG_LISTS];

/* a list drawn into an image (side 2, image_passes): whether its target's depth is 32-bit float, kept as given, and the
   palette version its indexed images read through */
static int image_own, image_pal;

/* a list's commands over a box, for state s's layer n on view v in a screen (flagged, its stencil and group, its
   colour maths); or, with `side` 1, into its side target: raw colour, alpha 1, the depths of its own; or with `side` 2
   into a side target the size of an image it is drawn into, the same, the list's pixels covering the whole target; or
   with `side` 3 (6.25) into the window of a picture of lists alone: raw colour, a depth of its own, nearer greater */
static void list_draws(uint32_t id, const float *box, int v, const eng_state *s, int n, int side)
{
    uint32_t k;
    const eng_list *l = &eng_lists_of[id];
    float z = side ? 1.0f : depth_of(zlist(s, n));
    if (!list_put[id]) {
        size_t i;
        list_at[id] = words(l->nv * 7);
        for (i = 0; i < l->nv; i++) {
            uint32_t at = list_at[id] + (uint32_t)i * 7;
            const nshvc_vertex *p = &l->v[i];
            wordf(at, p->x);
            wordf(at + 1, p->y);
            wordf(at + 2, p->z);
            wordf(at + 3, p->w);
            wordf(at + 4, p->u);
            wordf(at + 5, p->v);
            F->data[at + 6] = p->colour;
        }
        /* an image is at the list's nearest end of z in the order the list has now: 0 for NEAR_0, 1 for NEAR_1 */
        for (i = 0; i < l->nc; i++)
            if (l->cmd[i].front) {
                uint32_t j;
                for (j = 0; j < l->cmd[i].count; j++)
                    wordf(list_at[id] + (l->cmd[i].first + j) * 7 + 2, l->order == NSHVC_DEPTH_NEAR_1 ? 1.0f : 0.0f);
            }
        if (l->nmw) {
            list_mw_at[id] = words(l->nmw);
            memcpy(&F->data[list_mw_at[id]], l->mw, l->nmw * sizeof *l->mw);
        }
        list_put[id] = 1;
    }
    for (k = 0; k < l->nc; k++) {
        const eng_list_cmd *cm = &l->cmd[k];
        rr_uniform *u;
        rr_cmd *d;
        if (cm->mesh && !eng_meshes_of[cm->mesh].count)
            continue;                   /* a mesh with no triangles written: nothing */
        d = draw(cm->mesh ? P_LIST_MESH : cm->lines ? P_LINES : P_LIST, &u);
        rect_of(u, box[0], box[1], box[2], box[3]);
        u->f[3][0] = side ? 1.0f : flag_of(v, s, n);
        memcpy(u->f[4], cm->inputs, 32);
        u->f[6][0] = (float)P->w / (float)l->w;
        u->f[6][1] = (float)P->h / (float)l->h;
        /* the list's depths within its priority's: in front of what is behind it, behind what is in front */
        if (side == 2) {
            /* an image's: its units the list's own pixels over the whole target, z over the whole range, as given in a
               float depth (nearer greater with NEAR_1: the pass's compare); else reversed for NEAR_1, nearer less */
            d->space = RR_SPACE_TARGET;
            u->f[1][0] = (float)l->w;
            u->f[1][1] = (float)l->h;
            u->f[6][0] = u->f[6][1] = 1.0f;
            u->f[6][2] = !image_own && l->order == NSHVC_DEPTH_NEAR_1 ? 1.0f : 0.0f;
            u->f[6][3] = 1.0f - u->f[6][2];
        } else if (side == 3) {
            /* the list's z over the whole range, as given with NEAR_1, turned over with NEAR_0: the pass's depth is nearer
               greater */
            u->f[6][2] = l->order == NSHVC_DEPTH_NEAR_1 ? 0.0f : 1.0f;
            u->f[6][3] = 1.0f - u->f[6][2];
        } else if (side && side_own[list_side[id] - 1]) {
            /* a depth of its own: the list's z as it is, over the whole range */
            u->f[6][2] = 0.0f;
            u->f[6][3] = 1.0f;
        } else if (!side && id == inpass_list) {
            /* drawn in the screen's pass with a depth of its own (inpass_list): its z as it is, reversed as the pass is, scaled
               by the power of two at or below its priority's depth; the samples it covers marked (SB_SPRITE: no sprite is
               drawn yet), then set to that depth (inpass_draw) */
            int e;
            u->f[6][2] = 0.0f;
            u->f[6][3] = 1.0f;
            frexpf(z, &e);
            d->depth_max = ldexpf(0.5f, e);
        } else {
            /* the picture's slice: from its priority's depth to just short of a sixteenth nearer (nearer less, or greater in a
               reversed pass); the list's nearest z at the slice's near end: 0, or for NEAR_1 1 */
            float nearz = greater ? z + 0.999f / 16.0f : z - 0.999f / 16.0f;
            u->f[6][2] = l->order == NSHVC_DEPTH_NEAR_1 ? z : nearz;
            u->f[6][3] = l->order == NSHVC_DEPTH_NEAR_1 ? nearz : z;
        }
        u->i[0][0] = (int32_t)(list_at[id] + cm->first * 7);
        if (cm->image) {
            const eng_image *im = &eng_images_of[cm->image];
            u->i[0][1] = (int32_t)im->w;
            u->i[0][2] = (int32_t)im->h;
            u->i[0][3] = 1;
            if (im->format == NSHVC_IMAGE_RGBA) {
                d->tex[0] = (int32_t)im->tex;
                if (cm->shader)
                    d->tex[1] = (int32_t)im->tex;       /* read blended (nshvc_image_between): this one's sampler does that */
            } else {
                u->i[1][0] = 1;
                d->tex[1] = (int32_t)P->palette_tex;
                d->tex[3] = (int32_t)im->tex;
            }
        }
        d->shader = (uint16_t)cm->shader;
        if (!side)
            colour_set(u, d, v, s);
        if (side >= 2)
            u->i[7][0] = side == 2 ? image_pal + 1 : 1;     /* not by row: an image's pixels are no rows of the picture,
                                                               and lists alone have one palette */
        else
            pal_set(u, (int)box[0], (int)box[1], (int)box[2], (int)box[3]);
        if (cm->mesh) {
            /* one instanced draw: the mesh's vertices once for each instance, projected by list_mesh.vert from the view's and
               instances' words and the mesh's texture (ti1) */
            const eng_mesh *ms = &eng_meshes_of[cm->mesh];
            u->i[2][0] = (int32_t)(list_mw_at[id] + cm->moff);
            d->tex[4] = (int32_t)ms->tex;
            d->vertices = ms->count;
            d->instances = cm->ninst;
        } else {
            d->vertices = cm->lines ? cm->count / 2 * 6 : cm->count;
        }
        d->depth = cm->keep ? RR_DEPTH_KEEP : RR_DEPTH_LEQUAL;
        d->cull = cm->cull;
        d->front_ccw = cm->front_ccw;
        d->bias = cm->bias;
        d->slope = cm->slope;
        if (!side) {
            stencil_of(d, v, s, n);
            in_group(d);
            if (id == inpass_list) {
                d->stencil = RR_STENCIL_MARK;
                d->ref |= SB_SPRITE;
                d->write_mask = SB_SPRITE;
            }
        }
    }
}

/* a list's commands, once for its group of strips: in the screen's pass, or the side target's list placed over the box */
static void emit_list(const Ctx *c, const eng_state *s, const float *box)
{
    int v = c->view, n = c->n;
    uint32_t id = s->l[n].draw_list.id;
    if (list_side[id]) {
        rr_uniform *u;
        rr_cmd *d = draw(P_PLACED, &u);
        rect_of(u, box[0], box[1], box[2], box[3]);
        u->f[3][0] = flag_of(v, s, n);
        u->f[3][1] = depth_of(zlist(s, n));
        d->tex[0] = RR_TEX_SIDE0 - (list_side[id] - 1);
        colour_set(u, d, v, s);
        d->depth = RR_DEPTH_LEQUAL;
        stencil_of(d, v, s, n);
        in_group(d);
        return;
    }
    list_draws(id, box, v, s, n, 0);
}

/* the list drawn in the main screen's pass (inpass_list), its group of strips first of all in it: its draws, then the
   samples they marked set to its priority's depth, nearer than all its own (depth_max), and the mark cleared: SB_SPRITE is
   stencil bit 0, so adding 1 where it is set clears it (no other bit is all set there: SB_STRIPE is on hires rows alone) */
static void inpass_draw(const Ctx *c, const eng_state *s, const float *box)
{
    rr_uniform *u;
    rr_cmd *d;
    list_draws(inpass_list, box, c->view, s, c->n, 0);
    d = fill(box[0], box[1], box[2], box[3], &u);
    u->f[4][0] = depth_of(zlist(s, c->n));
    d->blend = RR_BLEND_NOCOLOUR;
    d->depth = RR_DEPTH_LEQUAL;
    d->stencil = RR_STENCIL_EQUAL_INC;
    d->read_mask = SB_SPRITE;
    d->write_mask = SB_SPRITE;
    d->ref = SB_SPRITE;
}

/* its strips, gathered: those of the states that show it */
static void inpass_gather(const Ctx *c, const eng_state *s, int x0, int y0, int x1, int y1)
{
    if (bg_on(c->view, s, c->n) && kind_of(s, c->n) == K_LIST && s->l[c->n].draw_list.id == inpass_list && clip_layer(c->n, &x0, &y0, &x1, &y1))
        gather(s, x0, y0, x1, y1);
}

/* the side targets' passes: each list once, over the picture, at its own samples */
static void side_passes(void)
{
    int k;
    for (k = 0; k < nsides; k++) {
        float box[4];
        box[0] = box[1] = 0.0f;
        box[2] = (float)P->w;
        box[3] = (float)P->h;
        pass_begin(RR_TARGET_SIDE, 0);
        F->passes[F->npasses - 1].layer = (uint32_t)k;
        F->passes[F->npasses - 1].samples = side_samples[k];
        F->passes[F->npasses - 1].depth_own = side_own[k] != 0;
        F->passes[F->npasses - 1].depth_greater = side_own[k] == 2;
        F->passes[F->npasses - 1].depth_clear = side_own[k] == 2 ? 0.0f : 1.0f;     /* the farthest */
        list_draws(side_list[k], box, V_MAIN, NULL, 0, 1);
        pass_end();
    }
}

/* ---- lists drawn into images (6.16) ---- */
/* Each, in the order the game asked: the list into a side target of the image's size (IMAGE_SIDES' last ones, one for each
   size, samples and depth this picture uses, drawn into in turn), at its samples a texel, with a depth of its own over z's
   whole range, cleared; then the target, resolved, copied into the image (straight), which it replaces. All before the
   picture's passes, so what draws after reads the image as drawn. */
static void image_passes(void)
{
    struct { uint32_t w, h; int samples; } slot[IMAGE_SIDES - LIST_SIDES];
    int nslots = 0, said = 0;
    uint32_t t;
    image_own = rr_depth_own();
    image_pal = !P->plain && P->rows[0].count ? P->states[P->parts[P->rows[0].first].state].pal : 0;
    for (t = 0; t < P->nto_images; t++) {
        const eng_list *l = &eng_lists_of[P->to_images[t].list];
        const eng_image *im = &eng_images_of[P->to_images[t].image];
        int k, samples = rr_samples_at_most((int)l->samples);
        float box[4];
        rr_uniform *u;
        rr_cmd *d;
        if (!l->w) {
            eng_report("nshvc_draw_list_to_image", "list %u has never been cleared: it has no size, and image %u is left as it was",
                       P->to_images[t].list, P->to_images[t].image);
            continue;
        }
        for (k = 0; k < nslots; k++)
            if (slot[k].w == im->w && slot[k].h == im->h && slot[k].samples == samples)
                break;
        if (k == nslots) {
            if (nslots == IMAGE_SIDES - LIST_SIDES) {
                if (!said++)
                    eng_report("nativeshvc", "draw lists drawn into images of more than %d sizes and samples in one picture: the rest are left as they were",
                               IMAGE_SIDES - LIST_SIDES);
                continue;
            }
            slot[nslots].w = im->w;
            slot[nslots].h = im->h;
            slot[nslots].samples = samples;
            nslots++;
        }
        pass_begin(RR_TARGET_SIDE, 0);
        F->passes[F->npasses - 1].layer = (uint32_t)(LIST_SIDES + k);
        F->passes[F->npasses - 1].samples = (uint32_t)samples;
        F->passes[F->npasses - 1].width = im->w;
        F->passes[F->npasses - 1].height = im->h;
        F->passes[F->npasses - 1].depth_own = (uint8_t)image_own;
        F->passes[F->npasses - 1].depth_greater = image_own && l->order == NSHVC_DEPTH_NEAR_1;
        F->passes[F->npasses - 1].depth_clear = image_own && l->order == NSHVC_DEPTH_NEAR_1 ? 0.0f : 1.0f;     /* the farthest */
        box[0] = box[1] = 0.0f;
        box[2] = (float)l->w;
        box[3] = (float)l->h;
        list_draws(P->to_images[t].list, box, V_MAIN, NULL, 0, 2);
        pass_end();
        pass_begin(RR_TARGET_TEXTURE, im->tex);
        d = draw(P_STRAIGHT, &u);
        d->space = RR_SPACE_TARGET;
        d->tex[0] = RR_TEX_SIDE0 - (LIST_SIDES + k);
        pass_end();
    }
}

static void emit_bg(const Ctx *c, const eng_state *s, int x0, int y0, int x1, int y1)
{
    int v = c->view, n = c->n;
    if (!bg_on(v, s, n) || !clip_layer(n, &x0, &y0, &x1, &y1))
        return;
    switch (kind_of(s, n)) {
    case K_TILES: emit_tiles(v, s, n, x0, y0, x1, y1); break;
    case K_IMAGE: emit_image(v, s, n, x0, y0, x1, y1); break;
    default:
        if (!(v == V_MAIN && s->l[n].draw_list.id == inpass_list))   /* drawn already (inpass_draw) */
            gather(s, x0, y0, x1, y1);
        break;
    }
}

/* ---- Mode 7 ---- */
static uint32_t plane_tex;
static uint32_t plane_key[4];   /* tiles, their writes, map, its writes */
static int plane_side;          /* its texels a side, a power of two: ENG_PLANE, more with whole_map */

static int m7_valid(const eng_state *s)
{
    return s->m7.tiles.id && s->m7.tiles.id < eng_ntiles && s->m7.map.id && s->m7.map.id < eng_nmaps;
}

static int m7_bg1(int v, const eng_state *s) { return enabled(&s->l[0], v); }
static int m7_bg2(int v, const eng_state *s) { return s->m7.extbg && enabled(&s->l[1], v); }
static int m7_on(int v, const eng_state *s) { return view_on(v, s) && s->m == 7 && m7_valid(s) && (m7_bg1(v, s) || m7_bg2(v, s)); }

static int eq_m7(const Ctx *c, const eng_state *a, const eng_state *b)
{
    int v = c->view, on = m7_on(v, a);
    const nshvc_mode7 *p = &a->m7, *q = &b->m7;
    if (on != m7_on(v, b))
        return 0;
    if (!on)
        return 1;
    return p->a == q->a && p->b == q->b && p->c == q->c && p->d == q->d && p->centre_x == q->centre_x && p->centre_y == q->centre_y &&
           p->scroll_x == q->scroll_x && p->scroll_y == q->scroll_y && p->scroll_x_sub == q->scroll_x_sub &&
           p->scroll_y_sub == q->scroll_y_sub && p->outside == q->outside && (p->whole_map != 0) == (q->whole_map != 0) && p->flip_x == q->flip_x &&
           p->flip_y == q->flip_y && p->extbg == q->extbg && p->tiles.id == q->tiles.id && p->map.id == q->map.id &&
           m7_bg1(v, a) == m7_bg1(v, b) && m7_bg2(v, a) == m7_bg2(v, b) &&
           (a->l[0].mosaic > 1 ? a->l[0].mosaic : 1) == (b->l[0].mosaic > 1 ? b->l[0].mosaic : 1) &&
           (a->l[0].mosaic <= 1 || a->anchor[0] == b->anchor[0]) && a->l[0].direct_colour == b->l[0].direct_colour && a->pal == b->pal &&
           flag_of(v, a, 0) == flag_of(v, b, 0) && flag_of(v, a, 1) == flag_of(v, b, 1) && masked(a, 0, v) == masked(b, 0, v) &&
           masked(a, 1, v) == masked(b, 1, v) && hires_of(a) == hires_of(b) && colour_same(v, a, b);
}

/* the plane's texel at screen point (x, y) for state s, as the console's sum
   from row y0 on: t[0] x + t[1] y + t[2], t[3] x + t[4] y + t[5] */
static void m7_coeffs(const eng_state *s, int y0, double *t)
{
    const nshvc_mode7 *m = &s->m7;
    int a = m->a, b = m->b, c = m->c, d = m->d, cx = m->centre_x, cy = m->centre_y;
    int x0 = m->scroll_x - cx, yy0 = m->scroll_y - cy, lineno = y0 - P->oy + 1;
    double fx = m->flip_x ? -1 : 1, fy = m->flip_y ? -1 : 1, ux0, ey0, ox, oy;
    if (!m->whole_map) {
        /* the console's 10 bits; a plane of the whole map can be longer than they reach */
        x0 = (x0 & 0x2000) ? (x0 | ~0x3FF) : (x0 & 0x3FF);
        yy0 = (yy0 & 0x2000) ? (yy0 | ~0x3FF) : (yy0 & 0x3FF);
    }
    if (m->flip_y)
        lineno = 255 - lineno;
    /* the first row's origin is the console's sum, each product kept to 1/4 texel */
    ox = (double)(((a * x0) & ~63) + ((b * lineno) & ~63) + ((b * yy0) & ~63) + cx * 256);
    oy = (double)(((c * x0) & ~63) + ((d * lineno) & ~63) + ((d * yy0) & ~63) + cy * 256);
    /* (6.10) the scroll's fraction through the matrix, past the console's rounding of the whole scroll's products */
    ox += (a * (double)m->scroll_x_sub + b * (double)m->scroll_y_sub) / 256.0;
    oy += (c * (double)m->scroll_x_sub + d * (double)m->scroll_y_sub) / 256.0;
    /* a screen point's place: its column from the original's left edge, down
       from the first row's top, so that a pixel covers the texels the console
       shows there; flipped, the same pixels run the other way */
    ux0 = m->flip_x ? 256.0 + P->ox : -(double)P->ox;
    ey0 = m->flip_y ? 1.0 + y0 : -(double)y0;
    t[0] = a * fx / 256.0;
    t[1] = b * fy / 256.0;
    t[2] = (ox + a * ux0 + b * ey0) / 256.0;
    t[3] = c * fx / 256.0;
    t[4] = d * fy / 256.0;
    t[5] = (oy + c * ux0 + d * ey0) / 256.0;
}

/* the plane's texel at screen point (x, y), as the console's sum from row y0
   on: f[4], f[5], in texels; the console's own pixel (x, y) shows the texel
   at the point (x, y), its top left corner. The console rounds b and d
   times each line by itself: what the shaders add to this for each row
   (common.glsl m7_line_round) in i[4] and i[5].y */
static void m7_affine(rr_uniform *u, const eng_state *s, int y0)
{
    double t[6];
    int k;
    m7_coeffs(s, y0, t);
    for (k = 0; k < 3; k++) {
        u->f[4][k] = (float)t[k];
        u->f[5][k] = (float)t[3 + k];
    }
    u->i[4][0] = s->m7.b;
    u->i[4][1] = s->m7.d;
    /* the console's line of picture row r, as m7_coeffs counts it */
    u->i[4][2] = s->m7.flip_y ? 254 + P->oy : 1 - P->oy;
    u->i[4][3] = s->m7.flip_y ? -1 : 1;
    u->i[5][1] = y0;
}

/* the state at row r, column x */
static const eng_state *state_at(int r, int x)
{
    const eng_row *row = &P->rows[r];
    uint32_t i, k = row->first;
    for (i = 1; i < row->count; i++)
        if (P->parts[row->first + i].x0 <= x)
            k = row->first + i;
    return &P->states[P->parts[k].state];
}

/* The true texel step from row to row at the strip's edges, where the next
   row is drawn by another matrix (the perspective of a matrix by line): from
   the row above (ra) to the first (y0) in f[6], from the last to the row
   below (rb) in f[7], each the step's start and its change by column, from
   the rows' centres by their own matrices (1e30 where that row is no Mode 7
   or off the picture). Within the strip the step is the strip's own. The
   shader's row step is the shorter, by length, of the two sides'. */
static void m7_steps(rr_uniform *u, const eng_state *s, int x0, int y0, int y1)
{
    double t[6], n[6];
    int e, k;
    m7_coeffs(s, y0, t);
    u->i[7][2] = y0;
    u->i[6][3] = y1;
    for (e = 0; e < 2; e++) {
        int r = e ? y1 : y0 - 1, mine = e ? y1 - 1 : y0;
        const eng_state *o = r >= 0 && r < P->h ? state_at(r, x0) : NULL;
        float *f = u->f[6 + e];
        if (!o || o->m != 7 || o->blank || !m7_valid(o)) {
            /* no row to step to: 1e30 says so, and the shader takes the other side's step */
            f[0] = f[1] = 1e30f;
            f[2] = f[3] = 0.0f;
            continue;
        }
        m7_coeffs(o, r, n);
        for (k = 0; k < 2; k++) {
            const double *lo = e ? t : n, *hi = e ? n : t;
            double ylo = (e ? mine : r) + 0.5, yhi = (e ? r : mine) + 0.5;
            /* this row's texel minus the row above's: (hi - lo) */
            f[k] = (float)(hi[k * 3 + 1] * yhi + hi[k * 3 + 2] - lo[k * 3 + 1] * ylo - lo[k * 3 + 2]);
            f[2 + k] = (float)(hi[k * 3] - lo[k * 3]);
        }
    }
}

static void m7_fields(rr_uniform *u, rr_cmd *d, const eng_state *s, int kind)
{
    const eng_tiles *t = &eng_tiles_of[s->m7.tiles.id];
    u->i[2][3] = s->pal;
    u->i[3][2] = s->l[0].direct_colour != 0;
    u->i[6][0] = kind;
    u->i[6][1] = s->m7.outside;         /* 0, 1 or 2: the engine takes no other */
    u->i[6][2] = (int32_t)t->tpp;
    d->tex[0] = (int32_t)P->palette_tex;
    d->tex[3] = (int32_t)plane_tex;
    d->tex[4] = (int32_t)t->tex;
    d->depth = RR_DEPTH_LEQUAL;
}

static int m7_filtered(const eng_state *s, int kind, rr_cmd *d, rr_uniform *u);

static void emit_m7(const Ctx *c, const eng_state *s, int x0, int y0, int x1, int y1)
{
    int v = c->view, n, mosaic = s->l[0].mosaic > 1 ? s->l[0].mosaic : 1;
    if (!m7_on(v, s))
        return;
    for (n = 0; n < 2; n++) {
        int a = x0, b = y0, e = x1, f = y1, k;
        if (!(n ? m7_bg2(v, s) : m7_bg1(v, s)) || !clip_layer(n, &a, &b, &e, &f))
            continue;
        if (mosaic > 1) {
            int gx = P->ox, gy = P->oy + s->anchor[0];
            rr_uniform *u;
            rr_cmd *d = draw(P_BLOCKS, &u);
            m7_affine(u, s, y0);
            m7_fields(u, d, s, n ? 2 : 1);
            rect_of(u, (float)a, (float)b, (float)e, (float)f);
            u->f[3][0] = flag_of(v, s, n);
            u->f[3][1] = depth_of(n ? 1 : 3);
            u->f[3][2] = depth_of(n ? 5 : 3);
            u->f[6][0] = (float)mosaic;
            u->f[6][1] = (float)gx;
            u->f[6][2] = (float)gy;
            d->instances = 2;
            colour_set(u, d, v, s);
            pal_set(u, a, b, e, f);
            stencil_of(d, v, s, n);
            continue;
        }
        /* BG1 once; BG2's texels of each priority, each at its depth */
        for (k = n ? 2 : 1; k <= (n ? 3 : 1); k++) {
            rr_uniform *u;
            rr_cmd *d = draw(P_MODE7, &u);
            m7_affine(u, s, y0);
            m7_steps(u, s, x0, y0, y1);
            m7_fields(u, d, s, k);
            /* where it is drawn smaller than its texels: the plane in colour, filtered */
            u->i[7][0] = m7_filtered(s, k, d, u);
            rect_of(u, (float)a, (float)b, (float)e, (float)f);
            u->f[3][0] = flag_of(v, s, n);
            u->f[3][1] = depth_of(n ? 1 : 3);
            u->f[3][2] = depth_of(n ? 5 : 3);
            colour_set(u, d, v, s);     /* its palette is the state's own (i[2].w), i[7].x is the filter's */
            stencil_of(d, v, s, n);
        }
    }
}

/* ---- sprites ---- */
/* a piece of a sprite: ten words, the sprite's palette (6.8, any number) in the fifth, its place's fraction in 256ths
   (6.10) in the last two */
typedef struct { int32_t x0, y0, x1, y1; uint32_t pal; int32_t ly; uint32_t size, n; int32_t xs, ys; } Piece;
#define PIECE_WORDS 10
static uint32_t ext_at;             /* the frame's words holding, for each palette version, the rows of the palette texture of its pages past entry 255 */
typedef struct { uint32_t first, count, tiles, solid; } Run;
static Piece *pieces;
static size_t npieces, cap_pieces;
static Run *runs;
static size_t nruns, cap_runs;
static uint32_t pieces_at;

/* whether every tile a sprite can show is solid (no texel 0), by the classes the tile set keeps: the
   tiles the sprite's width and height reach from its first, as the fragment stage steps them */
static uint32_t sprite_solid(const nshvc_sprite *s)
{
    const eng_tiles *t = &eng_tiles_of[s->tiles.id];
    int row, col;
    for (row = 0; row < s->height; row++)
        for (col = 0; col < s->width; col++) {
            uint32_t n = ((uint32_t)s->tile & 0xFF00u) | ((((uint32_t)s->tile & 0xF0u) + (uint32_t)row * 16u) & 0xF0u) | ((((uint32_t)s->tile & 0xFFu) + (uint32_t)col) & 0x0Fu);
            if (n >= t->count || ((t->cls[n >> 4] >> ((n & 15) * 2)) & 3u) != ENG_TILE_SOLID)
                return 0;
        }
    return 1;
}

static void piece_add(const nshvc_sprite *s, int r0, int k0, int k1, int cols)
{
    Piece *p;
    if (cols <= 0 || k1 <= k0)
        return;
    /* a sprite twice as high as wide, flipped vertically, as the console does: each square half flips in place,
       so a piece never spans the two (the vertex stage maps by the half the piece starts in) */
    if (s->vflip && s->height == 2 * s->width && k0 < s->width * (P->obj_interlace ? 4 : 8) && k1 > s->width * (P->obj_interlace ? 4 : 8)) {
        int half = s->width * (P->obj_interlace ? 4 : 8);       /* the screen row where texel row width * 8 is */
        piece_add(s, r0, k0, half, cols);
        piece_add(s, r0 + (half - k0), half, k1, cols);
        return;
    }
    pieces = (Piece *)grow(pieces, &cap_pieces, npieces + 1, sizeof *pieces);
    p = &pieces[npieces++];
    p->x0 = s->x;
    p->xs = s->x_sub;
    p->ys = s->y_sub;
    p->y0 = r0;
    p->x1 = s->x + cols * 8;
    p->y1 = r0 + (k1 - k0);
    p->pal = s->palette;
    p->ly = P->obj_interlace ? 2 * k0 : k0;   /* OBJ interlace: two of the sprite's rows to a screen row */
    p->size = (uint32_t)s->width | (uint32_t)s->height << 16;
    p->n = (uint32_t)s->tile | (uint32_t)(s->priority & 3) << 19 | (uint32_t)(s->hflip != 0) << 21 |
           (uint32_t)(s->vflip != 0) << 22;
}

static int sprite_rows(const nshvc_sprite *s)
{
    int n = s->height * (P->obj_interlace ? 4 : 8);      /* OBJ interlace: half as high on screen */
    return P->limits.sprite_wrap && n > 256 ? 256 : n;
}

static int sprite_row(const nshvc_sprite *s, int k)
{
    int r = s->y + k;
    if (P->limits.sprite_wrap)
        r = P->oy + ((r - P->oy) & 255);
    return r < 0 || r >= P->h ? -1 : r;
}

/* the sprites in priority order as pieces: where a sprite's rows run on
   together with the same tiles kept, under the limits (the SNES's: past the
   first sprites_per_line on a line the rest are dropped, then tiles are spent
   from the last sprite on the line backward) */
static void sprite_pieces(void)
{
    static int *cols_of, *who, *row_start, *row_n, *entries, *kept;
    static size_t cap_cols, cap_who, cap_rs, cap_rn, cap_e, cap_kept;
    const nshvc_limits *lim = &P->limits;
    uint32_t i, n = P->nsprites;
    size_t total = 0, at;
    int r;
    npieces = nruns = 0;
    if (!n)
        return;
    for (i = 0; i < n; i++)
        total += (size_t)sprite_rows(&P->sprites[i]);
    cols_of = (int *)grow(cols_of, &cap_cols, total + 1, sizeof *cols_of);
    who = (int *)grow(who, &cap_who, total + 1, sizeof *who);
    /* each sprite's rows, in priority order: the columns of tiles each keeps, and whose they are */
    at = 0;
    for (i = 0; i < n; i++) {
        const nshvc_sprite *s = &P->sprites[(P->sprite_first + i) % n];
        int k, rows = sprite_rows(s);
        for (k = 0; k < rows; k++) {
            cols_of[at + (size_t)k] = s->width;
            who[at + (size_t)k] = (int)((P->sprite_first + i) % n);
        }
        at += (size_t)rows;
    }
    if (lim->sprites_per_line || lim->sprite_tiles_per_line) {
        size_t ne = 0;
        row_start = (int *)grow(row_start, &cap_rs, (size_t)P->h + 1, sizeof *row_start);
        row_n = (int *)grow(row_n, &cap_rn, (size_t)P->h + 1, sizeof *row_n);
        memset(row_n, 0, ((size_t)P->h + 1) * sizeof *row_n);
        at = 0;
        for (i = 0; i < n; i++) {
            const nshvc_sprite *s = &P->sprites[(P->sprite_first + i) % n];
            int k, rows = sprite_rows(s);
            for (k = 0; k < rows; k++)
                if ((r = sprite_row(s, k)) >= 0)
                    row_n[r]++;
        }
        for (r = 0; r < P->h; r++) {
            row_start[r] = (int)ne;
            ne += (size_t)row_n[r];
        }
        entries = (int *)grow(entries, &cap_e, ne + 1, sizeof *entries);
        kept = (int *)grow(kept, &cap_kept, n + 1, sizeof *kept);
        memset(row_n, 0, ((size_t)P->h + 1) * sizeof *row_n);
        for (i = 0; i < n; i++) {
            const nshvc_sprite *s = &P->sprites[(P->sprite_first + i) % n];
            int k, rows = sprite_rows(s);
            for (k = 0; k < rows; k++)
                if ((r = sprite_row(s, k)) >= 0)
                    entries[row_start[r] + row_n[r]++] = (int)(at + (size_t)k);
            at += (size_t)rows;
        }
        for (r = P->oy < 0 ? 0 : P->oy; r < P->oy + P->lines && r < P->h; r++) {
            int k, nk = 0, in_range = 0, tiles_left = lim->sprite_tiles_per_line ? lim->sprite_tiles_per_line : 0x7FFFFFFF;
            for (k = 0; k < row_n[r]; k++) {
                int e = entries[row_start[r] + k];
                const nshvc_sprite *s = &P->sprites[who[e]];
                int in_cols = s->x < P->ox + 256 && s->x + s->width * 8 > P->ox;
                if (in_cols && lim->sprites_per_line && in_range >= lim->sprites_per_line) {
                    cols_of[e] = 0;
                    continue;
                }
                in_range += in_cols != 0;
                kept[nk++] = e;
            }
            if (!lim->sprite_tiles_per_line)
                continue;
            for (k = nk; k-- > 0;) {
                int e = kept[k];
                const nshvc_sprite *s = &P->sprites[who[e]];
                int sx = s->x - P->ox, vis = s->width, first = sx > -8 ? 0 : (-sx - 8) / 8 + 1;
                vis -= first;           /* the columns wholly off the left; one partly on counts, as on the right */
                if (sx + s->width * 8 > 256)
                    vis -= (sx + s->width * 8 - 256) / 8;
                if (vis < 0)
                    vis = 0;
                if (vis > tiles_left)
                    vis = tiles_left;
                tiles_left -= vis;
                cols_of[e] = first + vis < s->width ? first + vis : s->width;
            }
        }
    }
    /* the pieces: rows running on, on the screen, keeping the same columns;
       runs of pieces that share a tile set */
    at = 0;
    for (i = 0; i < n; i++) {
        const nshvc_sprite *s = &P->sprites[(P->sprite_first + i) % n];
        int k, rows = sprite_rows(s), k0 = -1, r0 = 0, last = -2, cols = 0;
        size_t before = npieces;
        uint32_t solid;
        if (s->tiles.id && s->tiles.id < eng_ntiles && s->width && s->height) {
            for (k = 0; k <= rows; k++) {
                int rr = k < rows ? sprite_row(s, k) : -1, c = k < rows ? cols_of[at + (size_t)k] : 0;
                if (k0 >= 0 && rr >= 0 && rr == last + 1 && c == cols) {
                    last = rr;
                    continue;
                }
                if (k0 >= 0)
                    piece_add(s, r0, k0, k, cols);
                k0 = rr >= 0 ? k : -1;
                r0 = rr;
                last = rr;
                cols = c;
            }
        }
        at += (size_t)rows;
        if (npieces == before)
            continue;
        /* a run is consecutive pieces of one tile set and one class: sprites keep their own order, the first to show a pixel keeping it */
        solid = sprite_solid(s);
        if (nruns && runs[nruns - 1].tiles == s->tiles.id && runs[nruns - 1].solid == solid) {
            runs[nruns - 1].count += (uint32_t)(npieces - before);
        } else {
            runs = (Run *)grow(runs, &cap_runs, nruns + 1, sizeof *runs);
            runs[nruns].first = (uint32_t)before;
            runs[nruns].count = (uint32_t)(npieces - before);
            runs[nruns].tiles = s->tiles.id;
            runs[nruns].solid = solid;
            nruns++;
        }
    }
    if (npieces) {
        pieces_at = words(npieces * PIECE_WORDS);
        memcpy(&F->data[pieces_at], pieces, npieces * sizeof *pieces);
        if (P->ext_pages) {
            size_t n = (size_t)P->npalettes * (size_t)P->ext_pages;
            ext_at = words(n);
            memcpy(&F->data[ext_at], P->ext_rows, n * 4);
        }
    }
}

static int spr_on(int v, const eng_state *s) { return view_on(v, s) && npieces && !s->no_sprites && (sub_screen(v) ? s->sprites_sub : s->sprites_main); }

static int eq_spr(const Ctx *c, const eng_state *a, const eng_state *b)
{
    int v = c->view, on = spr_on(v, a);
    if (on != spr_on(v, b))
        return 0;
    if (!on)
        return 1;
    return a->m == b->m && flag_of(v, a, 4) == flag_of(v, b, 4) && masked(a, 4, v) == masked(b, 4, v) &&
           hires_of(a) == hires_of(b) && colour_same(v, a, b);
}

static void emit_spr(const Ctx *c, const eng_state *s, int x0, int y0, int x1, int y1)
{
    if (spr_on(c->view, s) && clip_layer(4, &x0, &y0, &x1, &y1))
        gather(s, x0, y0, x1, y1);
}

/* log2 of n when it is a power of two, else -1 */
static int32_t log2_of(int32_t n)
{
    int32_t l = 0;
    if (n <= 0 || (n & (n - 1)))
        return -1;
    while ((1 << l) < n)
        l++;
    return l;
}

/* the sprites, once for each group of strips with their settings */
static void spr_group(const Ctx *c, const eng_state *s, const float *box)
{
    int v = c->view, p, p2;
    size_t k;
    for (k = 0; k < nruns; k++) {
        const eng_tiles *t = &eng_tiles_of[runs[k].tiles];
        rr_uniform *u;
        rr_cmd *d;
        if (!runs[k].count)
            continue;
        /* the program says whether the tiles are all solid and whether the sheet's sizes are powers of two */
        p2 = t->cols && log2_of(8 * (int32_t)t->tpp) >= 0 && log2_of((int32_t)t->cols) >= 0;
        d = draw(runs[k].solid ? (p2 ? P_SPRITES_SOLID_P2 : P_SPRITES_SOLID) : (p2 ? P_SPRITES_P2 : P_SPRITES), &u);
        rect_of(u, box[0], box[1], box[2], box[3]);
        u->f[3][0] = flag_of(v, s, 4);
        u->f[3][1] = v == V_SUB ? 1.0f : v == V_WHO ? u->f[3][0] : u->f[3][0] - floorf(u->f[3][0]);
        u->f[3][2] = P->obj_interlace ? 2.0f : 1.0f;    /* texel rows to a screen row */
        for (p = 0; p < 4; p++)
            u->f[4][p] = depth_of(zobj(s->m, p));
        u->i[0][0] = (int32_t)(pieces_at + runs[k].first * PIECE_WORDS);
        u->i[0][1] = (int32_t)t->cols;
        u->i[0][2] = (int32_t)t->tpp;
        if (t->cols) {
            int32_t side = 8 * (int32_t)t->tpp, ls = log2_of(side), lc = log2_of((int32_t)t->cols);
            u->i[0][3] = (int32_t)((t->count + t->cols - 1) / t->cols) * side;    /* the atlas's height, as it was made */
            u->i[1][0] = ls;
            u->i[1][1] = lc;
        }
        u->i[1][2] = P->ext_pages ? (int32_t)ext_at : 0;     /* the pages past entry 255: where each version's rows are, and how many */
        u->i[1][3] = P->ext_pages;
        d->tex[0] = (int32_t)P->palette_tex;
        d->tex[3] = (int32_t)t->tex;
        d->instances = runs[k].count;
        colour_set(u, d, v, s);
        pal_set(u, (int)box[0], (int)box[1], (int)box[2], (int)box[3]);
        d->depth = RR_DEPTH_LEQUAL;
        stencil_of(d, v, s, 4);
        /* the first sprite to show a pixel keeps it, behind a layer or not */
        d->stencil = RR_STENCIL_EQUAL_INC;
        d->read_mask |= SB_SPRITE;
        d->write_mask = SB_SPRITE;
        in_group(d);
    }
}

/* ---- a screen ---- */

/* A screen's draws front to back, so that what is hidden is not shaded: the
   sprites, Mode 7, the layers, the backdrop. No result depends on their
   order: no two layers take the same depth (zbg, zobj and depth_of give each
   priority of each layer and the sprites their own, and a draw list's depths
   lie between its layer's and the next one's), a layer's own draws are in
   disjoint rectangles or keep their order, and the sprites' stencil bit is
   set by the sprites alone, in their own order, wherever one is drawn. */
static void screen_draws(int v)
{
    Ctx c;
    c.view = v;
    c.n = 0;
    strips(&c, eq_spr, emit_spr);
    groups(&c, eq_spr, spr_group);
    strips(&c, eq_m7, emit_m7);
    for (c.n = 0; c.n < 4; c.n++) {
        strips(&c, eq_bg, emit_bg);
        groups(&c, eq_bg, emit_list);
    }
    c.n = 0;
    strips(&c, eq_backdrop, emit_backdrop);
}

/* whether any row needs a test of `pred`: found once a picture (its states do not change while it is composed) */
static struct { int (*pred)(const eng_state *); int any; } any_seen[16];
static int nany_seen;
static int any_state(int (*pred)(const eng_state *))
{
    int r, k, any = 0;
    for (k = 0; k < nany_seen; k++)
        if (any_seen[k].pred == pred)
            return any_seen[k].any;
    for (r = 0; r < P->h && !any; r++) {
        uint32_t i;
        const eng_state *last = NULL;
        for (i = 0; i < P->rows[r].count; i++) {
            const eng_state *s = &P->states[P->parts[P->rows[r].first + i].state];
            if (s != last && pred(s)) {
                any = 1;
                break;
            }
            last = s;
        }
    }
    if (nany_seen < 16) {
        any_seen[nany_seen].pred = pred;
        any_seen[nany_seen].any = any;
        nany_seen++;
    }
    return any;
}

static int masks_layer(const eng_state *s, int L)
{
    return (s->w.mask_main[L] || s->w.mask_sub[L]) && (s->w.layer_use[L] & (NSHVC_WIN1 | NSHVC_WIN2));
}
static int masks0(const eng_state *s) { return masks_layer(s, 0); }
static int masks1(const eng_state *s) { return masks_layer(s, 1); }
static int masks2(const eng_state *s) { return masks_layer(s, 2); }
static int masks3(const eng_state *s) { return masks_layer(s, 3); }
static int masks4(const eng_state *s) { return masks_layer(s, 4); }
static int (*const masks_of[5])(const eng_state *) = { masks0, masks1, masks2, masks3, masks4 };

/* (6.38) the fixed colour of each row, where some fade (eng_picture's fade): its first word is stored two before the rows table */
static void fade_table(void)
{
    uint32_t at;
    F->data[rows_at - 2] = 0;
    if (!P->fade)
        return;
    at = words((size_t)P->h * (size_t)P->fade_sets);
    F->data[rows_at - 2] = at;
    memcpy(&F->data[at], P->fade, (size_t)P->h * (size_t)P->fade_sets * 4);
}

/* ---- the colour window: a bit a picture pixel, set inside it ---- */

/* the first word of the table, rows of (width + 31) / 32 words, the bits set
   where a row's column is inside the colour window of its state; none unless
   a state reads it */
static void window_table(void)
{
    uint32_t per = ((uint32_t)P->w + 31) / 32, *bits;
    int r;
    win_at = 0;
    F->data[rows_at - 1] = 0;
    if (!any_state(uses_cwin))
        return;
    win_at = words((size_t)P->h * per);
    F->data[rows_at - 1] = win_at;
    bits = &F->data[win_at];
    memset(bits, 0, (size_t)P->h * per * 4);
    for (r = 0; r < P->h; r++) {
        const eng_row *row = &P->rows[r];
        uint32_t i;
        for (i = 0; i < row->count; i++) {
            const eng_part *pt = &P->parts[row->first + i];
            const eng_state *s = &P->states[pt->state];
            int x0 = pt->x0, x1 = i + 1 < row->count ? P->parts[row->first + i + 1].x0 : P->w, b[6], nb = 0, use = s->w.layer_use[5], j, x;
            if (x0 < 0) x0 = 0;
            if (x1 > P->w) x1 = P->w;
            if (x1 <= x0 || !uses_cwin(s))
                continue;
            b[nb++] = x0;
            if (use & (NSHVC_WIN1 | NSHVC_WIN2)) {
                if (s->w.w[0].left > x0 && s->w.w[0].left < x1) b[nb++] = s->w.w[0].left;
                if (s->w.w[0].right + 1 > x0 && s->w.w[0].right + 1 < x1) b[nb++] = s->w.w[0].right + 1;
                if (s->w.w[1].left > x0 && s->w.w[1].left < x1) b[nb++] = s->w.w[1].left;
                if (s->w.w[1].right + 1 > x0 && s->w.w[1].right + 1 < x1) b[nb++] = s->w.w[1].right + 1;
                qsort(b, (size_t)nb, sizeof *b, cmp_int);
            }
            b[nb] = x1;
            for (j = 0; j < nb; j++) {
                if (b[j + 1] <= b[j] || !inside(&s->w, use, b[j]))
                    continue;
                /* the run's bits by whole words, masks at its two ends */
                x = b[j];
                for (;;) {
                    uint32_t lo = (uint32_t)(x & 31), end = (uint32_t)(b[j + 1] - (x & ~31)), hi = end < 32 ? end : 32;
                    uint32_t m = (hi == 32 ? ~0u : (1u << hi) - 1u) & (~0u << lo);
                    bits[(size_t)r * per + (size_t)(x >> 5)] |= m;
                    x = (x & ~31) + 32;
                    if (x >= b[j + 1])
                        break;
                }
            }
        }
    }
}

/* ---- passes ---- */

/* black where nothing of the picture is shown: outside the part shown */
static void show_rects(void)
{
    rr_uniform *u;
    rr_cmd *d;
    if (P->show_t > 0)
        rect_add(0.0f, 0.0f, (float)P->w, (float)P->show_t);
    if (P->show_b < P->h)
        rect_add(0.0f, (float)P->show_b, (float)P->w, (float)P->h);
    if (P->show_l > 0)
        rect_add(0.0f, (float)P->show_t, (float)P->show_l, (float)P->show_b);
    if (P->show_r < P->w)
        rect_add((float)P->show_r, (float)P->show_t, (float)P->w, (float)P->show_b);
    if ((d = fill_rects(&u)))
        u->f[3][3] = 1.0f;
}

/* the first half-column of a hires row is black, whatever is drawn there: the
   nearest depth, drawn first, hides everything after it */
static void emit_first(const Ctx *c, const eng_state *s, int x0, int y0, int x1, int y1)
{
    (void)c;
    (void)x1;
    if (hires_of(s) && !s->blank && x0 == 0)
        rect_add(0.0f, (float)y0, 0.5f, (float)y1);
}

static int32_t peel_from;       /* peeling: the texture that says which layer each dot shows */

/* a pass for a target's screens: the windows' bits, then the screen: the main
   (V_MAIN and V_SUBM) or one view of the other two */
static void target_pass(int target, int v)
{
    int L;
    pass_begin(target, 0);
    F->passes[F->npasses - 1].clear[3] = in_frame(v) && !noting ? 1.0f : 0.0f;     /* opaque black; no layer, no backdrop */
    greater = in_frame(v) && inpass_list;
    F->passes[F->npasses - 1].depth_greater = (uint8_t)greater;
    for (L = 0; L < 5; L++)
        if (any_state(masks_of[L]))
            window_bits(L, SB_LAYER0 << L);
    for (L = 0; peeling && L < 5; L++) {
        rr_uniform *u;
        rr_cmd *d = draw(RR_PEEL, &u);
        d->tex[0] = peel_from;
        d->space = RR_SPACE_TARGET;
        d->blend = RR_BLEND_NOCOLOUR;
        d->stencil = RR_STENCIL_SET;
        d->write_mask = (uint8_t)(SB_LAYER0 << L);
        d->ref = 0xFF;
        u->i[0][0] = L + 1;
    }
    if (in_frame(v)) {
        Ctx c = { V_MAIN, 0 };
        rr_uniform *u;
        rr_cmd *d;
        if (any_state(hires_of)) {
            strips(&c, eq_hires, emit_stripes);
            if ((d = fill_rects(&u))) {
                d->blend = RR_BLEND_NOCOLOUR;
                d->stencil = RR_STENCIL_SET;
                d->write_mask = SB_STRIPE;
                d->ref = 0xFF;
            }
        }
        if (inpass_list) {
            /* the list with a depth of its own, before anything else has a depth here */
            c.n = inpass_n;
            strips(&c, eq_bg, inpass_gather);
            groups(&c, eq_bg, inpass_draw);
            c.n = 0;
        }
        if (any_state(hires_of)) {
            strips(&c, eq_hires, emit_first);
            if ((d = fill_rects(&u))) {
                u->f[3][3] = 1.0f;
                u->f[4][0] = depth_nearest();
                d->depth = RR_DEPTH_LEQUAL;
            }
        }
        screen_draws(V_MAIN);
        screen_draws(V_SUBM);
    } else {
        screen_draws(v);
    }
    greater = 0;
}

/* the overlays over the window */
static void overlay_draws(void)
{
    int k;
    for (k = 0; k < NSHVC_OVERLAYS; k++) {
        const eng_overlay *o = &P->overlays[k];
        const eng_image *im;
        rr_uniform *u;
        rr_cmd *d;
        if (!o->image || o->alpha <= 0)
            continue;
        im = &eng_images_of[o->image];
        d = draw(P_OVERLAY, &u);
        u->f[3][0] = o->alpha;
        memcpy(u->f[4], o->corners, 16);
        u->f[5][0] = o->corners[4];
        u->f[5][1] = o->corners[5];
        u->i[0][0] = (int32_t)im->w;
        u->i[0][1] = (int32_t)im->h;
        d->tex[0] = (int32_t)im->tex;
        d->blend = RR_BLEND_OVER;
        d->space = RR_SPACE_TARGET;
    }
}

/* ---- Mode 7's plane, and in colour ---- */
static int uses_m7(const eng_state *s) { return s->m == 7 && m7_valid(s) && !s->blank; }
static uint32_t plane_version;

/* the plane's side for s: the console's, or with whole_map the next power of two that holds the map */
static int side_of(const eng_state *s)
{
    const eng_map *m = &eng_maps_of[s->m7.map.id];
    uint32_t tiles = m->w > m->h ? m->w : m->h;
    int side = ENG_PLANE;
    while (s->m7.whole_map && side < ENG_PLANE_MOST && (uint32_t)side / 8 < tiles)
        side *= 2;
    return side;
}

static void plane_pass(void)
{
    const eng_state *s = NULL;
    const eng_tiles *t;
    const eng_map *m;
    int r, side;
    rr_uniform *u;
    rr_cmd *d;
    for (r = 0; r < P->h && !s; r++) {
        uint32_t i;
        for (i = 0; i < P->rows[r].count && !s; i++)
            if (uses_m7(&P->states[P->parts[P->rows[r].first + i].state]))
                s = &P->states[P->parts[P->rows[r].first + i].state];
    }
    if (!s)
        return;
    t = &eng_tiles_of[s->m7.tiles.id];
    m = &eng_maps_of[s->m7.map.id];
    side = side_of(s);
    if (!plane_tex)
        plane_tex = eng_texture_id();
    if (side != plane_side) {
        /* the planes in colour made from it are of its size: each is made again where next wanted */
        plane_side = side;
        eng_texture_create(F, plane_tex, (uint32_t)side, (uint32_t)side, RR_R8U, RR_TEX_TARGET);
        plane_key[0] = 0;
    }
    if (plane_key[0] == s->m7.tiles.id && plane_key[1] == t->gen && plane_key[2] == s->m7.map.id && plane_key[3] == m->gen)
        return;
    plane_key[0] = s->m7.tiles.id;
    plane_key[1] = t->gen;
    plane_key[2] = s->m7.map.id;
    plane_key[3] = m->gen;
    plane_version++;
    pass_begin(RR_TARGET_TEXTURE, plane_tex);
    d = draw(P_PLANE, &u);
    u->f[1][0] = u->f[1][1] = (float)plane_side;
    u->i[0][0] = (int32_t)m->w;
    u->i[0][1] = (int32_t)m->h;
    u->i[0][2] = (int32_t)t->cols;
    u->i[0][3] = (int32_t)t->tpp;
    d->tex[3] = (int32_t)m->tex;
    d->tex[4] = (int32_t)t->tex;
    d->space = RR_SPACE_TARGET;
    pass_end();
}

/* Where Mode 7's plane is drawn smaller than its texels, it is read along
   each pixel's footprint by the fragment stage's own arithmetic (the level
   of the footprint's size, each texel of it by its share of the footprint's
   area; mode7.frag): the plane in colour, full size with every smaller
   level (each the box mean of the one below). For each of BG1 (kind 1) and BG2's two priorities (2, 3) the base is
   the plane, and its tile 0 for the outside, in the palette most of the rows
   drawing it have. A row whose palette gives a plane value another colour
   reads the plane in its own palette instead. The four such palettes whose
   rows are nearest (the fewest texels a window pixel, of those drawn smaller
   than their texels) have it full size, so they are exact. Past those, each
   has the plane in its palette at a quarter's side (256 x 256 of the console's), and the row
   reads the base plus that minus the base at the same size: exact wherever a
   pixel spans four texels or more, and nearer only the difference's finest
   detail is lost. Tile 0 (8 x 8) is kept whole in every palette. Each plane
   is kept by what it shows, made again only when the plane, its tiles or
   that palette change.

   Outside the plane: where it repeats, it is read repeating; where it is
   see-through, it is read as transparent outside its texture; where tile 0
   repeats outside it, tile 0 is read repeating everywhere, plus the plane
   less tile 0 repeated across the plane, both transparent outside their
   textures: so a footprint across the plane's edge mixes the plane and
   what is outside it by how much of the footprint each has, at any
   distance. Tile 0 repeated across the plane is kept full size for the
   base and for each full-size plane drawn so (in a pool of up to 7 layers),
   and past those at a quarter's side beside the palette's plane.

   Memory, for the console's plane (one of the whole map, 6.26, has as many
   times this as it has times the texels): the plane (1024 x 1024, a byte a texel: 1 MB); the three bases and
   the four full-size planes (1024 x 1024 BGRA with smaller levels, about
   5.6 MB each: 16.8 MB and 22.4 MB); the quarter-size planes in arrays of at
   most 64 layers (about 349 KB each, the first six of each array the
   bases' at that size), 22.4 MB for the first 57 such palettes in a picture
   (one array keeps a layer spare), an array more past those; with tile 0
   outside, a palette takes two layers. Tile 0's are 8 x 8. Where tile 0 is outside: tile 0 repeated
   across the plane, about 5.6 MB for each base and full-size plane drawn
   so, at most 7 of them. */
#define M7_FULL 4           /* full-size planes for palettes other than the bases' */
#define M7_SMALL (plane_side / 4)   /* the side of the planes past those */
#define M7_LAYERS 64        /* an array's layers at most: the bases at that size, then palettes */
#define M7_KEEP 6           /* an array's layers for the bases: their planes (kind - 1), tile 0 repeated (kind + 2) */
#define M7_QS (3 + M7_FULL)   /* the most planes of tile 0 repeated full size: the bases and full-size planes */

/* what a plane in colour shows: kind, direct colour, the plane's version,
   its tiles and their writes; then each plane value's colour */
typedef struct { uint32_t key[5]; int32_t colours[256]; } Look;
typedef struct { Look look; uint32_t plane, tile0; uint8_t ok, claimed; int q, side; } Full;   /* q: its tile 0 repeated in qpool's layer, or -1; side: its texels a side, 0 not made */
/* hash: each layer's look's (look_hash), compared before the look itself */
typedef struct { uint32_t plane, tile0; int layers, side; Look look[M7_LAYERS]; uint32_t hash[M7_LAYERS]; uint8_t ok[M7_LAYERS], claimed[M7_LAYERS]; } Small;
/* a plane wanted past the bases': q its tile 0 repeated, an array's layer, or -1 (none, or the same as the base's) */
typedef struct { const eng_state *s; int kind, tile0_out, qneed, q; double rank; int32_t place; uint32_t hash; Look look; } Want;   /* hash: look's */
/* what Mode 7 shows for a kind on some rows: one look (palette version,
   direct colour, tile set) and the place it is read from, found from a state
   by its palette version through a chain (next) */
typedef struct { const eng_state *s; Look look; uint32_t hash; int next, rows, tile0_out; double rank; int32_t want, place, q; } Var;
static Full bases[3], fulls[M7_FULL];
static Small **smalls;
static size_t nsmalls, cap_smalls;
static int base_on[3];              /* by kind: whether its base was drawn this frame */
static Var *vars[3];                /* by kind, this frame's; place: 0 the base, 1 + n full plane n, else M7_SMALLS + array * M7_LAYERS + layer */
static size_t nvars[3], cap_vars[3];
static int32_t *var_head[3];        /* by kind and palette version: its first look, or -1 */
static size_t cap_head[3];
static uint32_t qpool;              /* the full-size planes of tile 0 repeated: an array */
static int q_layers, q_side;
static Look q_look[M7_QS];
static uint8_t q_ok[M7_QS], q_claimed[M7_QS];
#define M7_SMALLS (1 + M7_FULL)

/* plane value t's colour in kind's palette, as 0xRRGGBB, or -1 where see-through */
static int32_t m7_colour(const eng_state *s, int kind, int t)
{
    const uint32_t *pal = P->palettes + (size_t)s->pal * 256;
    if (kind == 1) {
        if (!t)
            return -1;
        if (s->l[0].direct_colour) {
            uint32_t c = (uint32_t)t, v = ((c & 7u) << 2) | ((c & 0x38u) >> 1) << 5 | ((c & 0xC0u) >> 3) << 10, r = v & 31, g = (v >> 5) & 31,
                     b = (v >> 10) & 31;
            return (int32_t)((r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2));
        }
        return (int32_t)(pal[t] & 0xFFFFFFu);
    }
    if (!(t & 0x7F) || (t >> 7) != kind - 2)
        return -1;
    return (int32_t)(pal[t & 0x7F] & 0xFFFFFFu);
}

static void look_of(Look *l, const eng_state *s, int kind)
{
    int t;
    l->key[0] = (uint32_t)kind;
    l->key[1] = (uint32_t)(kind == 1 && s->l[0].direct_colour);
    l->key[2] = plane_version;
    l->key[3] = s->m7.tiles.id;
    l->key[4] = eng_tiles_of[s->m7.tiles.id].gen;
    for (t = 0; t < 256; t++)
        l->colours[t] = m7_colour(s, kind, t);
}

static int look_eq(const Look *a, const Look *b) { return !memcmp(a, b, sizeof *a); }

/* what tile 0 repeated across the plane shows in s's palette for kind: tile
   0's own texels' colours (the tile set's copy), nothing of the plane */
static void tile0_look(Look *q, const eng_state *s, int kind)
{
    const eng_tiles *t = &eng_tiles_of[s->m7.tiles.id];
    int i;
    memset(q, 0, sizeof *q);
    q->key[0] = (uint32_t)kind | 0x100u;
    q->key[1] = (uint32_t)(kind == 1 && s->l[0].direct_colour);
    q->key[3] = s->m7.tiles.id;
    q->key[4] = t->tile0_gen;
    for (i = 0; i < 64; i++)
        q->colours[i] = m7_colour(s, kind, t->tile0[i]);
}

static uint32_t look_hash(const Look *l)
{
    const uint8_t *b = (const uint8_t *)l;
    uint32_t h = 2166136261u;
    size_t i;
    for (i = 0; i < sizeof *l; i++)
        h = (h ^ b[i]) * 16777619u;
    return h;
}

/* the plane (source 0), or its tile 0 repeated (1: 8 x 8 is tile 0 itself), in
   s's palette for kind, into tex (its layer `layer` if an array, else -1),
   size texels a side, each the mean of the plane's texels it covers */
static void tint_pass(uint32_t tex, int size, int source, int layer, const eng_state *s, int kind)
{
    const eng_tiles *t = &eng_tiles_of[s->m7.tiles.id];
    rr_uniform *u;
    rr_cmd *d;
    pass_begin(RR_TARGET_TEXTURE, tex);
    if (layer >= 0)
        F->passes[F->npasses - 1].layer = (uint32_t)layer;
    F->passes[F->npasses - 1].mips = 1;
    d = draw(P_TINT, &u);
    u->f[1][0] = (float)size;
    u->f[1][1] = (float)size;
    u->i[0][0] = source;
    u->i[0][1] = (int32_t)t->tpp;
    u->i[0][2] = size == 8 ? 1 : plane_side / size;   /* each texel the mean of these a side of the plane's */
    u->i[2][3] = s->pal;
    u->i[3][2] = kind == 1 && s->l[0].direct_colour;
    u->i[6][0] = kind;
    d->tex[0] = (int32_t)P->palette_tex;
    d->tex[3] = (int32_t)plane_tex;
    d->tex[4] = (int32_t)t->tex;
    d->space = RR_SPACE_TARGET;
    pass_end();
}

/* a full-size plane and its tile 0 made to show l, s's palette for kind */
static void full_make(Full *f, const eng_state *s, int kind, const Look *l)
{
    if (!f->side) {
        f->plane = eng_texture_id();
        f->tile0 = eng_texture_id();
        eng_texture_create(F, f->tile0, 8, 8, RR_BGRA8, RR_TEX_TARGET | RR_TEX_MIPS);
    }
    if (f->side != plane_side) {
        f->side = plane_side;
        eng_texture_create(F, f->plane, (uint32_t)plane_side, (uint32_t)plane_side, RR_BGRA8, RR_TEX_TARGET | RR_TEX_MIPS);
    }
    f->look = *l;
    f->ok = 1;
    tint_pass(f->plane, plane_side, 0, -1, s, kind);
    tint_pass(f->tile0, 8, 1, -1, s, kind);
}

/* array a (re)made with `layers` layers: what its layers showed is gone */
static void small_size(Small *a, int layers)
{
    if (!a->plane) {
        a->plane = eng_texture_id();
        a->tile0 = eng_texture_id();
    }
    eng_texture_array(F, a->plane, (uint32_t)M7_SMALL, (uint32_t)M7_SMALL, (uint32_t)layers, RR_TEX_TARGET | RR_TEX_MIPS);
    eng_texture_array(F, a->tile0, 8, 8, (uint32_t)layers, RR_TEX_TARGET | RR_TEX_MIPS);
    a->layers = layers;
    a->side = M7_SMALL;
    memset(a->ok, 0, sizeof a->ok);
}

static int m7_drawn(const eng_state *s, int kind)
{
    if (!uses_m7(s) || s->l[0].mosaic > 1)
        return 0;
    return kind == 1 ? s->l[0].enabled_main || s->l[0].enabled_sub : s->m7.extbg && (s->l[1].enabled_main || s->l[1].enabled_sub);
}

/* the texel step from row r to row r + 1 at column x, each by its own
   matrix; where either is no Mode 7, s's own step within a row */
static double m7_row_step(const eng_state *s, int r, double x)
{
    double t[6], n[6], dx, dy;
    const eng_state *a = r >= 0 && r < P->h ? state_at(r, (int)x) : NULL, *b = r + 1 >= 0 && r + 1 < P->h ? state_at(r + 1, (int)x) : NULL;
    if (a && b && a->m == 7 && !a->blank && m7_valid(a) && b->m == 7 && !b->blank && m7_valid(b)) {
        m7_coeffs(a, r, t);
        m7_coeffs(b, r + 1, n);
        dx = n[0] * x + n[1] * (r + 1.5) + n[2] - (t[0] * x + t[1] * (r + 0.5) + t[2]);
        dy = n[3] * x + n[4] * (r + 1.5) + n[5] - (t[3] * x + t[4] * (r + 0.5) + t[5]);
    } else {
        m7_coeffs(s, r, t);
        dx = t[1];
        dy = t[4];
    }
    return sqrt(dx * dx + dy * dy);
}

/* the most texels a window pixel can span at row r, columns x0-x1, for
   state s: across, by its matrix; down, by the step from the row above and
   to the row below (the shader's footprint, the shorter of those, is no more than the larger), at both
   ends of the run, where the most is (each step's length is convex along a
   row); sx, sy window pixels a picture pixel. More than 1: drawn smaller
   than its texels somewhere there */
static double m7_reach(const eng_state *s, int r, int x0, int x1, double sx, double sy)
{
    double t[6], most, e;
    int k;
    m7_coeffs(s, r, t);
    most = sqrt(t[0] * t[0] + t[3] * t[3]) / sx;
    for (k = 0; k < 2; k++) {
        double x = k ? x1 - 1 : x0;
        if ((e = m7_row_step(s, r, x) / sy) > most)
            most = e;
        if ((e = m7_row_step(s, r - 1, x) / sy) > most)
            most = e;
    }
    return most;
}

static int cmp_want(const void *a, const void *b)
{
    const Want *p = (const Want *)a, *q = (const Want *)b;
    if (p->rank != q->rank)
        return p->rank < q->rank ? -1 : 1;
    return p->kind != q->kind ? p->kind - q->kind : p->s->pal - q->s->pal;
}

/* the first M7_FULL wants full size: those already showing what they want kept, the rest made */
static void full_places(Want *wants, size_t nw)
{
    size_t k, c;
    for (c = 0; c < M7_FULL; c++)
        fulls[c].claimed = 0;
    for (k = 0; k < nw && k < M7_FULL; k++) {
        wants[k].place = -1;
        for (c = 0; c < M7_FULL; c++)
            if (!fulls[c].claimed && fulls[c].ok && look_eq(&fulls[c].look, &wants[k].look)) {
                fulls[c].claimed = 1;
                wants[k].place = (int32_t)(1 + c);
                break;
            }
    }
    for (k = 0; k < nw && k < M7_FULL; k++) {
        if (wants[k].place >= 0)
            continue;
        for (c = 0; fulls[c].claimed; c++)
            ;
        fulls[c].claimed = 1;
        full_make(&fulls[c], wants[k].s, wants[k].kind, &wants[k].look);
        wants[k].place = (int32_t)(1 + c);
    }
}

/* a layer of array a no one has this frame, past the bases'; -1 none */
static int small_free(const Small *a)
{
    int l;
    for (l = M7_KEEP; l < a->layers; l++)
        if (!a->claimed[l])
            return l;
    return -1;
}

/* a layer of array a showing look (hash its look_hash), past the bases': one
   no one has this frame, or (any) one already had, which can be shared; -1 none */
static int small_find(const Small *a, const Look *look, uint32_t hash, int any)
{
    int l;
    for (l = M7_KEEP; l < a->layers; l++)
        if ((any || !a->claimed[l]) && a->ok[l] && a->hash[l] == hash && look_eq(&a->look[l], look))
            return l;
    return -1;
}

/* layer l of array a set to show look, drawn from s for kind (source 0 the plane, 1 tile 0 repeated) */
static void small_make(Small *a, int l, const Look *look, uint32_t hash, int source, const eng_state *s, int kind)
{
    a->claimed[l] = 1;
    a->look[l] = *look;
    a->hash[l] = hash;
    a->ok[l] = 1;
    tint_pass(a->plane, M7_SMALL, source, l, s, kind);
    if (!source)
        tint_pass(a->tile0, 8, 1, l, s, kind);
}

/* the wants past the full-size ones at a quarter's side: each its plane in a
   layer, and, where tile 0 is outside and its colours are not the base's,
   its tile 0 repeated in another of the same array, shared by the wants
   there with the same colouring. Every layer already showing what a want
   needs is kept before any is made, so none is made over one still wanted */
static void small_places(Want *wants, size_t nw, const eng_state *const *base_of)
{
    size_t k, c, need = 0, room;
    int l;
    Look q, bq;
    uint32_t qh;
    for (k = 0; k < nw; k++) {
        wants[k].qneed = 0;
        if (wants[k].tile0_out) {
            tile0_look(&q, wants[k].s, wants[k].kind);
            tile0_look(&bq, base_of[wants[k].kind - 1], wants[k].kind);
            wants[k].qneed = !look_eq(&q, &bq);
        }
        need += 1 + (size_t)wants[k].qneed;
    }
    for (c = 0; c < nsmalls; c++)
        if (smalls[c]->side != M7_SMALL)
            small_size(smalls[c], smalls[c]->layers);
    /* room for them, and a layer more an array: a want's layers are in one
       array, so with that much free some array always has room for the next */
    for (;;) {
        room = 0;
        for (c = 0; c < nsmalls; c++)
            room += (size_t)(smalls[c]->layers - M7_KEEP);
        if (room >= need + nsmalls)
            break;
        if (nsmalls && smalls[nsmalls - 1]->layers < M7_LAYERS) {
            small_size(smalls[nsmalls - 1], smalls[nsmalls - 1]->layers * 2);
            continue;
        }
        smalls = (Small **)grow((void *)smalls, &cap_smalls, nsmalls + 1, sizeof *smalls);
        if (!(smalls[nsmalls] = (Small *)calloc(1, sizeof **smalls))) {
            eng_report("nativeshvc", "no memory for Mode 7's planes");
            exit(70);
        }
        small_size(smalls[nsmalls++], 16);
    }
    for (c = 0; c < nsmalls; c++)
        memset(smalls[c]->claimed, 0, sizeof smalls[c]->claimed);
    /* kept: every layer showing a want's plane, and its tile 0 repeated beside it */
    for (k = 0; k < nw; k++) {
        wants[k].place = -1;
        wants[k].q = -1;
        for (c = 0; c < nsmalls; c++) {
            Small *a = smalls[c];
            if ((l = small_find(a, &wants[k].look, wants[k].hash, 0)) < 0)
                continue;
            a->claimed[l] = 1;
            wants[k].place = (int32_t)(M7_SMALLS + c * M7_LAYERS + (size_t)l);
            if (wants[k].qneed) {
                tile0_look(&q, wants[k].s, wants[k].kind);
                if ((wants[k].q = small_find(a, &q, look_hash(&q), 1)) >= 0)
                    a->claimed[wants[k].q] = 1;
            }
            break;
        }
    }
    /* a kept plane whose tile 0 repeated is not beside it: one made there by
       another want shared, else made there in a layer no one keeps, or, with
       none, both made elsewhere */
    for (k = 0; k < nw; k++) {
        Small *a;
        if (wants[k].place < 0 || !wants[k].qneed || wants[k].q >= 0)
            continue;
        c = (size_t)(wants[k].place - M7_SMALLS) / M7_LAYERS;
        a = smalls[c];
        tile0_look(&q, wants[k].s, wants[k].kind);
        qh = look_hash(&q);
        if ((l = small_find(a, &q, qh, 1)) < 0 && (l = small_free(a)) >= 0)
            small_make(a, l, &q, qh, 1, wants[k].s, wants[k].kind);
        if (l < 0) {
            a->claimed[(wants[k].place - M7_SMALLS) % M7_LAYERS] = 0;
            wants[k].place = -1;
            continue;
        }
        a->claimed[l] = 1;
        wants[k].q = l;
    }
    /* made: the rest, in an array with room for all its layers */
    for (k = 0; k < nw; k++) {
        Small *a = NULL;
        if (wants[k].place >= 0)
            continue;
        for (c = 0; c < nsmalls; c++) {
            int n = 0;
            for (l = M7_KEEP; l < smalls[c]->layers; l++)
                n += !smalls[c]->claimed[l];
            if (n >= 1 + wants[k].qneed) {
                a = smalls[c];
                break;
            }
        }
        l = small_free(a);
        small_make(a, l, &wants[k].look, wants[k].hash, 0, wants[k].s, wants[k].kind);
        wants[k].place = (int32_t)(M7_SMALLS + c * M7_LAYERS + (size_t)l);
        wants[k].q = -1;
        if (wants[k].qneed) {
            tile0_look(&q, wants[k].s, wants[k].kind);
            qh = look_hash(&q);
            if ((l = small_find(a, &q, qh, 1)) < 0) {
                l = small_free(a);
                small_make(a, l, &q, qh, 1, wants[k].s, wants[k].kind);
            }
            a->claimed[l] = 1;
            wants[k].q = l;
        }
    }
    /* each array a palette of a kind is in: that kind's base at its size in
       layer kind - 1, and its tile 0 repeated in kind + 2 where a palette's is */
    for (c = 0; c < nsmalls; c++) {
        Small *a = smalls[c];
        int kinds = 0, kind;
        for (l = M7_KEEP; l < a->layers; l++)
            if (a->claimed[l])
                kinds |= 1 << (a->look[l].key[0] & 0xFFu) << (a->look[l].key[0] & 0x100u ? 4 : 0);
        for (kind = 1; kind <= 3; kind++) {
            if (!(kinds & (1 << kind | 1 << kind << 4)))
                continue;
            look_of(&q, base_of[kind - 1], kind);
            if ((kinds & 1 << kind) && !(a->ok[kind - 1] && look_eq(&a->look[kind - 1], &q))) {
                a->look[kind - 1] = q;
                a->ok[kind - 1] = 1;
                tint_pass(a->plane, M7_SMALL, 0, kind - 1, base_of[kind - 1], kind);
            }
            tile0_look(&q, base_of[kind - 1], kind);
            if ((kinds & 1 << kind << 4) && !(a->ok[kind + 2] && look_eq(&a->look[kind + 2], &q))) {
                a->look[kind + 2] = q;
                a->ok[kind + 2] = 1;
                tint_pass(a->plane, M7_SMALL, 1, kind + 2, base_of[kind - 1], kind);
            }
        }
    }
}

/* tile 0 repeated across the plane, full size, for each base and full-size
   plane drawn with tile 0 outside: one layer of the pool for each distinct
   tile 0 colouring among them, those already showing it kept */
static void q_places(const Want *wants, size_t nw, const int *tile0_out, const eng_state *const *base_of)
{
    Full *f[M7_QS];
    const eng_state *s[M7_QS];
    int kinds[M7_QS], n = 0, i, l, pass;
    size_t k;
    Look q;
    for (i = 0; i < 3; i++)
        if (base_on[i] && tile0_out[i]) {
            f[n] = &bases[i];
            s[n] = base_of[i];
            kinds[n++] = i + 1;
        }
    for (k = 0; k < nw && k < M7_FULL; k++)
        if (wants[k].tile0_out) {
            f[n] = &fulls[wants[k].place - 1];
            s[n] = wants[k].s;
            kinds[n++] = wants[k].kind;
        }
    if (!n)
        return;
    if (q_layers < n || q_side != plane_side) {
        /* as many layers as could be wanted, no more (each about 5.6 MB): the
           pool made again, every layer to be drawn again */
        if (!qpool)
            qpool = eng_texture_id();
        q_layers = q_layers < n ? n : q_layers;
        q_side = plane_side;
        eng_texture_array(F, qpool, (uint32_t)plane_side, (uint32_t)plane_side, (uint32_t)q_layers, RR_TEX_TARGET | RR_TEX_MIPS);
        memset(q_ok, 0, sizeof q_ok);
    }
    memset(q_claimed, 0, sizeof q_claimed);
    /* first those a layer already shows (shared where the colourings are the same), then the rest made */
    for (pass = 0; pass < 2; pass++)
        for (i = 0; i < n; i++) {
            if (f[i]->q >= 0)
                continue;
            tile0_look(&q, s[i], kinds[i]);
            for (l = 0; l < q_layers; l++)
                if (q_ok[l] && look_eq(&q_look[l], &q))
                    break;
            if (l < q_layers) {
                q_claimed[l] = 1;
                f[i]->q = l;
                continue;
            }
            if (!pass)
                continue;
            for (l = 0; q_claimed[l]; l++)
                ;
            q_claimed[l] = 1;
            q_look[l] = q;
            q_ok[l] = 1;
            tint_pass(qpool, plane_side, 1, l, s[i], kinds[i]);
            f[i]->q = l;
        }
}

/* the look kind shows for state s: -1 none this frame */
static int var_of(const eng_state *s, int kind)
{
    int i;
    uint32_t d = (uint32_t)(kind == 1 && s->l[0].direct_colour);
    if (!var_head[kind - 1] || s->pal < 0 || s->pal >= P->npalettes)
        return -1;
    for (i = var_head[kind - 1][s->pal]; i >= 0; i = vars[kind - 1][i].next)
        if (vars[kind - 1][i].look.key[1] == d && vars[kind - 1][i].look.key[3] == s->m7.tiles.id)
            return i;
    return -1;
}

/* the window's pixels a pixel of the picture has, across and down; with no window, the size the renderer is asked for (rr.h, RR_SIZE) */
static void dot_pixels(double *x, double *y)
{
    int w = 0, h = 0;
    host_window_pixels(&w, &h);
    if (w <= 0 || h <= 0) {
        const char *e = getenv("RR_SIZE");
        w = F->width;
        h = F->height;
        if (e)
            sscanf(e, "%dx%d", &w, &h);
    }
    if (F->aspect > 0.0f) {
        double tall = (double)h < w / (double)F->aspect ? (double)h : w / (double)F->aspect;
        *x = tall * F->aspect / P->w;
        *y = tall / P->h;
    } else {
        *x = (double)w / P->w;
        *y = (double)h / P->h;
    }
}

static void tint_passes(void)
{
    static Want *wants;
    static int32_t *order;
    static size_t cap_wants, cap_order;
    size_t nv = (size_t)P->npalettes, nw = 0, k, c;
    int r, kind;
    double sx, sy;
    const eng_state *base_of[3] = {NULL, NULL, NULL};
    int tile0_out[3] = {0, 0, 0};       /* by kind: whether any row has tile 0 outside the plane */
    base_on[0] = base_on[1] = base_on[2] = 0;
    nvars[0] = nvars[1] = nvars[2] = 0;
    if (!nv)
        return;
    if (raster_w) {
        sx = (double)raster_w / P->w;
        sy = (double)raster_h / P->h;
    } else {
        dot_pixels(&sx, &sy);
    }
    if (!(sx > 0.0) || !(sy > 0.0))
        sx = sy = 1.0;
    for (c = 0; c < 3; c++)
        bases[c].q = -1;
    for (c = 0; c < M7_FULL; c++)
        fulls[c].q = -1;
    for (kind = 1; kind <= 3; kind++) {
        Var *vs;
        int32_t *head;
        size_t i, j, best_i = 0;
        int best = -1;
        Full *b = &bases[kind - 1];
        var_head[kind - 1] = (int32_t *)grow(var_head[kind - 1], &cap_head[kind - 1], nv, sizeof **var_head);
        head = var_head[kind - 1];
        for (i = 0; i < nv; i++)
            head[i] = -1;
        /* each look drawing this kind: its rows, and its rank: those drawn
           smaller than their texels first, the nearest of them (the fewest
           texels a window pixel) first; then the rest, the nearest to that first */
        for (r = 0; r < P->h; r++) {
            const eng_row *row = &P->rows[r];
            uint32_t pi;
            for (pi = 0; pi < row->count; pi++) {
                const eng_state *s = &P->states[P->parts[row->first + pi].state];
                int x0 = P->parts[row->first + pi].x0, x1 = pi + 1 < row->count ? P->parts[row->first + pi + 1].x0 : P->w, at;
                double rank;
                if (!m7_drawn(s, kind))
                    continue;
                rank = m7_reach(s, r, x0, x1, sx, sy);
                rank = rank > 1.0 ? rank : 2e9 - rank;
                if ((at = var_of(s, kind)) < 0) {
                    Var *nvr;
                    vars[kind - 1] = (Var *)grow(vars[kind - 1], &cap_vars[kind - 1], nvars[kind - 1] + 1, sizeof **vars);
                    at = (int)nvars[kind - 1]++;
                    nvr = &vars[kind - 1][at];
                    nvr->s = s;
                    look_of(&nvr->look, s, kind);
                    nvr->hash = look_hash(&nvr->look);
                    nvr->rows = 0;
                    nvr->tile0_out = 0;
                    nvr->rank = rank;
                    nvr->want = -1;
                    nvr->place = 0;
                    nvr->q = -1;
                    nvr->next = head[s->pal];
                    head[s->pal] = at;
                }
                vs = &vars[kind - 1][at];
                if (rank < vs->rank)
                    vs->rank = rank;
                if (rank >= 1e9)
                    continue;           /* nowhere smaller than its texels: no planes for it */
                vs->rows++;
                if (s->m7.outside == 2) {
                    vs->tile0_out = 1;
                    tile0_out[kind - 1] = 1;
                }
            }
        }
        vs = vars[kind - 1];
        /* the base: the look with the most rows drawn smaller than their texels
           (rows: those only); looks with none have no planes, as nothing filters them */
        for (i = 0; i < nvars[kind - 1]; i++) {
            int total = 0;
            if (!vs[i].rows)
                continue;
            for (j = 0; j < nvars[kind - 1]; j++)
                if (vs[j].hash == vs[i].hash && look_eq(&vs[j].look, &vs[i].look))
                    total += vs[j].rows;
            if (total > best) {
                best = total;
                best_i = i;
            }
        }
        if (best < 0)
            continue;
        base_on[kind - 1] = 1;
        base_of[kind - 1] = vs[best_i].s;
        if (!b->ok || !look_eq(&b->look, &vs[best_i].look))
            full_make(b, vs[best_i].s, kind, &vs[best_i].look);
        /* the other looks, the same ones sharing a want, each ranked by its nearest rows */
        for (i = 0; i < nvars[kind - 1]; i++) {
            if (!vs[i].rows || (vs[i].hash == vs[best_i].hash && look_eq(&vs[i].look, &vs[best_i].look)))
                continue;
            for (j = 0; j < i; j++)
                if (vs[j].want >= 0 && vs[j].hash == vs[i].hash && look_eq(&vs[j].look, &vs[i].look))
                    break;
            if (j < i) {
                Want *o = &wants[vs[j].want];
                vs[i].want = vs[j].want;
                if (vs[i].rank < o->rank)
                    o->rank = vs[i].rank;
                o->tile0_out |= vs[i].tile0_out;
                continue;
            }
            wants = (Want *)grow(wants, &cap_wants, nw + 1, sizeof *wants);
            wants[nw].s = vs[i].s;
            wants[nw].kind = kind;
            wants[nw].rank = vs[i].rank;
            wants[nw].tile0_out = vs[i].tile0_out;
            wants[nw].qneed = 0;
            wants[nw].q = -1;
            wants[nw].look = vs[i].look;
            wants[nw].hash = vs[i].hash;
            vs[i].want = (int32_t)nw;
            nw++;
        }
    }
    if (nw) {
        /* nearest first; each look kept pointing at its want */
        order = (int32_t *)grow(order, &cap_order, nw, sizeof *order);
        for (k = 0; k < nw; k++)
            wants[k].place = (int32_t)k;
        qsort(wants, nw, sizeof *wants, cmp_want);
        for (k = 0; k < nw; k++)
            order[wants[k].place] = (int32_t)k;
        full_places(wants, nw);
        if (nw > M7_FULL)
            small_places(wants + M7_FULL, nw - M7_FULL, base_of);
        for (kind = 1; kind <= 3; kind++)
            for (k = 0; k < nvars[kind - 1]; k++) {
                Var *v = &vars[kind - 1][k];
                if (v->want < 0)
                    continue;
                v->want = order[v->want];
                v->place = wants[v->want].place;
                v->q = wants[v->want].q;
            }
    }
    q_places(wants, nw, tile0_out, base_of);
}

/* a Mode 7 draw of kind where it is drawn smaller than its texels: the
   textures it filters with (mode7.vert) and its uniforms i[7].y, i[5].x and
   i[5].z; 0 when there is nothing to filter with */
static int m7_filtered(const eng_state *s, int kind, rr_cmd *d, rr_uniform *u)
{
    int32_t p;
    int outside = s->m7.outside, at;
    const Full *f;
    const Small *a = NULL;
    if (!base_on[kind - 1] || (at = var_of(s, kind)) < 0 || !vars[kind - 1][at].rows)
        return 0;                       /* nowhere smaller than its texels: drawn sharp */
    p = vars[kind - 1][at].place;
    f = p >= 1 && p < M7_SMALLS ? &fulls[p - 1] : &bases[kind - 1];
    if (outside == 2 && f->q < 0)
        return 0;
    if (p >= M7_SMALLS)
        a = smalls[(p - M7_SMALLS) / M7_LAYERS];
    u->i[7][1] = a ? (p - M7_SMALLS) % M7_LAYERS : -1;
    u->i[5][0] = a ? vars[kind - 1][at].q : -1;
    u->i[5][2] = f->q;
    if (outside == 0) {
        d->tex[1] = (int32_t)f->plane;
        if (a)
            d->tex[6] = (int32_t)a->plane;
        return 1;
    }
    d->tex[2] = (int32_t)f->plane;
    if (a)
        d->tex[7] = (int32_t)a->plane;
    if (outside == 2) {
        d->tex[1] = (int32_t)f->tile0;
        d->tex[8] = (int32_t)qpool;
        if (a)
            d->tex[6] = (int32_t)a->tile0;
    }
    return 1;
}

/* (6.25) a picture of draw lists alone (nshvc_picture_lists): each list into the window over the ones before. A list has
   the whole of the depth: between two, every sample's depth is set back to the farthest */
static void lists_picture(void)
{
    float box[4];
    uint32_t k;
    int drawn = 0;

    box[0] = box[1] = 0.0f;
    box[2] = (float)P->w;
    box[3] = (float)P->h;
    rows_at = 0;
    words(1);                           /* the frame's words are never empty */
    memset(list_put, 0, sizeof list_put);
    image_passes();
    pass_begin(RR_TARGET_WINDOW, 0);
    F->passes[F->npasses - 1].clear[3] = 1.0f;     /* opaque black */
    F->passes[F->npasses - 1].depth_greater = 1;
    for (k = 0; k < P->nlists; k++) {
        if (!eng_lists_of[P->lists[k]].nc)
            continue;
        if (drawn) {
            rr_uniform *u;
            rr_cmd *d = fill(box[0], box[1], box[2], box[3], &u);
            u->f[4][0] = 0.0f;
            d->blend = RR_BLEND_NOCOLOUR;
            d->depth = RR_DEPTH_SET;
        }
        list_draws(P->lists[k], box, V_MAIN, NULL, 0, 3);
        drawn = 1;
    }
    if (P->over >> 24) {
        /* the game's fade or flash: premultiplied over the lists */
        rr_uniform *u;
        rr_cmd *d = fill(box[0], box[1], box[2], box[3], &u);
        float a = (float)(P->over >> 24) / 255.0f;
        colour_of(P->over, u->f[3]);
        u->f[3][0] *= a;
        u->f[3][1] *= a;
        u->f[3][2] *= a;
        u->f[3][3] = a;
        d->blend = RR_BLEND_OVER;
    }
    show_rects();
    overlay_draws();
    pass_end();
}

/* ---- a picture of whole dots ---- */

/* the side targets it is drawn into: the lists' first two, as a picture of whole dots shows no list */
enum { DOTS_SUB, DOTS_MAIN,
       /* a picture shader's (eng_scene_behind): the layer each dot shows, where the scene itself is not drawn so; what lies behind that
          layer; and the same a pixel a dot, where the last is of more (apart_fill). Fewer than LIST_SIDES: no picture has both */
       DOTS_WHO, DOTS_BEHIND, SMALL_BEHIND };
#define FINE_MOST 4096      /* the largest side of a target every GPU the renderers open on has */
static int dots_only;       /* a picture shader's: this picture is DOTS_MAIN and no more */

/* which way anything state s shows lies between dots, or is finer than one (bits: 1 along the rows, 2 down them): that is drawn
   at the window's resolution */
static int between(const eng_state *s)
{
    int n, ways = 0;
    if (s->blank)
        return 0;
    if (s->m == 7 || hires_of(s))
        return 3;
    for (n = 0; n < 4; n++) {
        const nshvc_layer *a = &s->l[n];
        if (!a->enabled_main && !a->enabled_sub)
            continue;
        switch (kind_of(s, n)) {
        case K_LIST:
            return 3;
        case K_IMAGE: {
            /* a full colour image's alpha is how much of a pixel it covers, which takes samples */
            const eng_image *im = &eng_images_of[a->image.id];
            if (im->format == NSHVC_IMAGE_RGBA || (int)im->w != P->w || (int)im->h != P->h)
                return 3;
            break;
        }
        case K_TILES:
            if (eng_tiles_of[a->tiles.id].tpp != 1)
                return 3;
            if (!(a->mosaic > 1))
                ways |= (a->scroll_x_sub != 0) | (a->scroll_y_sub != 0) << 1;
            break;
        default:
            break;
        }
    }
    return ways;
}
static int between_rows(const eng_state *s) { return between(s) & 1; }
static int between_lines(const eng_state *s) { return between(s) & 2; }

/* the same of the whole picture: 0 for one of whole dots */
static int picture_between(void)
{
    uint32_t i;
    int ways;
    if (P->interlace || P->obj_interlace || (P->fade_steep && !eng_shader_smooths()))
        return 3;
    ways = (any_state(between_rows) ? 1 : 0) | (any_state(between_lines) ? 2 : 0);
    for (i = 0; ways != 3 && i < P->nsprites; i++) {
        const nshvc_sprite *s = &P->sprites[i];
        if (s->tiles.id && s->tiles.id < eng_ntiles && eng_tiles_of[s->tiles.id].tpp != 1)
            return 3;
        ways |= (s->x_sub != 0) | (s->y_sub != 0) << 1;
    }
    return ways;
}
static int whole_dots(void) { return picture_between() == 0; }

/* the pixels piece k has on a raster of w x h */
static void area_on(int k, int w, int h, int r[4])
{
    const int *d = areas[k].dots;
    r[0] = d[0] * w / P->w;
    r[1] = d[1] * h / P->h;
    r[2] = (d[2] * w + P->w - 1) / P->w;
    r[3] = (d[3] * h + P->h - 1) / P->h;
}

/* the draws first to first + n once more, kept to a rectangle; and moved: then each has a uniform block of its own, which says by how
   much (rr.h rr_moved) */
static void drawn_again(size_t first, size_t n, const int only[4], int moved, float aside, float down)
{
    size_t i;
    int j;
    F->cmds = (rr_cmd *)grow(F->cmds, &F->cap_cmds, F->ncmds + n, sizeof *F->cmds);
    if (moved)
        F->uniforms = (rr_uniform *)grow(F->uniforms, &F->cap_uniforms, F->nuniforms + n, sizeof *F->uniforms);
    for (i = first; i < first + n; i++) {
        rr_cmd *d = &F->cmds[F->ncmds++];
        *d = F->cmds[i];
        d->aside = aside;
        d->down = down;
        if (moved) {
            F->uniforms[F->nuniforms] = F->uniforms[d->uniform];
            d->uniform = (uint32_t)F->nuniforms++;
        }
        for (j = 0; j < 4; j++)
            d->only[j] = (uint16_t)only[j];
    }
}

/* the stretch of the first piece's lines that their middle is in */
static int middle_line(void)
{
    int k;
    for (k = 0; k + 1 < areas[0].of.n && areas[0].ends[k] <= 0.5f; k++) {}
    return k;
}

/* the last pass, a pixel a dot, again for each stretch of a dot and, one after another, of the lines: or only of the one line stretch `line` */
static void dots_apart(int line)
{
    rr_pass *ps = &F->passes[F->npasses - 1];
    const size_t first = ps->first, n = ps->count;
    int k, j;
    ps->first = F->ncmds;
    ps->tall = (uint32_t)P->h;
    ps->height = (uint32_t)(P->h * areas[0].of.n * beside.n);
    for (k = 0; k < areas[0].of.n; k++)
        for (j = 0; j < beside.n && (line < 0 || k == line); j++) {
            const int below = (k * beside.n + j) * P->h, only[4] = { 0, below, P->w, below + P->h };
            drawn_again(first, n, only, 1, 0.5f - beside_at[j], (float)below + 0.5f - areas[0].at[k]);
        }
    ps->count = F->ncmds - ps->first;
}

/* Most of a picture may be on whole dots, or its layers between them by the same everywhere, and only a few sprites by more.
   Then all but where those are (apart) is the same on a raster of many pixels to a dot as on one of a pixel for each stretch of
   a dot, only larger, and is one look at that for each pixel. The pass begun here, for a target of w x h, is kept to the pieces where those are; `from`, the same screen drawn a pixel a dot, is the rest */
static void apart_fill(int32_t from, int w, int h)
{
    rr_pass *ps = &F->passes[F->npasses - 1];
    const size_t first = ps->first, n = F->ncmds - first;
    int at[AREAS][4], y, below, x, k, j;
    ps->first = F->ncmds;
    for (k = 1; k < nareas; k++) {
        area_on(k, w, h, at[k - 1]);
        drawn_again(first, n, at[k - 1], 0, 0.0f, 0.0f);
    }
    /* the rest: bands with the same pieces across them, and in each what is between those */
    for (y = 0; y < h; y = below) {
        below = h;
        for (k = 0; k < nareas - 1; k++)
            for (j = 1; j < 4; j += 2)
                if (at[k][j] > y && at[k][j] < below)
                    below = at[k][j];
        for (x = 0; x < w;) {
            int to = w, past = w;
            for (k = 0; k < nareas - 1; k++)
                if (at[k][1] <= y && at[k][3] > y && at[k][0] >= x && at[k][0] < to) {
                    to = at[k][0];
                    past = at[k][2];
                }
            if (to > x) {
                rr_uniform *u;
                rr_cmd *d = draw(P_IMAGE_DOTS, &u);
                rect_of(u, 0.0f, 0.0f, (float)P->w, (float)P->h);
                u->f[4][0] = u->f[4][1] = 1.0f;
                u->i[0][0] = P->w;
                u->i[0][1] = P->h;
                if (beside.n > 1 || areas[0].of.n > 1) {
                    u->i[0][2] = beside.n;
                    u->i[0][3] = middle_line() * beside.n * P->h;
                    for (j = 0; j < 3; j++)
                        u->f[5][j] = (float)beside.at[j] / 256.0f;
                }
                d->tex[0] = from;
                d->only[0] = (uint16_t)x;
                d->only[1] = (uint16_t)y;
                d->only[2] = (uint16_t)to;
                d->only[3] = (uint16_t)below;
            }
            x = past > to ? past : to + (to == w);
        }
    }
}

static int hires_or_list(const eng_state *s)
{
    int n;
    if (s->blank)
        return 0;
    for (n = 0; n < 4; n++)
        if ((s->l[n].enabled_main || s->l[n].enabled_sub) && kind_of(s, n) == K_LIST)
            return 1;
    return hires_of(s) != 0;
}
/* whether the scene is one of rows of tiles, whose layers can be told apart: the main screen in a side target then has the layer each dot
   shows as its alpha, which nothing else reads */
static int layers_told(void) { return !P->plain && !P->interlace && !P->obj_interlace && !any_state(hires_or_list); }

/* one screen, `wide` pixels along each row, into side target k; `from`: 0, or the same drawn a pixel a dot (apart_fill) */
static void dots_pass(uint32_t k, int v, int wide, int32_t from)
{
    rr_pass *ps;
    size_t i;
    noting = v == V_MAIN && layers_told();
    target_pass(RR_TARGET_SIDE, v);
    noting = 0;
    if (k != DOTS_SUB && k != SUB_WIDE && (k != DOTS_MAIN || dots_only || apart))
        show_rects();
    if (from)
        apart_fill(from, wide, P->h);
    pass_end();
    ps = &F->passes[F->npasses - 1];
    ps->layer = k;
    ps->samples = 1;
    ps->width = (uint32_t)wide;
    ps->height = (uint32_t)P->h;
    /* the whole target, whatever shape the picture is shown at */
    for (i = ps->first; i < ps->first + ps->count; i++) {
        F->cmds[i].space = RR_SPACE_TARGET;
        if (raster_points)
            F->uniforms[F->cmds[i].uniform].i[7][1] = 1;        /* the raster's own samples (eng_scene_raster) */
    }
}

/* A picture drawn at its own size, or `across` and `down` times that, into the window by one draw, sharp: only a window pixel that an edge
   between its pixels crosses is mixed, by how much of it each covers. The black outside the part shown and the overlays are
   the window's own, at its resolution. */
/* the window's pass that a finished picture is enlarged in: every pixel is worked out whole, so it needs no samples, but for what
   else is drawn there with an edge within a pixel */
static void window_begin(void)
{
    int k, edges = P->show_t > 0 || P->show_l > 0 || P->show_b < P->h || P->show_r < P->w;
    for (k = 0; k < NSHVC_OVERLAYS && !edges; k++) {
        const eng_overlay *o = &P->overlays[k];
        const float *c = o->corners;
        int j;
        if (!o->image || o->alpha <= 0)
            continue;
        edges = !((c[1] == c[3] && c[0] == c[4]) || (c[0] == c[2] && c[1] == c[5]));       /* upright, or a quarter turned */
        for (j = 0; j < 6; j++)
            edges |= c[j] != floorf(c[j]);
    }
    pass_begin(RR_TARGET_WINDOW, 0);
    F->passes[F->npasses - 1].clear[3] = 1.0f;     /* opaque black */
    F->passes[F->npasses - 1].samples = edges ? 0 : 1;
}
static void window_end(void)
{
    show_rects();
    overlay_draws();
    pass_end();
}

static void enlarged(int32_t from, int across, int down)
{
    rr_uniform *u;
    rr_cmd *d;
    window_begin();
    d = draw(P_IMAGE_DOTS, &u);
    rect_of(u, 0.0f, 0.0f, (float)P->w, (float)P->h);
    u->f[4][0] = (float)across;
    u->f[4][1] = (float)down;
    u->i[0][0] = P->w * across;
    u->i[0][1] = P->h * down;
    d->tex[0] = from;
    window_end();
}

static void dots_picture(void)
{
    if (any_state(need_sub)) {
        sub_tex = RR_TEX_SIDE0 - DOTS_SUB;
        dots_pass(DOTS_SUB, V_SUB, P->w, 0);
    }
    dots_pass(DOTS_MAIN, V_MAIN, P->w, 0);
    enlarged(RR_TEX_SIDE0 - DOTS_MAIN, 1, 1);
}

/* A picture of tiles and sprites, some of them between dots, is drawn as one of whole dots is, but a few pixels to a dot, as
   many as the window has or the next whole number: each pixel is one dot's own colour, so it takes one sample, and what lies
   between dots is on the nearest of them, less than a pixel of the window from its place. How many, across and down; 0: this
   picture is not one */
static int times_of(double pixels, int dots)
{
    int n = (int)ceil(pixels - 1e-6);
    while (n > 1 && dots * n > FINE_MOST)
        n--;
    return n < 1 ? 1 : n;
}
static int fine_times(int *across, int *down)
{
    double x, y;
    if (P->plain || whole_dots() || !eng_scene_points())     /* a plain picture is lists alone: it has no states to look at */
        return 0;
    dot_pixels(&x, &y);
    *across = times_of(x, P->w);
    *down = times_of(y, P->h);
    return 1;
}

static void compose_scene(rr_frame *f, const eng_picture *p)
{
    F = f;
    P = p;
    if (p->plain) {
        lists_picture();
        return;
    }
    nany_seen = 0;
    sub_tex = RR_TEX_EXTRA0;
    rows_mark();
    rows_at = 0;
    {
        /* each row's palette versions, by the column each starts at: what the
           layers, sprites and lists read their colours through */
        int r;
        uint32_t at;
        words(2);                       /* the fades' table and the colour window's, if any (fade_table, window_table), just before the rows */
        at = words((size_t)p->h * 2);
        rows_at = at;
        for (r = 0; r < p->h; r++) {
            const eng_row *row = &p->rows[r];
            uint32_t i, first = (uint32_t)F->data_words, n = 0;
            int last = -1;
            for (i = 0; i < row->count; i++) {
                const eng_part *pt = &p->parts[row->first + i];
                int pal = p->states[pt->state].pal;
                uint32_t e;
                if (pal == last)
                    continue;
                e = words(2);
                F->data[e] = (uint32_t)(n ? pt->x0 : 0);
                F->data[e + 1] = (uint32_t)pal;
                last = pal;
                n++;
            }
            F->data[at + (uint32_t)r * 2] = first;
            F->data[at + (uint32_t)r * 2 + 1] = n;
        }
    }
    fade_table();
    window_table();
    memset(list_put, 0, sizeof list_put);
    sprite_pieces();
    image_passes();
    plane_pass();
    tint_passes();
    if (whole_dots()) {
        dots_picture();
        return;
    }
    side_lists();
    side_passes();
    if (apart) {
        const int32_t sub = sub_tex;
        if (any_state(need_sub)) {
            sub_tex = RR_TEX_SIDE0 - DOTS_SUB;
            dots_pass(DOTS_SUB, V_SUB, P->w, 0);
            dots_apart(-1);
        }
        dots_pass(DOTS_MAIN, V_MAIN, P->w, 0);
        dots_apart(-1);
        sub_tex = sub;
    }
    if (any_state(need_sub)) {
        target_pass(RR_TARGET_EXTRA0, V_SUB);
        pass_end();
    }
    if (any_state(need_aux)) {
        target_pass(RR_TARGET_EXTRA1, V_AUX);
        pass_end();
    }
    /* the window itself: the main screen, the black outside the part shown, the overlays */
    target_pass(RR_TARGET_WINDOW, V_MAIN);
    show_rects();
    overlay_draws();
    pass_end();
}

/* ---- for the picture shaders (picture_shader.h) ---- */
int eng_scene_between(void) { return P->plain ? 3 : picture_between(); }
static int overlaid(void)
{
    int k;
    for (k = 0; k < NSHVC_OVERLAYS; k++)
        if (P->overlays[k].image && P->overlays[k].alpha > 0)
            return 1;
    return 0;
}

/* Tiles and sprites between dots need no smoothed edges on a raster: it has more rows, one sample a pixel, and each pixel is a
   dot's own colour. A list, a turned plane, a hires row or an image with an alpha is drawn with samples on fewer. */
static int not_points(const eng_state *s)
{
    int n;
    if (s->blank)
        return 0;
    if (s->m == 7 || hires_of(s))
        return 1;
    for (n = 0; n < 4; n++) {
        const nshvc_layer *a = &s->l[n];
        int kind = a->enabled_main || a->enabled_sub ? kind_of(s, n) : -1;
        if (kind == K_LIST || (kind == K_IMAGE && (eng_images_of[a->image.id].format == NSHVC_IMAGE_RGBA || (int)eng_images_of[a->image.id].w != P->w ||
                                                   (int)eng_images_of[a->image.id].h != P->h)) ||
            (kind == K_TILES && eng_tiles_of[a->tiles.id].tpp > 2))
            return 1;
    }
    return 0;
}
int eng_scene_points(void)
{
    uint32_t i;
    if (P->plain || P->interlace || P->obj_interlace || any_state(not_points))
        return 0;
    for (i = 0; i < P->nsprites; i++) {
        const nshvc_sprite *s = &P->sprites[i];
        if (s->tiles.id && s->tiles.id < eng_ntiles && eng_tiles_of[s->tiles.id].tpp > 2)
            return 0;
    }
    return 1;
}

void eng_scene_raster(int w, int h, int points)
{
    raster_w = w;
    raster_h = h;
    raster_points = points;
}

/* The heights in a line at which something changes, all of them: where a dot's edge lies, for each layer and sprite between lines */
typedef struct { int at[ENG_STRETCHES], n; } Cuts;
static Cuts cuts;
static void cut_at(int sub)
{
    int k, j;
    sub &= 255;
    for (k = 0; k < cuts.n && cuts.at[k] < sub; k++) {}
    if (!sub || cuts.n >= ENG_STRETCHES || (k < cuts.n && cuts.at[k] == sub))
        return;
    for (j = cuts.n++; j > k; j--)
        cuts.at[j] = cuts.at[j - 1];
    cuts.at[k] = sub;
}
static int cuts_of(const eng_state *s)
{
    int n;
    for (n = 0; n < 4 && !s->blank && s->m != 7; n++) {
        const nshvc_layer *a = &s->l[n];
        if ((!a->enabled_main && !a->enabled_sub) || kind_of(s, n) != K_TILES)
            continue;
        cut_at(a->mosaic > 1 ? 0 : -a->scroll_y_sub);
        if (eng_tiles_of[a->tiles.id].tpp > 1)
            cut_at(128 - (a->mosaic > 1 ? 0 : a->scroll_y_sub));
    }
    return 0;       /* every state is looked at */
}
/* and the same along a line */
static int cuts_across(const eng_state *s)
{
    int n;
    for (n = 0; n < 4 && !s->blank && s->m != 7; n++) {
        const nshvc_layer *a = &s->l[n];
        if ((!a->enabled_main && !a->enabled_sub) || kind_of(s, n) != K_TILES)
            continue;
        cut_at(a->mosaic > 1 ? 0 : -a->scroll_x_sub);
        if (eng_tiles_of[a->tiles.id].tpp > 1)
            cut_at(128 - (a->mosaic > 1 ? 0 : a->scroll_x_sub));
    }
    return 0;
}
static int sprite_fine(const nshvc_sprite *s) { return eng_tiles_of[s->tiles.id].tpp > 1; }
static void sprite_cuts(const nshvc_sprite *s)
{
    cut_at(s->y_sub);
    if (sprite_fine(s))
        cut_at(s->y_sub + 128);
}

/* the dots a sprite is in, of the picture's; 0: none */
static int sprite_dots(const nshvc_sprite *s, int r[4])
{
    const int rows = sprite_rows(s);
    int y = s->y;
    if (!s->tiles.id || s->tiles.id >= eng_ntiles)
        return 0;
    if (P->limits.sprite_wrap)
        y = P->oy + ((s->y - P->oy) & 255);
    r[0] = s->x + (s->x_sub >> 8);
    r[1] = y + (s->y_sub >> 8);
    r[2] = s->x + 8 * s->width + ((s->x_sub + 255) >> 8);
    r[3] = y + rows + ((s->y_sub + 255) >> 8);
    if (P->limits.sprite_wrap && r[3] > P->oy + 256)
        r[1] = 0, r[3] = P->h;      /* its last rows are at the top */
    r[0] = r[0] < 0 ? 0 : r[0];
    r[1] = r[1] < 0 ? 0 : r[1];
    r[2] = r[2] > P->w ? P->w : r[2];
    r[3] = r[3] > P->h ? P->h : r[3];
    return r[0] < r[2] && r[1] < r[3];
}

static void join(int a[4], const int b[4])
{
    a[0] = b[0] < a[0] ? b[0] : a[0];
    a[1] = b[1] < a[1] ? b[1] : a[1];
    a[2] = b[2] > a[2] ? b[2] : a[2];
    a[3] = b[3] > a[3] ? b[3] : a[3];
}
static int dots_in(const int a[4]) { return (a[2] - a[0]) * (a[3] - a[1]); }
/* pieces a and b as one */
static void areas_join(int a, int b)
{
    join(areas[a].dots, areas[b].dots);
    areas[b] = areas[--nareas];
}
/* no piece over another, on a raster of raster_w: two that share a pixel are one */
static void areas_part(void)
{
    int a, b;
again:
    for (a = 1; a < nareas; a++)
        for (b = a + 1; b < nareas; b++) {
            int p[4], q[4];
            area_on(a, raster_w, P->h, p);
            area_on(b, raster_w, P->h, q);
            if (p[0] < q[2] && q[0] < p[2] && p[1] < q[3] && q[1] < p[3]) {
                areas_join(a, b);
                goto again;
            }
        }
}
static void area_add(const int r[4])
{
    int a, b, least = 0, to[2] = { 0 };
    memcpy(areas[nareas++].dots, r, sizeof areas[0].dots);
    areas_part();
    if (nareas <= AREAS)
        return;
    /* one too many: the two that make the least of a rectangle together */
    for (a = 1; a < nareas; a++)
        for (b = a + 1; b < nareas; b++) {
            int both[4], more;
            memcpy(both, areas[a].dots, sizeof both);
            join(both, areas[b].dots);
            more = dots_in(both) - dots_in(areas[a].dots) - dots_in(areas[b].dots);
            if (!to[1] || more < least)
                least = more, to[0] = a, to[1] = b;
        }
    areas_join(to[0], to[1]);
    areas_part();
}

/* what a piece's lines are made of, by the cuts there are; or, where there are too many, `rows` equal parts */
static int area_cut(Area *p, int rows, int at)
{
    int k;
    p->of.first = at;
    p->of.n = cuts.n < ENG_PARTS ? cuts.n + 1 : rows;
    p->of.equal = cuts.n >= ENG_PARTS;
    for (k = 0; k < p->of.n; k++) {
        float from = k ? (float)cuts.at[k - 1] / 256.0f : 0.0f, to = k < cuts.n ? (float)cuts.at[k] / 256.0f : 1.0f;
        if (p->of.equal)
            from = (float)k / (float)rows, to = (float)(k + 1) / (float)rows;
        else
            p->of.part[k] = to - from;
        p->at[k] = 0.5f * (from + to);
        p->ends[k] = to;
    }
    return at + p->of.n;
}

void eng_scene_stretches(int rows)
{
    const int whole[4] = { 0, 0, P->w, P->h };
    Cuts layers, across;
    uint32_t i;
    int k, most = 0, base;
    cuts.n = 0;
    any_state(cuts_across);
    across = cuts;
    cuts.n = 0;
    any_state(cuts_of);
    layers = cuts;
    memcpy(areas[0].dots, whole, sizeof whole);
    nareas = 1;
    area_cut(&areas[0], rows, 0);
    beside.n = across.n + 1;
    apart = beside.n <= 4 && beside.n * areas[0].of.n * P->h <= FINE_MOST;
    for (k = 0; k < 3; k++)
        beside.at[k] = k < across.n ? across.at[k] : 256;
    for (k = 0; k < 4; k++)
        beside_at[k] = 0.5f * ((k ? (float)beside.at[k - 1] : 0.0f) + (k < 3 ? (float)beside.at[k] : 256.0f)) / 256.0f;
    for (i = 0; i < P->nsprites; i++) {
        const nshvc_sprite *s = &P->sprites[i];
        int r[4], more;
        if (!sprite_dots(s, r))
            continue;
        cuts = across;
        cut_at(s->x_sub);
        if (sprite_fine(s))
            cut_at(s->x_sub + 128);
        more = apart && cuts.n != across.n;
        cuts = layers;
        sprite_cuts(s);
        if (more || cuts.n != layers.n)
            area_add(r);
    }
    cuts = layers;
    base = apart ? 0 : area_cut(&areas[0], rows, 0);
    for (;;) {
        for (k = 1, most = base; k < nareas; k++) {
            int to;
            cuts = layers;
            for (i = 0; i < P->nsprites; i++) {
                int r[4], *d = areas[k].dots;
                if (sprite_dots(&P->sprites[i], r) && r[0] < d[2] && d[0] < r[2] && r[1] < d[3] && d[1] < r[3])
                    sprite_cuts(&P->sprites[i]);
            }
            to = area_cut(&areas[k], rows, base);
            most = to > most ? to : most;
        }
        if (most * raster_h <= FINE_MOST || nareas < 2)
            break;
        /* more than every GPU has room for one below another: the whole picture as one piece, cut wherever anything is */
        apart = 0;
        nareas = 1;
        cuts = layers;
        for (i = 0; i < P->nsprites; i++) {
            int r[4];
            if (sprite_dots(&P->sprites[i], r))
                sprite_cuts(&P->sprites[i]);
        }
        base = most = area_cut(&areas[0], rows, 0);
        break;
    }
    /* few sizes, as a target is made for each */
    for (stacked = 1; stacked < most; stacked = stacked == 8 ? 12 : stacked == 12 ? 20 : 2 * stacked) {}
}

const eng_piece *eng_scene_piece(int k, int w, int h, int only[4])
{
    if (k >= nareas)
        return NULL;
    area_on(k, w, h, only);
    return &areas[k].of;
}

void eng_scene_dots_only(void) { dots_only = 1; }

/* a pass of the scene on the raster, again for each stretch of each piece of it (Area), at its height in the lines and its place below
   the others. 0: there is none */
static int areas_draw(rr_pass *ps)
{
    const size_t first = ps->first, n = ps->count;
    int k, j;
    ps->first = F->ncmds;
    ps->tall = (uint32_t)raster_h;
    ps->height = (uint32_t)(raster_h * stacked);
    for (k = apart; k < nareas; k++)
        for (j = 0; j < areas[k].of.n; j++) {
            const int below = (areas[k].of.first + j) * raster_h;
            int only[4];
            area_on(k, raster_w, raster_h, only);
            only[1] += below;
            only[3] += below;
            drawn_again(first, n, only, 1, 0.0f, (float)below + 0.5f - areas[k].at[j]);
        }
    ps->count = F->ncmds - ps->first;
    return apart < nareas;
}

/* ---- the same without a picture shader ---- */

/* A picture of points between dots (fine_times), a few pixels to a dot, most of which are alike: a dot is only cut where the edge of
   a layer's dot crosses it. So each stretch of a dot is drawn once (dots_apart), and the window is made of those (image_cells). Only
   where there are sprites between dots, each as it likes, is it drawn a pixel for a pixel: its pieces, kept to rectangles.
   The edges are at 256ths of a dot, and a pixel's middle that lies on one is past it (common.glsl sharp) */
static struct { int n, which[2]; } cells[2];       /* across and down: the stretches that any pixel's middle is in, and which each of a dot's pixels is in, 4 bits each */

/* those along one side of a dot of `times` pixels, by the cuts there are, each one's middle into `at`. 0: more than there is room for */
static int cells_cut(int side, int times, float *at, int room)
{
    int k, s = 0, n = 0;
    cells[side].which[0] = cells[side].which[1] = 0;
    if (times > 16 || cuts.n >= ENG_STRETCHES)
        return 0;
    for (k = 0; k <= cuts.n && s < times; k++) {
        const int from = k ? cuts.at[k - 1] : 0, to = k < cuts.n ? cuts.at[k] : 256, was = s;
        for (; s < times && (2 * s + 1) * 128 < to * times; s++) {
            const uint32_t bits = (uint32_t)n << (s & 7) * 4;
            /* where a middle is nearer to the edge after it than the shaders tell apart, there is no saying which side it is on */
            if (k < cuts.n && (to * times - (2 * s + 1) * 128) * 7 < times)
                return 0;
            cells[side].which[s >> 3] |= (int)bits;
        }
        if (s == was)
            continue;
        if (n == room)
            return 0;
        at[n++] = (float)((from + to) / 2) / 256.0f;       /* a 256th, as a GPU places a drawing by */
    }
    cells[side].n = n;
    return n;
}

static int cells_plan(int across, int down)
{
    const int whole[4] = { 0, 0, P->w, P->h };
    uint32_t i;
    int k, wide, tall;
    if (P->fade || !rr_shifts())        /* a colour that changes within a row is not the same at every height of it */
        return 0;
    cuts.n = 0;
    any_state(cuts_across);
    wide = cells_cut(0, across, beside_at, 4);
    cuts.n = 0;
    any_state(cuts_of);
    tall = cells_cut(1, down, areas[0].at, ENG_STRETCHES);
    if (!wide || !tall || wide * tall * P->h > FINE_MOST)
        return 0;
    memcpy(areas[0].dots, whole, sizeof whole);
    areas[0].of.n = tall;
    beside.n = wide;
    nareas = apart = stacked = 1;
    for (i = 0; i < P->nsprites; i++) {
        const nshvc_sprite *s = &P->sprites[i];
        int r[4];
        if (!sprite_dots(s, r) || (!s->x_sub && !s->y_sub && !sprite_fine(s)))
            continue;
        /* with a dot round it that is right both ways, for the pixels an edge between dots crosses, and one more for theirs */
        r[0] = r[0] > 2 ? r[0] - 2 : 0;
        r[1] = r[1] > 2 ? r[1] - 2 : 0;
        r[2] = r[2] < P->w - 2 ? r[2] + 2 : P->w;
        r[3] = r[3] < P->h - 2 ? r[3] + 2 : P->h;
        area_add(r);
    }
    for (k = 1; k < nareas; k++) {
        areas[k].of.first = 0;
        areas[k].of.n = 1;
        areas[k].at[0] = 0.5f;
    }
    return 1;
}

/* and into the window: all of it by the stretches, and the pieces over that as they are */
static void cells_show(int across, int down)
{
    rr_uniform *u;
    rr_cmd *d;
    int k;
    window_begin();
    for (k = 0; k < nareas; k++) {
        const int *r = areas[k].dots;
        d = draw(k ? P_IMAGE_DOTS : P_IMAGE_CELLS, &u);
        rect_of(u, (float)(r[0] ? r[0] + 1 : 0), (float)(r[1] ? r[1] + 1 : 0), (float)(r[2] < P->w ? r[2] - 1 : P->w), (float)(r[3] < P->h ? r[3] - 1 : P->h));
        d->scissor = k != 0;
        u->f[4][0] = (float)across;
        u->f[4][1] = (float)down;
        u->i[0][0] = P->w * across;
        u->i[0][1] = P->h * down;
        u->i[0][3] = -1;
        d->tex[0] = RR_TEX_SIDE0 - (k ? SCENE_MAIN : DOTS_MAIN);
        if (k)
            continue;
        u->i[1][0] = across;
        u->i[1][1] = down;
        u->i[1][2] = cells[0].n;
        u->i[1][3] = P->h;
        memcpy(u->i[2], cells[0].which, 8);
        memcpy(u->i[2] + 2, cells[1].which, 8);
    }
    window_end();
}

/* Every pass that draws a part of the scene at the window's size (the screens, the lists' sides, the window's own) is drawn at
   the raster's instead, and what reads them reads those. */
static void divert(int fresh)
{
    size_t p, i, kept = 0;
    int k;
    for (p = 0; p < F->npasses; p++) {
        rr_pass *ps = &F->passes[p];
        if (!fresh && ps->target == RR_TARGET_SIDE && ps->layer <= DOTS_BEHIND && ps->width)
            continue;
        if (dots_only && ps->target == RR_TARGET_WINDOW)
            continue;       /* the dots enlarged: the shader reads them as they are */
        int side = ps->target == RR_TARGET_WINDOW ? SCENE_MAIN : ps->target == RR_TARGET_EXTRA0 ? SCENE_SUB : ps->target == RR_TARGET_EXTRA1 ? SCENE_AUX : -1;
        if (side >= 0 || (ps->target == RR_TARGET_SIDE && !ps->width)) {
            if (!fresh)
                continue;
            if (side >= 0) {
                ps->target = RR_TARGET_SIDE;
                ps->layer = (uint32_t)side;
                ps->samples = raster_points ? 1 : (uint32_t)rr_samples();
            }
            ps->width = (uint32_t)raster_w;
            ps->height = (uint32_t)raster_h;
            while (side == SCENE_MAIN && ps->count && F->cmds[ps->first + ps->count - 1].program == P_OVERLAY)
                ps->count--;        /* the overlays are put on after (eng_scene_over) */
            for (i = ps->first; i < ps->first + ps->count; i++) {
                rr_cmd *d = &F->cmds[i];
                d->space = RR_SPACE_TARGET;
                if (raster_points && d->program != P_MODE7)
                    F->uniforms[d->uniform].i[7][1] = 1;        /* common.glsl sharp */
                for (k = 0; k < RR_TEX_SLOTS; k++)
                    d->tex[k] = d->tex[k] == RR_TEX_EXTRA0 ? RR_TEX_SIDE0 - SCENE_SUB : d->tex[k] == RR_TEX_EXTRA1 ? RR_TEX_SIDE0 - SCENE_AUX : d->tex[k];
            }
        }
        if (nareas && side >= 0 && !areas_draw(ps))
            continue;
        F->passes[kept++] = *ps;
    }
    F->npasses = kept;
}

void eng_scene_divert(int fresh, int keep)
{
    divert(fresh);
    pass_begin(RR_TARGET_SIDE, 0);
    F->passes[F->npasses - 1].layer = (uint32_t)(SCENE_ROUND + keep);
    F->passes[F->npasses - 1].round = 1;
    F->passes[F->npasses - 1].samples = 1;
    F->passes[F->npasses - 1].clear[3] = 1.0f;
    overlay_draws();
    pass_end();
}

int32_t eng_scene_over(int w, int h)
{
    rr_pass *ps;
    size_t i;
    if (!overlaid())
        return 0;
    pass_begin(RR_TARGET_SIDE, 0);
    ps = &F->passes[F->npasses - 1];
    ps->layer = SCENE_OVER;
    ps->samples = 1;
    ps->width = (uint32_t)w;
    ps->height = (uint32_t)h;
    i = F->ncmds;
    overlay_draws();
    for (; i < F->ncmds; i++)
        F->cmds[i].space = RR_SPACE_RASTER;
    pass_end();
    return RR_TEX_SIDE0 - SCENE_OVER;
}

int32_t eng_scene_picture(void) { return RR_TEX_SIDE0 - (dots_only ? DOTS_MAIN : SCENE_MAIN); }
int32_t eng_scene_dots(eng_across *a)
{
    *a = beside;
    return apart ? RR_TEX_SIDE0 - DOTS_MAIN : 0;
}
int32_t eng_scene_round(int keep) { return RR_TEX_SIDE0 - (SCENE_ROUND + keep); }

int eng_scene_behind(int wide, eng_behind *b)
{
    const int fill = apart && wide > P->w, dots = dots_only && wide == P->w;        /* dots: the scene itself was drawn so, and has the layers */
    int32_t sub = sub_tex;
    if (!layers_told())
        return 0;
    if (fill) {
        /* first a pixel a dot; the sub screen is there so already (compose_scene) */
        const int line = middle_line();
        sub_tex = RR_TEX_SIDE0 - DOTS_SUB;
        peeling = 1;
        peel_from = RR_TEX_SIDE0 - DOTS_MAIN;
        dots_pass(SMALL_BEHIND, V_MAIN, P->w, 0);
        dots_apart(line);
        peeling = 0;
        if (any_state(need_sub)) {
            sub_tex = RR_TEX_SIDE0 - SUB_WIDE;
            dots_pass(SUB_WIDE, V_SUB, wide, RR_TEX_SIDE0 - DOTS_SUB);
        }
    } else if ((nareas || wide > P->w) && any_state(need_sub)) {
        sub_tex = RR_TEX_SIDE0 - SUB_WIDE;
        dots_pass(SUB_WIDE, V_SUB, wide, 0);
    }
    if (!dots)
        dots_pass(DOTS_WHO, V_WHO, wide, fill ? RR_TEX_SIDE0 - DOTS_MAIN : 0);
    peeling = 1;
    peel_from = RR_TEX_SIDE0 - (dots ? DOTS_MAIN : DOTS_WHO);
    dots_pass(DOTS_BEHIND, V_MAIN, wide, fill ? RR_TEX_SIDE0 - SMALL_BEHIND : 0);
    peeling = 0;
    sub_tex = sub;
    b->who = peel_from;
    b->under = b->behind = RR_TEX_SIDE0 - DOTS_BEHIND;
    return 1;
}

/* a layer it shows is of tiles with more than one texel to a dot */
static int fine_tiles(const eng_state *s)
{
    int n;
    for (n = 0; s->m != 7 && n < 4; n++) {
        const nshvc_layer *a = &s->l[n];
        if ((a->enabled_main || a->enabled_sub) && kind_of(s, n) == K_TILES && eng_tiles_of[a->tiles.id].tpp > 1)
            return 1;
    }
    return 0;
}

int32_t eng_scene_finer(int light, int w, int h)
{
    int r;
    rr_uniform *u;
    rr_cmd *d;
    for (r = 0; !P->plain && r < P->h; r++) {
        const eng_row *row = &P->rows[r];
        const eng_state *s = row->count ? &P->states[P->parts[row->first].state] : NULL;
        if (s && !s->blank && (hires_of(s) || fine_tiles(s)))
            rect_add(0.0f, (float)r, (float)P->w, (float)(r + 1));
    }
    if (!nrects)
        return 0;
    pass_begin(RR_TARGET_LIGHT, 0);
    F->passes[F->npasses - 1].layer = (uint32_t)light;
    F->passes[F->npasses - 1].width = (uint32_t)w;
    F->passes[F->npasses - 1].height = (uint32_t)h;
    d = fill_rects(&u);
    if (d) {
        u->f[3][3] = 1.0f;
        d->space = RR_SPACE_TARGET;
    }
    pass_end();
    return RR_TEX_LIGHT0 - light;
}

rr_cmd *eng_shader_pass(int program, int light, int w, int h, rr_uniform **u)
{
    rr_cmd *d;
    rr_pass *ps;
    pass_begin(light < 0 ? RR_TARGET_WINDOW : RR_TARGET_LIGHT, 0);
    ps = &F->passes[F->npasses - 1];
    ps->clear[3] = 1.0f;
    if (light >= 0) {
        ps->layer = (uint32_t)light;
        ps->width = (uint32_t)w;
        ps->height = (uint32_t)h;
        ps->more = (uint8_t)(rr_picture_shader_fills(program) - 1);
    } else {
        ps->samples = 1;
    }
    d = draw(program, u);
    d->space = RR_SPACE_TARGET;
    pass_end();
    return d;
}
rr_cmd *eng_shader_more(rr_uniform **u)
{
    const size_t was = F->ncmds - 1;
    rr_cmd *d = draw(F->cmds[was].program, u);
    const uint32_t own = d->uniform;
    **u = F->uniforms[F->cmds[was].uniform];
    *d = F->cmds[was];
    d->uniform = own;
    F->passes[F->npasses - 1].count++;
    return d;
}

void eng_compose(rr_frame *f, const eng_picture *p)
{
    const eng_picture_shader *shader = eng_shader_now();
    int fine, celled = 0, across = 1, down = 1;       /* celled: a dot's stretches, and not all its pixels (cells_plan) */
    F = f;
    P = p;
    raster_w = raster_h = raster_points = nareas = dots_only = apart = 0;
    nany_seen = 0;
    fine = shader ? 0 : fine_times(&across, &down);
    if (shader)
        shader->plan(f, p);
    else if (fine) {
        eng_scene_raster(p->w * across, p->h * down, 1);
        celled = cells_plan(across, down);
    }
    compose_scene(f, p);
    if (fine) {
        divert(1);
        if (celled)
            cells_show(across, down);
        else
            enlarged(RR_TEX_SIDE0 - SCENE_MAIN, across, down);
    }
    if (shader && f->npasses && f->passes[f->npasses - 1].target == RR_TARGET_WINDOW)
        shader->show(f, p);
    else
        shader = NULL;
    eng_shader_shown(shader);
}
