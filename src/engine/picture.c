/* picture.c: the game's picture calls. Tiles, maps, images and the palette
 * are textures on the GPU: a write here records only the texels that
 * changed, as a write in the frame being filled. What draw sets, and the
 * changes it makes by line, become the picture's states by row (each row a
 * run of parts, each part a state), which compose.c turns into the
 * renderer's draws. No pixel is made here. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "engine.h"
#include "host.h"
#include "inspect.h"
#include "picture.h"
#include "rr.h"

#define MAX_SPRITES 65536
#define MAX_SIDE 8192           /* a map's or image's width or height */
#define PAL_ROWS_MAX 16384u     /* the palette texture's rows: what the renderers' textures hold */
#define EXT_PAGES_MAX 12288u    /* entries 256 on, 256 to a page (a row of the palette texture): what a game can write; the rest
                                   of PAL_ROWS_MAX is the palette's versions and the pages a line change copies */

eng_tiles eng_tiles_of[ENG_OBJECTS];
eng_map eng_maps_of[ENG_OBJECTS];
eng_image eng_images_of[ENG_OBJECTS];
eng_mesh eng_meshes_of[ENG_OBJECTS];
uint32_t eng_ntiles = 1, eng_nmaps = 1, eng_nimages = 1, eng_nmeshes = 1;   /* 0: none */
eng_list eng_lists_of[ENG_LISTS];
uint32_t eng_nlists = 1;

/* three frames (6.23): one being filled, one the render thread may be running, and the last it ran, which it keeps for a
   read (rr.h) until it runs another */
#define FRAMES 3
static rr_frame frames[FRAMES];
static int cur;
static uint32_t ntextures = 1;

/* ---- this picture's settings ---- */
typedef struct { uint32_t line; int32_t column; uint32_t order; int field; int32_t value; } Change;
static Change *changes;
static size_t nchanges, cap_changes;

static nshvc_screen screen;
static int screen_set;
static nshvc_limits limits;
static uint8_t mode, bg3, mode_hires;
static nshvc_layer layers[4];
static nshvc_mode7 m7;
static nshvc_windows windows;
static nshvc_blend blend;
static nshvc_sprite *sprites;
static uint32_t nsprites, sprite_first;
static size_t cap_sprites;
static uint32_t palette[256];       /* kept between pictures: 15-bit BGR, or ENG_RGB | 0xRRGGBB */
/* entries 256 on (6.8), as kept, 256 to a page: grown by a write past entry 255, never shrunk; an entry never written is 0
   like the first 256 (black). A page's row of the palette texture is written when the page changed. */
static uint32_t *ext;
static uint32_t ext_pages;
static size_t cap_ext;
static uint8_t *ext_dirty;          /* a page written since it was last sent */
static size_t cap_ext_dirty;
static int show_main = 1, show_sub, sprite_interlace;
static eng_overlay overlays[NSHVC_OVERLAYS];   /* kept between pictures */
static eng_to_image *to_images;     /* this picture's lists drawn into images, in the order asked (6.16) */
static size_t nto_images, cap_to_images;
static uint32_t plain_lists[NSHVC_PICTURE_LISTS], nplain, plain_over;   /* (6.25) nshvc_picture_lists */
static int plain;
static int last_screen_w = 256, last_screen_h = 224;

static void *grow(void *p, size_t *cap, size_t want, size_t size)
{
    size_t c;
    void *n;
    if (want <= *cap)
        return p;
    c = *cap ? *cap : 1024;
    while (c < want)
        c *= 2;
    if (!(n = realloc(p, c * size))) {
        eng_report("nativeshvc", "no memory for %zu items", c);
        exit(70);
    }
    *cap = c;
    return n;
}

/* ---- textures ---- */
uint32_t eng_texture_id(void) { return ntextures++; }

void eng_texture_create(rr_frame *f, uint32_t id, uint32_t w, uint32_t h, int format, int flags)
{
    rr_tex_op *o;
    f->texops = (rr_tex_op *)grow(f->texops, &f->cap_texops, f->ntexops + 1, sizeof *f->texops);
    o = &f->texops[f->ntexops++];
    memset(o, 0, sizeof *o);
    o->id = id;
    o->op = RR_TEX_CREATE;
    o->format = (uint8_t)format;
    o->flags = (uint8_t)flags;
    o->w = w;
    o->h = h;
}

void eng_texture_array(rr_frame *f, uint32_t id, uint32_t w, uint32_t h, uint32_t layers, int flags)
{
    eng_texture_create(f, id, w, h, RR_BGRA8, flags | RR_TEX_ARRAY);
    f->texops[f->ntexops - 1].layers = layers;
}

uint8_t *eng_texture_write(rr_frame *f, uint32_t id, uint32_t x, uint32_t y, uint32_t w, uint32_t h, int bytes)
{
    rr_tex_op *o;
    size_t n = (size_t)w * h * (size_t)bytes, at = (f->upload_bytes + 15) & ~(size_t)15;
    f->texops = (rr_tex_op *)grow(f->texops, &f->cap_texops, f->ntexops + 1, sizeof *f->texops);
    f->upload = (uint8_t *)grow(f->upload, &f->upload_cap, at + n, 1);
    o = &f->texops[f->ntexops++];
    memset(o, 0, sizeof *o);
    o->id = id;
    o->op = RR_TEX_WRITE;
    o->x = x;
    o->y = y;
    o->w = w;
    o->h = h;
    o->at = at;
    o->bytes = n;
    f->upload_bytes = at + n;
    return f->upload + at;
}

/* ---- run-ahead (6.28, ahead.c) ----
   The GPU's objects have no read back, so for a game that may run ahead each object's contents are kept here as written
   (its texels, entries or vertices); what a step ahead replaces is noted, and written again when the real world is put
   back. The objects steps ahead make are the last of their kind: their ids go back too, and the next made there, the real
   update's, is the one left if it is made the same. */
enum { ART_TILES, ART_MAP, ART_IMAGE, ART_MESH, ART_KINDS, ART_LIST = ART_KINDS, ART_PALETTE, ART_OVERLAY };
static uint8_t *art_of[ART_KINDS][ENG_OBJECTS];
const uint32_t *eng_map_entries(uint32_t id) { return (const uint32_t *)art_of[ART_MAP][id]; }
static uint32_t ahead_from[ART_KINDS + 1];      /* the first of a kind the steps ahead made, or 0 */
static uint32_t left_to[ART_KINDS];             /* one past the last id left empty by them */

typedef struct { int kind; uint32_t id, x, y, w, h; size_t at; } Undo;
static Undo *undos;
static size_t nundos, cap_undos;
static uint8_t *undo_data;
static size_t undo_used, cap_undo_data;

/* the id for a new object. One draw makes past those of the steps ahead is the game's to keep: none of that kind go back */
static uint32_t art_id(int kind, uint32_t *next)
{
    if (eng_ahead && !ahead_from[kind])
        ahead_from[kind] = *next;
    else if (!eng_ahead)
        ahead_from[kind] = 0;
    return (*next)++;
}

/* an object newly made: its copy, empty as it is */
static void art_new(int kind, uint32_t id, size_t bytes)
{
    if (!eng_ahead_may())
        return;
    free(art_of[kind][id]);
    if (!(art_of[kind][id] = (uint8_t *)calloc(bytes, 1))) {
        eng_report("nativeshvc", "no memory for a copy of %zu bytes to run ahead", bytes);
        exit(70);
    }
}

/* whether a write to an object is put back: a step ahead's, and draw's to an object the steps made, which is left empty */
static int art_undone(int kind, uint32_t id) { return eng_ahead || (ahead_from[kind] && id >= ahead_from[kind]); }

/* notes what a step ahead is about to replace; the bytes to fill with it */
static uint8_t *undo_note(int kind, uint32_t id, uint32_t x, uint32_t y, uint32_t w, uint32_t h, size_t bytes)
{
    Undo *u;
    undo_used = (undo_used + 7) & ~(size_t)7;
    undos = (Undo *)grow(undos, &cap_undos, nundos + 1, sizeof *undos);
    undo_data = (uint8_t *)grow(undo_data, &cap_undo_data, undo_used + bytes, 1);
    u = &undos[nundos++];
    u->kind = kind;
    u->id = id;
    u->x = x;
    u->y = y;
    u->w = w;
    u->h = h;
    u->at = undo_used;
    undo_used += bytes;
    return undo_data + u->at;
}

/* a write of rows of `row` bytes, `from` in the copy and `pitch` apart, from `in`: the copy brought up to it */
static void art_write(int kind, uint32_t id, uint32_t x, uint32_t y, uint32_t w, uint32_t h, size_t from, size_t row, size_t rows, size_t pitch,
                      const void *in)
{
    uint8_t *art = art_of[kind][id], *old;
    size_t k;
    if (!art)
        return;
    art += from;
    if (art_undone(kind, id)) {
        old = undo_note(kind, id, x, y, w, h, row * rows);
        for (k = 0; k < rows; k++)
            memcpy(old + k * row, art + k * pitch, row);
    }
    for (k = 0; k < rows; k++)
        memcpy(art + k * pitch, (const uint8_t *)in + k * row, row);
}

/* a draw list as it was before a step ahead first changed it; its buffers go round between the two */
static struct { int held; eng_list was; } list_was[ENG_LISTS];

/* a step ahead is about to change a list (`whole`: to empty it). A list is one thread's at a time, as its filling is */
static void list_hold(uint32_t id, int whole)
{
    eng_list *l = &eng_lists_of[id], t;
    if (!eng_ahead || list_was[id].held || (ahead_from[ART_LIST] && id >= ahead_from[ART_LIST]))
        return;
    t = list_was[id].was;
    list_was[id].was = *l;
    list_was[id].held = 1;
    l->v = t.v;
    l->cap_v = t.cap_v;
    l->cmd = t.cmd;
    l->cap_c = t.cap_c;
    l->mw = t.mw;
    l->cap_mw = t.cap_mw;
    if (whole)
        return;
    t = list_was[id].was;
    l->v = (nshvc_vertex *)grow(l->v, &l->cap_v, t.nv, sizeof *l->v);
    l->cmd = (eng_list_cmd *)grow(l->cmd, &l->cap_c, t.nc, sizeof *l->cmd);
    l->mw = (float *)grow(l->mw, &l->cap_mw, t.nmw, sizeof *l->mw);
    if (t.nv)
        memcpy(l->v, t.v, t.nv * sizeof *l->v);
    if (t.nc)
        memcpy(l->cmd, t.cmd, t.nc * sizeof *l->cmd);
    if (t.nmw)
        memcpy(l->mw, t.mw, t.nmw * sizeof *l->mw);
}

/* a list as one just made, its buffers kept */
static void list_empty(eng_list *l)
{
    eng_list e;
    memset(&e, 0, sizeof e);
    e.v = l->v;
    e.cap_v = l->cap_v;
    e.cmd = l->cmd;
    e.cap_c = l->cap_c;
    e.mw = l->mw;
    e.cap_mw = l->cap_mw;
    e.samples = 8;
    *l = e;
}

/* ---- objects ---- */
nshvc_tiles nshvc_tiles_create(uint8_t bpp, uint32_t count, uint8_t tpp)
{
    static const char call[] = "nshvc_tiles_create";
    nshvc_tiles r = { 0 };
    eng_tiles *o;
    uint32_t s, most_rows, rows, cols;
    if (!eng_on(call, ENG_GAME))
        return r;
    if ((bpp != 2 && bpp != 4 && bpp != 8) || !count || !tpp || tpp > 16 || eng_ntiles == ENG_OBJECTS) {
        eng_report(call, "bpp %u, count %u, texels_per_pixel %u", bpp, count, tpp);
        return r;
    }
    /* the atlas: 16 tiles a row, more when it would be taller than MAX_SIDE;
       no more tiles than a MAX_SIDE square holds (nothing past that wraps) */
    s = 8u * tpp;
    most_rows = MAX_SIDE / s;
    if ((uint64_t)count > (uint64_t)most_rows * most_rows) {
        eng_report(call, "%u tiles of %u texels a side", count, s);
        return r;
    }
    o = &eng_tiles_of[eng_ntiles];
    cols = count < 16 ? count : 16;
    if ((count + cols - 1) / cols > most_rows)
        cols = (count + most_rows - 1) / most_rows;
    rows = (count + cols - 1) / cols;
    if (cols * s > MAX_SIDE) {
        eng_report(call, "%u tiles of %u texels a side", count, s);
        return r;
    }
    r.id = art_id(ART_TILES, &eng_ntiles);
    if (r.id < left_to[ART_TILES] && o->bpp == bpp && o->count == count && o->tpp == tpp)
        return r;
    o->tex = eng_texture_id();
    o->cols = cols;
    o->count = count;
    o->bpp = bpp;
    o->tpp = tpp;
    o->gen = 0;
    o->tile0_gen = 0;
    memset(o->tile0, 0, sizeof o->tile0);   /* a new texture reads 0 on every backend (rr.h) */
    free(o->cls);
    if (!(o->cls = (uint32_t *)calloc((count + 15) / 16, sizeof *o->cls))) {
        eng_report(call, "no memory for %u tiles' classes", count);
        exit(70);
    }
    eng_texture_create(&frames[cur], o->tex, o->cols * s, rows * s, RR_R8U, 0);
    art_new(ART_TILES, r.id, (size_t)count * s * s);
    return r;
}

/* tiles written, a byte a texel, a tile after the other */
static void tiles_put(eng_tiles *o, uint32_t first, uint32_t count, const uint8_t *tmp)
{
    uint32_t s = 8u * o->tpp, tb = s * s, n, a;
    /* each tile's class over all its texels, for the layers that draw only the tiles that need it */
    for (n = 0; n < count; n++) {
        const uint8_t *tx = tmp + (size_t)n * tb;
        uint32_t i, nz = 0, at = first + n;
        for (i = 0; i < tb; i++)
            nz += tx[i] != 0;
        o->cls[at >> 4] = (o->cls[at >> 4] & ~(3u << ((at & 15) * 2))) | (nz == 0 ? 0u : nz == tb ? 1u : 2u) << ((at & 15) * 2);
    }
    if (first == 0) {
        /* tile 0 as Mode 7 reads it outside the plane: the texel at each pixel's centre */
        uint8_t t0[64];
        uint32_t x, y;
        for (y = 0; y < 8; y++)
            for (x = 0; x < 8; x++)
                t0[y * 8 + x] = tmp[(size_t)(y * o->tpp + o->tpp / 2) * s + x * o->tpp + o->tpp / 2];
        if (memcmp(t0, o->tile0, sizeof t0)) {
            memcpy(o->tile0, t0, sizeof t0);
            o->tile0_gen++;
        }
    }
    /* a write for each run of tiles along a row of the atlas */
    for (a = first; a < first + count;) {
        uint32_t row = a / o->cols, b = (row + 1) * o->cols, k, y;
        uint8_t *out;
        if (b > first + count)
            b = first + count;
        out = eng_texture_write(&frames[cur], o->tex, (a % o->cols) * s, row * s, (b - a) * s, s, 1);
        for (y = 0; y < s; y++)
            for (k = a; k < b; k++)
                memcpy(out + (size_t)y * (b - a) * s + (size_t)(k - a) * s, tmp + (size_t)(k - first) * tb + (size_t)y * s, s);
        a = b;
    }
    o->gen++;
}

void nshvc_tiles_write(nshvc_tiles t, uint32_t first, const void *data, uint32_t count, nshvc_tile_format f)
{
    static const char call[] = "nshvc_tiles_write";
    static uint8_t *tmp;
    static size_t cap;
    eng_tiles *o;
    const uint8_t *in = (const uint8_t *)data;
    uint32_t s, tb, n;
    if (!eng_on(call, ENG_GAME))
        return;
    if (!t.id || t.id >= eng_ntiles || !data || (uint64_t)first + count > eng_tiles_of[t.id].count) {
        eng_report(call, "tile set %u, first %u, count %u", t.id, first, count);
        return;
    }
    if (!count)
        return;                         /* no tiles: nothing written */
    o = &eng_tiles_of[t.id];
    if ((f == NSHVC_TILES_PLANAR || f == NSHVC_TILES_MODE7) && o->tpp != 1) {
        eng_report(call, "the SNES's planar and Mode 7 formats have one texel a pixel");
        return;
    }
    s = 8u * o->tpp;
    tb = s * s;
    tmp = (uint8_t *)grow(tmp, &cap, (size_t)count * tb, 1);
    if (f != NSHVC_TILES_PLANAR) {
        memcpy(tmp, in, (size_t)count * tb);
    } else {
        for (n = 0; n < count; n++) {
            uint32_t y, x, p;
            for (y = 0; y < 8; y++)
                for (x = 0; x < 8; x++) {
                    uint32_t v = 0;
                    for (p = 0; p < o->bpp; p++) {
                        /* planes in pairs: 16 bytes a pair, two bytes a row */
                        uint8_t byte = in[(p / 2) * 16 + y * 2 + (p & 1)];
                        v |= (uint32_t)((byte >> (7 - x)) & 1) << p;
                    }
                    tmp[n * 64 + y * 8 + x] = (uint8_t)v;
                }
            in += o->bpp * 8u;
        }
    }
    art_write(ART_TILES, t.id, first, 0, count, 0, (size_t)first * tb, (size_t)count * tb, 1, 0, tmp);
    tiles_put(o, first, count, tmp);
}

nshvc_map nshvc_map_create(uint32_t w, uint32_t h)
{
    static const char call[] = "nshvc_map_create";
    nshvc_map r = { 0 };
    eng_map *o;
    if (!eng_on(call, ENG_GAME))
        return r;
    if (!w || !h || w > MAX_SIDE || h > MAX_SIDE || eng_nmaps == ENG_OBJECTS) {
        eng_report(call, "%u x %u", w, h);
        return r;
    }
    r.id = art_id(ART_MAP, &eng_nmaps);
    o = &eng_maps_of[r.id];
    if (r.id < left_to[ART_MAP] && o->w == w && o->h == h)
        return r;
    o->tex = eng_texture_id();
    o->w = w;
    o->h = h;
    o->gen = 0;
    eng_texture_create(&frames[cur], o->tex, w, h, RR_R32U, 0);
    art_new(ART_MAP, r.id, (size_t)w * h * 4);
    return r;
}

static uint32_t *map_args(const char *call, nshvc_map m, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const void *data)
{
    eng_map *o;
    if (!eng_on(call, ENG_GAME))
        return NULL;
    if (!m.id || m.id >= eng_nmaps || !data || !w || !h || (uint64_t)x + w > eng_maps_of[m.id].w || (uint64_t)y + h > eng_maps_of[m.id].h) {
        eng_report(call, "map %u, at %u,%u, %u x %u", m.id, x, y, w, h);
        return NULL;
    }
    o = &eng_maps_of[m.id];
    o->gen++;
    return (uint32_t *)(void *)eng_texture_write(&frames[cur], o->tex, x, y, w, h, 4);
}

/* a map's entries written, as the texture holds them */
static void map_wrote(nshvc_map m, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint32_t *out)
{
    size_t across = eng_maps_of[m.id].w;
    art_write(ART_MAP, m.id, x, y, w, h, (y * across + x) * 4, (size_t)w * 4, h, across * 4, out);
}

void nshvc_map_write(nshvc_map m, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const nshvc_map_entry *e)
{
    uint32_t *out = map_args("nshvc_map_write", m, x, y, w, h, e), k;
    if (!out)
        return;
    for (k = 0; k < w * h; k++, e++)
        out[k] = (uint32_t)e->tile | (uint32_t)(e->palette & 7) << 16 | (uint32_t)(e->priority != 0) << 19 |
                 (uint32_t)(e->hflip != 0) << 20 | (uint32_t)(e->vflip != 0) << 21;
    map_wrote(m, x, y, w, h, out);
}

void nshvc_map_write_snes(nshvc_map m, uint32_t x, uint32_t y, uint32_t w, uint32_t h, const uint16_t *words)
{
    uint32_t *out = map_args("nshvc_map_write_snes", m, x, y, w, h, words), k;
    if (!out)
        return;
    for (k = 0; k < w * h; k++) {
        uint32_t v = words[k];
        out[k] = (v & 0x3FF) | ((v >> 10) & 7) << 16 | ((v >> 13) & 1) << 19 | ((v >> 14) & 1) << 20 | ((v >> 15) & 1) << 21;
    }
    map_wrote(m, x, y, w, h, out);
}

/* makes room for entries up to first + count (a write past 255 grows the palette by whole pages) and marks the pages
   it covers as changed; 0 where the palette cannot hold them */
static int palette_reach(const char *call, uint32_t first, uint32_t count)
{
    uint64_t end = (uint64_t)first + count;
    uint32_t pages, lo, hi, k;
    if (!count || end <= 256)
        return end <= 256;
    pages = (uint32_t)((end - 256 + 255) / 256);
    if (pages > EXT_PAGES_MAX) {
        eng_report(call, "first %u, count %u: the palette holds %u entries", first, count, 256 + 256 * EXT_PAGES_MAX);
        return 0;
    }
    if (pages > ext_pages) {
        ext = (uint32_t *)grow(ext, &cap_ext, (size_t)pages * 256, 4);
        memset(ext + (size_t)ext_pages * 256, 0, ((size_t)pages - ext_pages) * 256 * 4);
        ext_dirty = (uint8_t *)grow(ext_dirty, &cap_ext_dirty, pages, 1);
        for (k = ext_pages; k < pages; k++)
            ext_dirty[k] = 1;
        ext_pages = pages;
    }
    lo = first < 256 ? 0 : (first - 256) >> 8;
    hi = (uint32_t)((end - 1 - 256) >> 8);
    for (k = lo; k <= hi; k++)
        ext_dirty[k] = 1;
    return 1;
}

/* a step ahead is about to write entries that palette_reach has made room for */
static void palette_hold(uint32_t first, uint32_t count)
{
    uint32_t i, *old;
    if (!eng_ahead || !count)
        return;
    old = (uint32_t *)(void *)undo_note(ART_PALETTE, 0, first, 0, count, 0, (size_t)count * 4);
    for (i = 0; i < count; i++) {
        uint32_t e = first + i, v = e < 256 ? palette[e] : ext[e - 256];
        memcpy(&old[i], &v, 4);
    }
}

void nshvc_palette_write(uint32_t first, uint32_t count, const uint16_t *c)
{
    uint32_t i;
    if (!eng_on("nshvc_palette_write", ENG_GAME))
        return;
    if (!c || !palette_reach("nshvc_palette_write", first, count)) {
        if (!c)
            eng_report("nshvc_palette_write", "first %u, count %u", first, count);
        return;
    }
    palette_hold(first, count);
    for (i = 0; i < count; i++) {
        uint64_t e = (uint64_t)first + i;
        if (e < 256)
            palette[e] = c[i] & 0x7FFFu;
        else
            ext[e - 256] = c[i] & 0x7FFFu;
    }
}

void nshvc_palette_write_rgb(uint32_t first, uint32_t count, const uint32_t *c)
{
    uint32_t i;
    if (!eng_on("nshvc_palette_write_rgb", ENG_GAME))
        return;
    if (!c || !palette_reach("nshvc_palette_write_rgb", first, count)) {
        if (!c)
            eng_report("nshvc_palette_write_rgb", "first %u, count %u", first, count);
        return;
    }
    palette_hold(first, count);
    for (i = 0; i < count; i++) {
        uint64_t e = (uint64_t)first + i;
        if (e < 256)
            palette[e] = ENG_RGB | (c[i] & 0xFFFFFFu);
        else
            ext[e - 256] = ENG_RGB | (c[i] & 0xFFFFFFu);
    }
}

nshvc_image nshvc_image_create(uint32_t w, uint32_t h, nshvc_image_format f)
{
    static const char call[] = "nshvc_image_create";
    nshvc_image r = { 0 };
    eng_image *o;
    if (!eng_on(call, ENG_GAME))
        return r;
    if (!w || !h || w > MAX_SIDE || h > MAX_SIDE || eng_nimages == ENG_OBJECTS || (f != NSHVC_IMAGE_INDEXED && f != NSHVC_IMAGE_RGBA)) {
        eng_report(call, "%u x %u", w, h);
        return r;
    }
    r.id = art_id(ART_IMAGE, &eng_nimages);
    o = &eng_images_of[r.id];
    if (r.id < left_to[ART_IMAGE] && o->w == w && o->h == h && o->format == (uint32_t)f)
        return r;
    o->tex = eng_texture_id();
    o->w = w;
    o->h = h;
    o->format = (uint32_t)f;
    /* a full-colour image can be drawn into (nshvc_draw_list_to_image), and is made so from the first */
    eng_texture_create(&frames[cur], o->tex, w, h, f == NSHVC_IMAGE_RGBA ? RR_BGRA8 : RR_R8U, f == NSHVC_IMAGE_RGBA ? RR_TEX_TARGET : 0);
    art_new(ART_IMAGE, r.id, (size_t)w * h * (f == NSHVC_IMAGE_RGBA ? 4 : 1));
    return r;
}

static void image_put(const eng_image *o, const void *texels)
{
    int bytes = o->format == NSHVC_IMAGE_RGBA ? 4 : 1;
    /* 0xAARRGGBB words are BGRA bytes */
    memcpy(eng_texture_write(&frames[cur], o->tex, 0, 0, o->w, o->h, bytes), texels, (size_t)o->w * o->h * (size_t)bytes);
}

void nshvc_image_write(nshvc_image i, const void *texels)
{
    static const char call[] = "nshvc_image_write";
    eng_image *o;
    size_t bytes;
    if (!eng_on(call, ENG_GAME))
        return;
    if (!i.id || i.id >= eng_nimages || !texels) {
        eng_report(call, "image %u", i.id);
        return;
    }
    o = &eng_images_of[i.id];
    bytes = (size_t)o->w * o->h * (o->format == NSHVC_IMAGE_RGBA ? 4 : 1);
    art_write(ART_IMAGE, i.id, 0, 0, 0, 0, 0, bytes, 1, 0, texels);
    image_put(o, texels);
}

/* ---- settings for this picture ---- */
#define IN_DRAW(call) eng_on(call, ENG_GAME)

void nshvc_screen_set(const nshvc_screen *s) { if (IN_DRAW("nshvc_screen_set") && s) { screen = *s; screen_set = 1; } }
void nshvc_limits_set(const nshvc_limits *l) { if (IN_DRAW("nshvc_limits_set") && l) limits = *l; }
void nshvc_mode_set(uint8_t m, uint8_t b3, uint8_t h) { if (IN_DRAW("nshvc_mode_set")) { mode = m & 7; bg3 = b3 != 0; mode_hires = h != 0; } }
void nshvc_mode7_set(const nshvc_mode7 *m)
{
    if (!IN_DRAW("nshvc_mode7_set") || !m)
        return;
    if (m->whole_map && m->map.id && m->map.id < eng_nmaps &&
        (eng_maps_of[m->map.id].w > ENG_PLANE_MOST / 8 || eng_maps_of[m->map.id].h > ENG_PLANE_MOST / 8))
        eng_report("nshvc_mode7_set", "a map of %u x %u: the plane is its first %d x %d tiles, the GPU's largest texture",
                   eng_maps_of[m->map.id].w, eng_maps_of[m->map.id].h, ENG_PLANE_MOST / 8, ENG_PLANE_MOST / 8);
    if (m->outside > 2) {
        /* 0 repeat, 1 transparent, 2 tile 0: no other. The rest is taken;
           outside stays as it was */
        uint8_t keep = m7.outside;
        eng_report("nshvc_mode7_set", "outside %u: kept at %u", m->outside, keep);
        m7 = *m;
        m7.outside = keep;
        return;
    }
    m7 = *m;
}
void nshvc_windows_set(const nshvc_windows *w) { if (IN_DRAW("nshvc_windows_set") && w) windows = *w; }
void nshvc_blend_set(const nshvc_blend *b) { if (IN_DRAW("nshvc_blend_set") && b) blend = *b; }

void nshvc_layer_set(uint8_t n, const nshvc_layer *l)
{
    if (!IN_DRAW("nshvc_layer_set") || !l)
        return;
    if (n > 3) {
        eng_report("nshvc_layer_set", "layer %u", n);
        return;
    }
    layers[n] = *l;
}

void nshvc_sprites_show(uint8_t main_screen, uint8_t sub_screen)
{
    if (IN_DRAW("nshvc_sprites_show")) {
        show_main = main_screen != 0;
        show_sub = sub_screen != 0;
    }
}

void nshvc_sprites_interlace(uint8_t on)
{
    if (IN_DRAW("nshvc_sprites_interlace"))
        sprite_interlace = on != 0;
}

void nshvc_sprites_set(const nshvc_sprite *list, uint32_t count, uint32_t first)
{
    static const char call[] = "nshvc_sprites_set";
    if (!IN_DRAW(call))
        return;
    if ((count && !list) || count > MAX_SPRITES) {
        eng_report(call, "%u sprites", count);
        return;
    }
    sprites = (nshvc_sprite *)grow(sprites, &cap_sprites, count, sizeof *sprites);
    if (count)
        memcpy(sprites, list, count * sizeof *sprites);
    nsprites = count;
    sprite_first = count ? first % count : 0;
}

/* a change from a line on; 0 (and nothing changed) for a value the field
   cannot take: Mode 7's outside is 0 repeat, 1 transparent, 2 tile 0 */
static int add_change(uint32_t line, int32_t column, int field, int32_t value)
{
    if (field == NSHVC_LINE_M7_OUTSIDE && (value < 0 || value > 2))
        return 0;
    if (field >= NSHVC_LINE_PALETTE && (int64_t)field - NSHVC_LINE_PALETTE >= 256 + 256 * (int64_t)EXT_PAGES_MAX)
        return 0;                       /* an entry past what the palette can hold */
    changes = (Change *)grow(changes, &cap_changes, nchanges + 1, sizeof *changes);
    changes[nchanges].line = line;
    changes[nchanges].column = column;
    changes[nchanges].order = (uint32_t)nchanges;
    changes[nchanges].field = field;
    changes[nchanges].value = value;
    nchanges++;
    return 1;
}

void nshvc_line(uint32_t line, nshvc_line_field f, int32_t v)
{
    if (IN_DRAW("nshvc_line") && !add_change(line, 0, (int)f, v))
        eng_report("nshvc_line", "line %u, field %d, value %d: not taken", line, (int)f, (int)v);
}
void nshvc_line_from(uint32_t line, int32_t c, nshvc_line_field f, int32_t v)
{
    if (IN_DRAW("nshvc_line_from") && !add_change(line, c, (int)f, v))
        eng_report("nshvc_line_from", "line %u, field %d, value %d: not taken", line, (int)f, (int)v);
}
void nshvc_lines(uint32_t first, uint32_t count, nshvc_line_field f, const int32_t *v)
{
    uint32_t i, bad = 0, at = 0;
    if (!IN_DRAW("nshvc_lines") || !v)
        return;
    if ((uint64_t)first + count > (uint64_t)UINT32_MAX + 1) {
        eng_report("nshvc_lines", "first %u, count %u", first, count);   /* lines past the last there is: none wrap to the top */
        return;
    }
    for (i = 0; i < count; i++)
        if (!add_change(first + i, 0, (int)f, v[i]) && !bad++)
            at = first + i;
    if (bad)
        eng_report("nshvc_lines", "field %d: %u values not taken, the first at line %u", (int)f, bad, at);   /* one report a call */
}

/* (6.38) the lines whose fixed colour fades: colours with ENG_FADES, 0 where a line has none */
#define FADE_LINES 16384
static uint32_t *fade_lines;
static size_t cap_fade_lines;
static uint32_t nfade_lines;

void nshvc_fixed_fade(uint32_t first, uint32_t count, const uint32_t *colours)
{
    uint32_t i, k;
    if (!IN_DRAW("nshvc_fixed_fade") || !colours || !count)
        return;
    if (first >= FADE_LINES || count > FADE_LINES - first) {
        eng_report("nshvc_fixed_fade", "first %u, count %u: a picture has at most %d lines", first, count, FADE_LINES);
        return;
    }
    fade_lines = (uint32_t *)grow(fade_lines, &cap_fade_lines, first + count, sizeof *fade_lines);
    for (; nfade_lines < first + count; nfade_lines++)
        fade_lines[nfade_lines] = 0;
    for (i = 0; i < count; i++) {
        uint32_t c = 0;
        for (k = 0; k < 30; k += 10) {
            uint32_t part = (colours[i] >> k) & 1023;
            c |= (part < 31 * 32 ? part : 31 * 32) << k;
        }
        fade_lines[first + i] = c | ENG_FADES;
    }
}

/* the fixed colour in the middle of picture row r, its line counted from row oy on; 0: it does not fade there */
static uint32_t fade_of(int r, int oy)
{
    return r >= oy && (uint32_t)(r - oy) < nfade_lines ? fade_lines[r - oy] : 0;
}

void nshvc_overlay_set(uint32_t id, nshvc_image i, const float corners[6], float alpha)
{
    static const char call[] = "nshvc_overlay_set";
    if (!eng_on(call, ENG_GAME))
        return;
    if (id >= NSHVC_OVERLAYS || (i.id && (i.id >= eng_nimages || eng_images_of[i.id].format != NSHVC_IMAGE_RGBA)) || (i.id && !corners)) {
        eng_report(call, "overlay %u, image %u", id, i.id);
        return;
    }
    if (eng_ahead)
        memcpy(undo_note(ART_OVERLAY, id, 0, 0, 0, 0, sizeof overlays[id]), &overlays[id], sizeof overlays[id]);
    overlays[id].image = i.id;
    if (i.id)
        memcpy(overlays[id].corners, corners, sizeof overlays[id].corners);
    overlays[id].alpha = alpha < 0 ? 0 : alpha > 1 ? 1 : alpha;
}

/* ---- draw lists ---- */
#define LIST_ROLES (ENG_GAME | ENG_JOB)

nshvc_draw_list nshvc_draw_list_create(void)
{
    static const char call[] = "nshvc_draw_list_create";
    nshvc_draw_list r = { 0 };
    if (!eng_on(call, ENG_GAME))
        return r;
    if (eng_nlists == ENG_LISTS) {
        eng_report(call, "more than %d lists", ENG_LISTS - 1);
        return r;
    }
    r.id = art_id(ART_LIST, &eng_nlists);
    eng_lists_of[r.id].samples = 8;
    return r;
}

static eng_list *list_named(const char *call, nshvc_draw_list d)
{
    if (!eng_on(call, LIST_ROLES))
        return NULL;
    if (!d.id || d.id >= eng_nlists) {
        eng_report(call, "list %u", d.id);
        return NULL;
    }
    return &eng_lists_of[d.id];
}

/* a list about to be changed */
static eng_list *list_of(const char *call, nshvc_draw_list d)
{
    eng_list *l = list_named(call, d);
    if (l)
        list_hold(d.id, 0);
    return l;
}

void nshvc_draw_list_clear(nshvc_draw_list d, uint32_t width, uint32_t height)
{
    eng_list *l = list_named("nshvc_draw_list_clear", d);
    if (!l)
        return;
    if (!width || !height || width > 16384 || height > 16384) {
        eng_report("nshvc_draw_list_clear", "%u x %u", width, height);
        return;
    }
    list_hold(d.id, 1);
    l->w = width;
    l->h = height;
    l->nv = l->nc = l->nmw = 0;
    l->rule = NSHVC_FILL_SMOOTH;
    memset(&l->state, 0, sizeof l->state);
}

void nshvc_draw_samples(nshvc_draw_list d, uint32_t samples)
{
    eng_list *l = list_of("nshvc_draw_samples", d);
    if (!l)
        return;
    if (samples != 1 && samples != 2 && samples != 4 && samples != 8 && samples != 16) {
        eng_report("nshvc_draw_samples", "%u samples", samples);
        return;
    }
    l->samples = samples;
}

void nshvc_draw_state_set(nshvc_draw_list d, const nshvc_draw_state *s)
{
    eng_list *l = list_of("nshvc_draw_state_set", d);
    if (!l)
        return;
    if (!s) {
        memset(&l->state, 0, sizeof l->state);
        return;
    }
    if (s->cull > NSHVC_CULL_FRONT) {
        eng_report("nshvc_draw_state_set", "cull %u", s->cull);
        return;
    }
    l->state = *s;
}

void nshvc_draw_depth_own(nshvc_draw_list d, uint32_t on)
{
    eng_list *l = list_of("nshvc_draw_depth_own", d);
    if (l)
        l->own = on != 0;
}

void nshvc_draw_depth_order(nshvc_draw_list d, nshvc_depth_order order)
{
    eng_list *l = list_of("nshvc_draw_depth_order", d);
    if (!l)
        return;
    if (order != NSHVC_DEPTH_NEAR_0 && order != NSHVC_DEPTH_NEAR_1) {
        eng_report("nshvc_draw_depth_order", "order %d", (int)order);
        return;
    }
    l->order = (uint32_t)order;
}

void nshvc_draw_list_to_image(nshvc_draw_list d, nshvc_image target)
{
    static const char call[] = "nshvc_draw_list_to_image";
    if (!eng_on(call, ENG_GAME))
        return;
    if (!d.id || d.id >= eng_nlists || !target.id || target.id >= eng_nimages || eng_images_of[target.id].format != NSHVC_IMAGE_RGBA) {
        eng_report(call, "list %u, image %u", d.id, target.id);
        return;
    }
    to_images = (eng_to_image *)grow(to_images, &cap_to_images, nto_images + 1, sizeof *to_images);
    to_images[nto_images].list = d.id;
    to_images[nto_images].image = target.id;
    nto_images++;
}

void nshvc_picture_lists(const nshvc_draw_list *lists, uint32_t count, uint32_t over)
{
    static const char call[] = "nshvc_picture_lists";
    uint32_t i;
    if (!eng_on(call, ENG_GAME))
        return;
    if ((count && !lists) || count > NSHVC_PICTURE_LISTS) {
        eng_report(call, "%u lists", count);
        return;
    }
    plain = 1;
    plain_over = over;
    nplain = 0;
    for (i = 0; i < count; i++) {
        if (!lists[i].id || lists[i].id >= eng_nlists)
            eng_report(call, "list %u", lists[i].id);
        else
            plain_lists[nplain++] = lists[i].id;
    }
}

void nshvc_draw_rule(nshvc_draw_list d, nshvc_fill_rule r)
{
    eng_list *l = list_of("nshvc_draw_rule", d);
    if (!l)
        return;
    l->rule = (uint32_t)r;
}

#define MAX_SHADERS 256
static uint32_t nshaders = 1;
static char *shader_ahead[MAX_SHADERS];     /* the name of one a step ahead loaded: the same one for the next that asks */

nshvc_shader nshvc_shader_load(const char *name)
{
    static const char call[] = "nshvc_shader_load";
    nshvc_shader r = { 0 };
    char path[256];
    nshvc_asset a;
    uint8_t *code = NULL;
    size_t size = 0, cap = 0;
    rr_frame *f = &frames[cur];
    if (!eng_on(call, ENG_GAME))
        return r;
    if (!name || nshaders == MAX_SHADERS) {
        eng_report(call, "shader %s", name ? name : "(none)");
        return r;
    }
    for (r.id = 1; r.id < nshaders; r.id++)
        if (shader_ahead[r.id] && !strcmp(shader_ahead[r.id], name))
            return r;
    r.id = 0;
    snprintf(path, sizeof path, "shaders/%s.%s", name, rr_shader_ext());
    a = nshvc_asset_open(path);
    if (!a.id && rr_shader_ext_source()) {
        /* a package made before its shaders were compiled as it was built (6.17): the source, compiled as the game runs */
        static int said;
        char compiled[256];
        snprintf(compiled, sizeof compiled, "%s", path);
        snprintf(path, sizeof path, "shaders/%s.%s", name, rr_shader_ext_source());
        a = nshvc_asset_open(path);
        if (a.id && !said++)
            fprintf(stderr, "nativeshvc: %s: no %s in the game's package: its source is compiled as the game runs (tools/nshvc-shaders compiles "
                            "it as the game is built)\n", call, compiled);
    }
    if (!a.id) {
        eng_report(call, "no %s in the game's package", path);
        return r;
    }
    for (;;) {
        uint32_t n;
        if (size == cap) {
            uint8_t *g;
            cap = cap ? cap * 2 : 65536;
            if (!(g = (uint8_t *)realloc(code, cap)))
                exit(70);
            code = g;
        }
        n = nshvc_asset_read(a, code + size, (uint32_t)(cap - size));
        if (!n)
            break;
        size += n;
    }
    nshvc_asset_close(a);
    r.id = nshaders++;
    if (eng_ahead && (shader_ahead[r.id] = (char *)malloc(strlen(name) + 1)))
        strcpy(shader_ahead[r.id], name);
    f->shaders = (rr_shader_load *)grow(f->shaders, &f->cap_shaders, (size_t)f->nshaders + 1, sizeof *f->shaders);
    f->shaders[f->nshaders].id = r.id;
    f->shaders[f->nshaders].code = code;   /* kept: the backend owns it from here */
    f->shaders[f->nshaders].size = size;
    f->nshaders++;
    return r;
}

static void cmd_state(eng_list_cmd *c, const nshvc_draw_state *st)
{
    if (!st)
        return;
    c->cull = st->cull <= NSHVC_CULL_FRONT ? st->cull : 0;
    c->front_ccw = st->front_ccw != 0;
    c->keep = st->depth_keep != 0;
    c->bias = st->depth_bias == st->depth_bias ? roundf(st->depth_bias) : 0.0f;
    c->slope = st->depth_slope == st->depth_slope ? st->depth_slope : 0.0f;
}

static void list_add(eng_list *l, const nshvc_vertex *v, uint32_t count, uint32_t lines, const nshvc_material *m, const nshvc_draw_state *st)
{
    eng_list_cmd *c;
    size_t k;
    if (count > SIZE_MAX / 2 / sizeof *l->v - l->nv) {
        /* more than memory can index (a 32-bit size_t's): none wraps, none taken */
        eng_report("nativeshvc", "a draw list of %zu vertices, and %u more", l->nv, count);
        return;
    }
    l->v = (nshvc_vertex *)grow(l->v, &l->cap_v, l->nv + count, sizeof *l->v);
    l->cmd = (eng_list_cmd *)grow(l->cmd, &l->cap_c, l->nc + 1, sizeof *l->cmd);
    memcpy(l->v + l->nv, v, count * sizeof *v);
    if (l->rule == NSHVC_FILL_EXACT)
        /* the exact rule: vertices on the list's whole pixels */
        for (k = 0; k < count; k++) {
            nshvc_vertex *o = &l->v[l->nv + k];
            o->x = floorf(o->x + 0.5f);
            o->y = floorf(o->y + 0.5f);
        }
    c = &l->cmd[l->nc++];
    memset(c, 0, sizeof *c);
    c->first = (uint32_t)l->nv;
    c->count = count;
    c->lines = lines;
    cmd_state(c, st);
    if (m) {
        if (m->image.id && m->image.id < eng_nimages)
            c->image = m->image.id;
        else if (m->image.id)
            eng_report("nshvc_draw", "image %u", m->image.id);
        c->shader = m->shader.id;
        memcpy(c->inputs, m->inputs, sizeof c->inputs);
    }
    l->nv += count;
}

void nshvc_draw_tris(nshvc_draw_list d, const nshvc_vertex *v, uint32_t count, const nshvc_material *m)
{
    eng_list *l = list_of("nshvc_draw_tris", d);
    if (!l || !count)
        return;
    if (!v || count % 3) {
        eng_report("nshvc_draw_tris", "%u vertices", count);
        return;
    }
    list_add(l, v, count, 0, m, &l->state);
}

/* ---- meshes ---- */
nshvc_mesh nshvc_mesh_create(uint32_t max_vertices)
{
    static const char call[] = "nshvc_mesh_create";
    nshvc_mesh r = { 0 };
    eng_mesh *o;
    uint32_t words, rows;
    if (!eng_on(call, ENG_GAME))
        return r;
    if (!max_vertices || max_vertices > 262144 || eng_nmeshes == ENG_OBJECTS) {
        eng_report(call, "%u vertices", max_vertices);
        return r;
    }
    r.id = art_id(ART_MESH, &eng_nmeshes);
    o = &eng_meshes_of[r.id];
    if (r.id < left_to[ART_MESH] && o->max == max_vertices)
        return r;
    o->tex = eng_texture_id();
    o->max = max_vertices;
    o->count = 0;
    words = max_vertices * 6;
    rows = (words + ENG_MESH_WIDTH - 1) / ENG_MESH_WIDTH;
    eng_texture_create(&frames[cur], o->tex, ENG_MESH_WIDTH, rows, RR_R32U, 0);
    art_new(ART_MESH, r.id, (size_t)max_vertices * sizeof(nshvc_mesh_vertex));
    return r;
}

static void mesh_put(eng_mesh *o, const void *v, uint32_t count)
{
    uint32_t words, whole, k;
    uint32_t *out;
    o->count = count;
    if (!count)
        return;
    /* the vertices' words, packed six each from the texture's first word: whole rows, then the part of the last */
    words = count * 6;
    whole = words / ENG_MESH_WIDTH;
    if (whole) {
        out = (uint32_t *)(void *)eng_texture_write(&frames[cur], o->tex, 0, 0, ENG_MESH_WIDTH, whole, 4);
        memcpy(out, v, (size_t)whole * ENG_MESH_WIDTH * 4);
    }
    k = words - whole * ENG_MESH_WIDTH;
    if (k) {
        out = (uint32_t *)(void *)eng_texture_write(&frames[cur], o->tex, 0, whole, k, 1, 4);
        memcpy(out, (const uint32_t *)(const void *)v + (size_t)whole * ENG_MESH_WIDTH, (size_t)k * 4);
    }
}

void nshvc_mesh_write(nshvc_mesh m, const nshvc_mesh_vertex *v, uint32_t count)
{
    static const char call[] = "nshvc_mesh_write";
    eng_mesh *o;
    if (!eng_on(call, ENG_GAME))
        return;
    if (!m.id || m.id >= eng_nmeshes || (count && !v) || count % 3 || count > eng_meshes_of[m.id].max) {
        eng_report(call, "mesh %u, %u vertices", m.id, count);
        return;
    }
    o = &eng_meshes_of[m.id];
    if (art_undone(ART_MESH, m.id) && art_of[ART_MESH][m.id]) {
        /* what is replaced: all it held, as its count goes back too */
        size_t held = (size_t)o->count * sizeof *v;
        uint8_t *old = undo_note(ART_MESH, m.id, 0, 0, o->count, 0, held);
        if (held)
            memcpy(old, art_of[ART_MESH][m.id], held);
    }
    if (count && art_of[ART_MESH][m.id])
        memcpy(art_of[ART_MESH][m.id], v, count * sizeof *v);
    mesh_put(o, v, count);
}

void nshvc_draw_mesh(nshvc_draw_list d, nshvc_mesh m, const nshvc_view *view, const nshvc_instance *inst, uint32_t count,
                     const nshvc_material *mat)
{
    eng_list *l = list_of("nshvc_draw_mesh", d);
    eng_list_cmd *c;
    float *w;
    uint32_t k;
    if (!l || !count)
        return;
    if (!m.id || m.id >= eng_nmeshes || !view || !inst || !(view->near > 0.0f) || count > 1u << 24) {
        eng_report("nshvc_draw_mesh", "mesh %u, %u instances", m.id, count);
        return;
    }
    l->mw = (float *)grow(l->mw, &l->cap_mw, l->nmw + ENG_VIEW_WORDS + (size_t)count * 4, sizeof *l->mw);
    l->cmd = (eng_list_cmd *)grow(l->cmd, &l->cap_c, l->nc + 1, sizeof *l->cmd);
    w = l->mw + l->nmw;
    memset(w, 0, ENG_VIEW_WORDS * sizeof *w);
    memcpy(w, view->eye, 3 * sizeof *w);
    memcpy(w + 3, view->rot, 9 * sizeof *w);
    w[12] = view->f; w[13] = view->cx; w[14] = view->cy; w[15] = view->near;
    w[16] = view->depth_a; w[17] = view->depth_b; w[18] = view->depth_max;
    for (k = 0; k < count; k++)
        memcpy(w + ENG_VIEW_WORDS + (size_t)k * 4, &inst[k], 4 * sizeof *w);
    c = &l->cmd[l->nc++];
    memset(c, 0, sizeof *c);
    cmd_state(c, &l->state);
    c->mesh = m.id;
    c->ninst = count;
    c->moff = (uint32_t)l->nmw;
    if (mat) {
        if (mat->image.id && mat->image.id < eng_nimages)
            c->image = mat->image.id;
        else if (mat->image.id)
            eng_report("nshvc_draw", "image %u", mat->image.id);
        c->shader = mat->shader.id;
        memcpy(c->inputs, mat->inputs, sizeof c->inputs);
    }
    l->nmw += ENG_VIEW_WORDS + (size_t)count * 4;
}

void nshvc_draw_lines(nshvc_draw_list d, const nshvc_vertex *v, uint32_t count, const nshvc_material *m)
{
    eng_list *l = list_of("nshvc_draw_lines", d);
    if (!l || !count)
        return;
    if (!v || count % 2) {
        eng_report("nshvc_draw_lines", "%u vertices", count);
        return;
    }
    list_add(l, v, count, 1, m, NULL);
}

void nshvc_draw_image(nshvc_draw_list d, nshvc_image i, const nshvc_rect *to, const nshvc_material *m)
{
    eng_list *l = list_of("nshvc_draw_image", d);
    nshvc_material mm;
    nshvc_vertex q[6];
    float w, h;
    int k;
    if (!l)
        return;
    if (!i.id || i.id >= eng_nimages || !to) {
        eng_report("nshvc_draw_image", "image %u", i.id);
        return;
    }
    if (m)
        mm = *m;
    else
        memset(&mm, 0, sizeof mm);
    w = (float)eng_images_of[i.id].w;
    h = (float)eng_images_of[i.id].h;
    mm.image = i;
    memset(q, 0, sizeof q);
    q[0].x = to->x0; q[0].y = to->y0;
    q[1].x = to->x1; q[1].y = to->y0; q[1].u = w;
    q[2].x = to->x0; q[2].y = to->y1; q[2].v = h;
    q[3] = q[2];
    q[4] = q[1];
    q[5].x = to->x1; q[5].y = to->y1; q[5].u = w; q[5].v = h;
    for (k = 0; k < 6; k++) {
        q[k].w = 1.0f;
        q[k].colour = 0xFFFFFFFFu;
    }
    list_add(l, q, 6, 0, &mm, NULL);
    if (l->nc)
        l->cmd[l->nc - 1].front = 1;      /* its z is the list's nearest end, set when the list is composed (compose.c) */
}

/* ---- run-ahead: the objects as the real update left them ---- */
void eng_picture_undo(void)
{
    uint32_t i, k;
    size_t n;
    for (n = nundos; n-- > 0;) {
        const Undo *u = &undos[n];
        const uint8_t *old = undo_data + u->at;
        switch (u->kind) {
        case ART_TILES:
            memcpy(art_of[ART_TILES][u->id] + (size_t)u->x * 64 * eng_tiles_of[u->id].tpp * eng_tiles_of[u->id].tpp, old,
                   (size_t)u->w * 64 * eng_tiles_of[u->id].tpp * eng_tiles_of[u->id].tpp);
            tiles_put(&eng_tiles_of[u->id], u->x, u->w, old);
            break;
        case ART_MAP: {
            eng_map *o = &eng_maps_of[u->id];
            for (k = 0; k < u->h; k++)
                memcpy(art_of[ART_MAP][u->id] + (((size_t)u->y + k) * o->w + u->x) * 4, old + (size_t)k * u->w * 4, (size_t)u->w * 4);
            memcpy(eng_texture_write(&frames[cur], o->tex, u->x, u->y, u->w, u->h, 4), old, (size_t)u->w * u->h * 4);
            o->gen++;
            break;
        }
        case ART_IMAGE: {
            const eng_image *o = &eng_images_of[u->id];
            memcpy(art_of[ART_IMAGE][u->id], old, (size_t)o->w * o->h * (o->format == NSHVC_IMAGE_RGBA ? 4 : 1));
            image_put(o, old);
            break;
        }
        case ART_MESH:
            if (u->w)
                memcpy(art_of[ART_MESH][u->id], old, u->w * sizeof(nshvc_mesh_vertex));
            mesh_put(&eng_meshes_of[u->id], old, u->w);
            break;
        case ART_PALETTE:
            palette_reach("nativeshvc", u->x, u->w);    /* its pages sent again */
            for (k = 0; k < u->w; k++)
                memcpy(u->x + k < 256 ? &palette[u->x + k] : &ext[u->x + k - 256], old + (size_t)k * 4, 4);
            break;
        case ART_OVERLAY:
            memcpy(&overlays[u->id], old, sizeof overlays[0]);
            break;
        }
    }
    nundos = undo_used = 0;
    for (i = 1; i < eng_nlists; i++)
        if (list_was[i].held) {
            eng_list t = eng_lists_of[i];
            eng_lists_of[i] = list_was[i].was;
            list_was[i].was = t;
            list_was[i].held = 0;
        }
    if (ahead_from[ART_IMAGE])
        for (i = ahead_from[ART_IMAGE]; i < eng_nimages; i++)
            image_put(&eng_images_of[i], art_of[ART_IMAGE][i]);     /* empty again if a list was drawn into it */
    if (ahead_from[ART_LIST])
        for (i = ahead_from[ART_LIST]; i < eng_nlists; i++)
            list_empty(&eng_lists_of[i]);
    for (k = 0; k <= ART_KINDS; k++)
        if (ahead_from[k]) {
            uint32_t *next = k == ART_TILES ? &eng_ntiles : k == ART_MAP ? &eng_nmaps : k == ART_IMAGE ? &eng_nimages
                             : k == ART_MESH ? &eng_nmeshes : &eng_nlists;
            if (k < ART_KINDS && left_to[k] < *next)
                left_to[k] = *next;
            *next = ahead_from[k];
            ahead_from[k] = 0;
        }
}

/* ---- the picture's states ---- */
/* whether change x goes after y: by line, then column, then the order made (each change's own, so the order is whole) */
static int change_after(const Change *x, const Change *y)
{
    if (x->line != y->line)
        return x->line > y->line;
    if (x->column != y->column)
        return x->column > y->column;
    return x->order > y->order;
}

/* the changes in that order: a merge of the runs already in order, which a game's changes mostly are (one run, or a
   run for each kind of change it makes down the picture) */
static Change *changes_tmp;
static size_t cap_changes_tmp;
static void changes_sort(void)
{
    size_t width, i;
    Change *a = changes, *b;
    for (i = 1; i < nchanges && !change_after(&a[i - 1], &a[i]); i++)
        ;
    if (i >= nchanges)
        return;
    changes_tmp = (Change *)grow(changes_tmp, &cap_changes_tmp, nchanges, sizeof *changes_tmp);
    b = changes_tmp;
    for (width = 1; width < nchanges; width *= 2) {
        for (i = 0; i < nchanges; i += 2 * width) {
            size_t lo = i, mid = i + width < nchanges ? i + width : nchanges, hi = i + 2 * width < nchanges ? i + 2 * width : nchanges;
            size_t p = lo, q = mid, k = lo;
            if (mid == hi || !change_after(&a[mid - 1], &a[mid])) {
                memcpy(b + lo, a + lo, (hi - lo) * sizeof *a);
                continue;
            }
            while (p < mid && q < hi)
                b[k++] = change_after(&a[p], &a[q]) ? a[q++] : a[p++];
            memcpy(b + k, a + p, (mid - p) * sizeof *a);
            k += mid - p;
            memcpy(b + k, a + q, (hi - q) * sizeof *a);
        }
        { Change *x = a; a = b; b = x; }
    }
    if (a != changes)
        memcpy(changes, a, nchanges * sizeof *a);
}

/* Entries 256 on under line changes (6.8). A version of the palette is the 256 entries copied (pals) and, for the
   pages past them, a table of the row each page is in: a page a change touches is copied to a row of its own (the
   first change to it at a column), the rest keep their rows, so a version costs the pages it changed. Rows here are
   relative to the first row of the extension (ext_row0, known once the texture's size is). */
static uint32_t build_pages;            /* the pages this picture reads: those the game wrote, and those a line change names */
static uint32_t *cow;                   /* the copied pages' entries, as kept */
static size_t cap_cow;
static uint32_t ncow;
static uint32_t *cur_row;               /* each page's row now: its own below build_pages, else a copy's */
static size_t cap_cur_row;
static uint32_t *page_group;            /* the group of changes that last copied each page */
static size_t cap_page_group;
static uint32_t group;                  /* the group of changes being applied: those at one column together */

static void ext_line(uint32_t e, uint32_t v)
{
    uint32_t page = e >> 8, *dst;
    if (page_group[page] != group) {
        cow = (uint32_t *)grow(cow, &cap_cow, ((size_t)ncow + 1) * 256, 4);
        dst = cow + (size_t)ncow * 256;
        if (cur_row[page] >= build_pages)
            memcpy(dst, cow + (size_t)(cur_row[page] - build_pages) * 256, 256 * 4);
        else if (page < ext_pages)
            memcpy(dst, ext + (size_t)page * 256, 256 * 4);
        else
            memset(dst, 0, 256 * 4);
        cur_row[page] = build_pages + ncow++;
        page_group[page] = group;
    }
    cow[(size_t)(cur_row[page] - build_pages) * 256 + (e & 255)] = v;
}

static void apply(eng_state *n, uint32_t *pal, int field, int32_t v, uint32_t line, int *pal_changed)
{
    int i = field & 3;
    if (field >= NSHVC_LINE_PALETTE) {
        int e = field - NSHVC_LINE_PALETTE;
        if (e < 256) {
            pal[e] = (uint32_t)v & 0x7FFFu;     /* a 15-bit colour, as nshvc_palette_write takes */
            *pal_changed = 1;
        } else {
            ext_line((uint32_t)e - 256, (uint32_t)v & 0x7FFFu);
            *pal_changed = 1;
        }
    } else if (field < NSHVC_LINE_SCROLL_Y) {
        n->l[i].scroll_x = v;
    } else if (field < NSHVC_LINE_MAIN) {
        n->l[i].scroll_y = v;
    } else if (field < NSHVC_LINE_SUB) {
        n->l[i].enabled_main = (uint8_t)v;
    } else if (field < NSHVC_LINE_WIN1_LEFT) {
        n->l[i].enabled_sub = (uint8_t)v;
    } else switch (field) {
    case NSHVC_LINE_WIN1_LEFT: n->w.w[0].left = v; break;
    case NSHVC_LINE_WIN1_RIGHT: n->w.w[0].right = v; break;
    case NSHVC_LINE_WIN2_LEFT: n->w.w[1].left = v; break;
    case NSHVC_LINE_WIN2_RIGHT: n->w.w[1].right = v; break;
    case NSHVC_LINE_FIXED: n->b.fixed_bgr15 = (uint16_t)v; break;
    case NSHVC_LINE_BRIGHTNESS: n->bright = v & 15; break;
    case NSHVC_LINE_BRIGHTNESS_SUB: n->bright_sub = v & 255; break;
    case NSHVC_LINE_MODE: n->m = v & 7; break;
    case NSHVC_LINE_SPRITES_MAIN: n->sprites_main = v != 0; break;
    case NSHVC_LINE_SPRITES_SUB: n->sprites_sub = v != 0; break;
    case NSHVC_LINE_M7_A: n->m7.a = (int16_t)v; break;
    case NSHVC_LINE_M7_B: n->m7.b = (int16_t)v; break;
    case NSHVC_LINE_M7_C: n->m7.c = (int16_t)v; break;
    case NSHVC_LINE_M7_D: n->m7.d = (int16_t)v; break;
    case NSHVC_LINE_M7_CENTRE_X: n->m7.centre_x = (int16_t)v; break;
    case NSHVC_LINE_M7_CENTRE_Y: n->m7.centre_y = (int16_t)v; break;
    case NSHVC_LINE_M7_SCROLL_X: n->m7.scroll_x = (int16_t)v; break;
    case NSHVC_LINE_M7_SCROLL_Y: n->m7.scroll_y = (int16_t)v; break;
    case NSHVC_LINE_M7_OUTSIDE: n->m7.outside = (uint8_t)v; break;
    case NSHVC_LINE_M7_FLIP_X: n->m7.flip_x = (uint8_t)v; break;
    case NSHVC_LINE_M7_FLIP_Y: n->m7.flip_y = (uint8_t)v; break;
    case NSHVC_LINE_M7_EXTBG: n->m7.extbg = (uint8_t)v; break;
    case NSHVC_LINE_BLANK: n->blank = v != 0; break;
    case NSHVC_LINE_BG3_PRIORITY: n->b3 = v != 0; break;
    case NSHVC_LINE_HIRES: n->hires = v != 0; break;
    case NSHVC_LINE_SUBTRACT: n->b.subtract = (uint8_t)v; break;
    case NSHVC_LINE_HALF: n->b.half = (uint8_t)v; break;
    case NSHVC_LINE_USE_FIXED: n->b.use_fixed = (uint8_t)v; break;
    case NSHVC_LINE_BLEND_LAYERS: n->b.layers = (uint8_t)v; break;
    case NSHVC_LINE_CLIP: n->b.clip = (uint8_t)v; break;
    case NSHVC_LINE_PREVENT: n->b.prevent = (uint8_t)v; break;
    default:
        if (field >= NSHVC_LINE_MOSAIC && field < NSHVC_LINE_MOSAIC + 4) {
            n->l[field - NSHVC_LINE_MOSAIC].mosaic = (uint8_t)v;
            n->anchor[field - NSHVC_LINE_MOSAIC] = (int)line;
        } else if (field >= NSHVC_LINE_TILE_SIZE && field < NSHVC_LINE_TILE_SIZE + 4) {
            n->l[field - NSHVC_LINE_TILE_SIZE].tile_size = (uint8_t)v;
        } else if (field >= NSHVC_LINE_WIN_USE && field < NSHVC_LINE_WIN_USE + 6) {
            n->w.layer_use[field - NSHVC_LINE_WIN_USE] = (uint8_t)v;
        } else if (field >= NSHVC_LINE_MASK_MAIN && field < NSHVC_LINE_MASK_MAIN + 5) {
            n->w.mask_main[field - NSHVC_LINE_MASK_MAIN] = (uint8_t)v;
        } else if (field >= NSHVC_LINE_MASK_SUB && field < NSHVC_LINE_MASK_SUB + 5) {
            n->w.mask_sub[field - NSHVC_LINE_MASK_SUB] = (uint8_t)v;
        } else if (field >= NSHVC_LINE_SCROLL_X_SUB && field < NSHVC_LINE_SCROLL_X_SUB + 4) {
            n->l[field - NSHVC_LINE_SCROLL_X_SUB].scroll_x_sub = (int16_t)v;
        } else if (field >= NSHVC_LINE_SCROLL_Y_SUB && field < NSHVC_LINE_SCROLL_Y_SUB + 4) {
            n->l[field - NSHVC_LINE_SCROLL_Y_SUB].scroll_y_sub = (int16_t)v;
        } else if (field >= NSHVC_LINE_DRAW_LIST && field < NSHVC_LINE_DRAW_LIST + 4) {
            n->l[field - NSHVC_LINE_DRAW_LIST].draw_list_place = (uint8_t)v;
        } else {
            eng_report("nshvc_line", "field %d on line %u", field, line);
        }
        break;
    }
}

static uint32_t bgra_of(uint32_t e)
{
    uint32_t r, g, b;
    if (e & ENG_RGB)
        return 0xFF000000u | (e & 0xFFFFFFu);
    r = e & 31;
    g = (e >> 5) & 31;
    b = (e >> 10) & 31;
    return 0xFF000000u | (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}

static eng_row *rows;
static size_t cap_rows;
static eng_part *parts;
static size_t cap_parts_a;
static eng_state *states;
static size_t cap_states;
static uint32_t *pals;          /* each version's 256 entries, as kept */
static uint32_t *ext_tab;       /* each version's row for each page past them (as cur_row), then absolute rows of the texture */
static size_t cap_ext_tab;
static uint32_t ext_ecap;       /* rows the palette texture holds past its versions' */
static size_t cap_pals;
static uint32_t *bgra;           /* the same, as the palette texture's rows */
static size_t cap_bgra;
static uint32_t palette_tex, palette_rows;
static uint32_t *fades;         /* eng_picture's fade */
static size_t cap_fades;

/* the picture's frame, empty, at the screen's size: then its draws */
static void compose(rr_frame *f, eng_picture *p)
{
    p->show_l = screen.show_left > 0 ? screen.show_left : 0;
    p->show_r = screen.show_right > 0 && screen.show_right < p->w ? screen.show_right : p->w;
    p->show_t = screen.show_top > 0 ? screen.show_top : 0;
    p->show_b = screen.show_bottom > 0 && screen.show_bottom < p->h ? screen.show_bottom : p->h;
    p->palette_tex = palette_tex;
    p->overlays = overlays;
    p->to_images = to_images;
    p->nto_images = (uint32_t)nto_images;

    f->width = p->w;
    f->height = p->h;
    f->aspect = eng_picture_aspect();
    f->data_words = 0;
    f->nuniforms = 0;
    f->npasses = 0;
    f->ncmds = 0;
    eng_compose(f, p);
    last_screen_w = p->w;
    last_screen_h = p->h;
}

/* (6.25) a picture of draw lists alone: nothing by row; the palette's first row is entries 0-255 as they stand */
static void build_lists(rr_frame *f)
{
    eng_picture p;
    uint32_t *out, i;

    if (!palette_tex)
        palette_tex = eng_texture_id();
    if (!palette_rows) {
        palette_rows = 16;              /* no picture has made it yet, so it holds no pages past entry 255 */
        eng_texture_create(f, palette_tex, 256, palette_rows, RR_BGRA8, 0);
    }
    out = (uint32_t *)eng_texture_write(f, palette_tex, 0, 0, 256, 1, 4);
    for (i = 0; i < 256; i++)
        out[i] = bgra_of(palette[i]);
    memset(&p, 0, sizeof p);
    p.w = screen.width > 0 ? screen.width : 256;
    p.h = screen.height > 0 ? screen.height : 224;
    p.plain = 1;
    p.lists = plain_lists;
    p.nlists = nplain;
    p.over = plain_over;
    compose(f, &p);
}

/* ---- shades that go down the picture in steps, under a picture shader that wants it or where the game asks for it ---- */

/* A console shades a window or a sky by adding to it a colour that goes by single steps of 32, so many lines each. A television
   (Cathode) shows each line for itself, and there such a step is as strong as the lines are, and reads as a beat between them. The
   shade meant is the one the steps stand for: a run of lines has its step in its middle, and where two runs meet the shade is
   halfway between theirs. So no line is more than half a step from what the game gave it. A change of more than one step is an
   edge, and stays one (more than nshvc_shades_smooth's, where the game has asked for that); a run with none beside it stays as
   it is. Without such a shader and without that call the picture is the game's own steps. */
static int shades_most;         /* nshvc_shades_smooth's, 0 for none */
void nshvc_shades_smooth(uint8_t most) { shades_most = most; }

enum { SHADE_COLUMNS = 24 };    /* parts of a line shaded each for itself; a picture with more is left alone */
static float *shade_fine;       /* three channels a row, less than nothing where they are taken away */
static size_t cap_shade_fine;
static eng_part *parts_smooth;
static size_t cap_parts_smooth;

static int shaded(const eng_state *s) { return !s->blank && !s->fade && (s->b.layers & 63); }
static int shade_step(const eng_state *s, int k)
{
    int v = s->b.fixed_bgr15 >> 5 * k & 31;
    return s->b.subtract ? -v : v;
}
static int shade_same_maths(const eng_state *a, const eng_state *b)
{
    return a->b.layers == b->b.layers && a->b.half == b->b.half && a->b.use_fixed == b->b.use_fixed && a->b.clip == b->b.clip &&
           a->b.prevent == b->b.prevent;
}
/* whether the shade of a row goes on into the next one's */
static int shade_goes_on(const eng_state *a, const eng_state *b)
{
    int k, most = shades_most > 1 ? shades_most : 1;
    if (!shaded(a) || !shaded(b) || !shade_same_maths(a, b))
        return 0;
    for (k = 0; k < 3; k++)
        if (abs(shade_step(a, k) - shade_step(b, k)) > most)
            return 0;
    return 1;
}

static uint32_t part_at(int r, int x)
{
    uint32_t i = rows[r].first, end = i + rows[r].count;
    while (i + 1 < end && parts[i + 1].x0 <= x)
        i++;
    return i;
}
static const eng_state *state_at(int r, int x) { return &states[parts[part_at(r, x)].state]; }

/* one channel over the rows from `from` up to `to`, in column x: whether it has a step in it */
static int shade_channel(int x, int k, int from, int to)
{
    int a, b, before = 0, any = 0;
    for (a = from; a < to; before = b - a, a = b) {
        int step = shade_step(state_at(a, x), k), after = 0, r;
        float half;
        for (b = a + 1; b < to && shade_step(state_at(b, x), k) == step; b++)
            ;
        if (b < to)
            for (after = 1; b + after < to && shade_step(state_at(b + after, x), k) == shade_step(state_at(b, x), k); after++)
                ;
        half = (float)(b - a) / 2;
        for (r = a; r < b; r++) {
            float at = (float)(r - a) + 0.5f, reach = half, v = (float)step;
            int upper = at < half, beside = upper ? before : after;
            if (beside) {
                float edge = (float)(step + shade_step(state_at(upper ? a - 1 : b, x), k)) / 2, off = upper ? at : (float)(b - a) - at;
                /* a run at the end may be far longer than those beside it: it comes to its step as soon as they do */
                if (!(upper ? after : before) && reach > (float)beside / 2)
                    reach = (float)beside / 2;
                if (off < reach)
                    v = edge + (v - edge) * off / reach;
            }
            shade_fine[r * 3 + k] = v;
        }
        any |= before || after;
    }
    return any;
}

/* the picture's rows with their stepped shades smooth, each stretch of rows in a set of its own beside the one above it, so
   that nothing is drawn between the two sides of an edge; the sets there are then, the game's fade the first of them */
static int shades_smooth(int h, size_t *nstates)
{
    int edge[SHADE_COLUMNS] = { 0 }, n = 1, sets, j, r, k, any = 0;
    size_t i, nparts = 0;
    uint32_t *fine;

    for (i = 0; i < nchanges && changes[i].field != NSHVC_LINE_FIXED; i++)
        ;
    if (i == nchanges)
        return 0;
    /* the columns where the shade, or what is done with it, changes in some row */
    for (r = 0; r < h; r++)
        for (i = 1; i < rows[r].count; i++) {
            const eng_part *q = &parts[rows[r].first + i];
            const eng_state *a = &states[q[-1].state], *b = &states[q->state];
            if (shaded(a) == shaded(b) && shade_same_maths(a, b) && a->b.fixed_bgr15 == b->b.fixed_bgr15 && !a->b.subtract == !b->b.subtract)
                continue;
            for (j = 0; j < n && edge[j] < q->x0; j++)
                ;
            if (j < n && edge[j] == q->x0)
                continue;
            if (q->x0 <= 0)
                continue;
            if (n == SHADE_COLUMNS)
                return 0;
            memmove(&edge[j + 1], &edge[j], (size_t)(n - j) * sizeof *edge);
            edge[j] = q->x0;
            n++;
        }
    sets = 1 + 2 * n;
    fades = (uint32_t *)grow(fades, &cap_fades, (size_t)h * (size_t)sets, sizeof *fades);
    memset(fades, 0, (size_t)h * (size_t)sets * sizeof *fades);
    shade_fine = (float *)grow(shade_fine, &cap_shade_fine, (size_t)h * 3, sizeof *shade_fine);
    for (j = 0; j < n; j++) {
        int from, to, other = 0;
        for (from = 0; from < h; from = to) {
            int steps = 0;
            for (to = from + 1; to < h && shade_goes_on(state_at(to - 1, edge[j]), state_at(to, edge[j])); to++)
                ;
            if (to - from < 2)
                continue;
            for (k = 0; k < 3; k++)
                steps |= shade_channel(edge[j], k, from, to);
            if (!steps)
                continue;
            any = 1;
            other = !other;
            for (r = from; r < to; r++) {
                const float *v = &shade_fine[r * 3];
                int less = v[0] < 0 || v[1] < 0 || v[2] < 0;
                uint32_t c = ENG_FADES | (uint32_t)less << 30;      /* bit 30: taken away */
                for (k = 0; k < 3; k++) {
                    float m = less ? -v[k] : v[k];
                    c |= (uint32_t)(m > 0 ? m * 32 + 0.5f : 0) << 10 * k;
                }
                fades[(size_t)(1 + 2 * j + other) * (size_t)h + (size_t)r] = c;
            }
        }
    }
    if (!any)
        return 0;
    /* the rows' parts again, cut at those columns too, each with its set */
    for (r = 0; r < h; r++)
        nparts += rows[r].count + (size_t)n;
    parts_smooth = (eng_part *)grow(parts_smooth, &cap_parts_smooth, nparts, sizeof *parts_smooth);
    states = (eng_state *)grow(states, &cap_states, *nstates + nparts, sizeof *states);
    for (nparts = 0, r = 0; r < h; r++) {
        uint32_t p = rows[r].first, end = p + rows[r].count, first = (uint32_t)nparts;
        int x = parts[p].x0;
        for (j = 0;;) {
            int next, set;
            while (p + 1 < end && parts[p + 1].x0 <= x)
                p++;
            while (j + 1 < n && edge[j + 1] <= x)
                j++;
            fine = &fades[(size_t)(1 + 2 * j) * (size_t)h + (size_t)r];
            set = fine[0] ? 1 : fine[h] ? 2 : 0;
            parts_smooth[nparts].x0 = x;
            parts_smooth[nparts].state = parts[p].state;
            if (set && shaded(&states[parts[p].state])) {
                eng_state *s = &states[*nstates];
                *s = states[parts[p].state];
                s->fade = 1 + 2 * j + set;
                s->b.subtract = (uint8_t)(fine[set == 2 ? h : 0] >> 30 & 1);
                parts_smooth[nparts].state = (uint32_t)(*nstates)++;
            }
            nparts++;
            next = p + 1 < end ? parts[p + 1].x0 : INT32_MAX;
            if (j + 1 < n && edge[j + 1] < next)
                next = edge[j + 1];
            if (next == INT32_MAX)
                break;
            x = next;
        }
        rows[r].first = first;
        rows[r].count = (uint32_t)nparts - first;
    }
    return sets;
}

/* whether a fade has rows beside each other that are more than one of the display's 256 levels apart: drawn a row at a time
   it would show its rows */
static int fades_steep(int h, int sets)
{
    enum { LEVEL = 4 };         /* in 32nds of a step, which is 8 levels */
    int s, r, k;
    for (s = 0; s < sets; s++) {
        const uint32_t *fade = &fades[(size_t)s * (size_t)h];
        for (r = 1; r < h; r++)
            if (fade[r] & fade[r - 1] & ENG_FADES)
                for (k = 0; k < 30; k += 10)
                    if (abs((int)(fade[r] >> k & 1023) - (int)(fade[r - 1] >> k & 1023)) > LEVEL)
                        return 1;
    }
    return 0;
}

static void build(rr_frame *f)
{
    int w = screen.width > 0 ? screen.width : 256, h = screen.height > 0 ? screen.height : 224;
    int oy = screen.origin_y, r, above_blank, sets;
    size_t c = 0, nparts = 0, nstates = 0, npal = 0, cur = 0;
    eng_state n;
    uint32_t cur_pal[256];
    eng_picture p;

    memset(&n, 0, sizeof n);
    n.m = mode;
    n.sprites_main = show_main;
    n.sprites_sub = show_sub;
    n.b3 = bg3;
    n.hires = mode_hires;
    n.bright = screen_set ? screen.brightness : 15;
    n.bright_sub = screen_set ? screen.brightness_sub : 0;
    n.blank = screen.blank;
    memcpy(n.l, layers, sizeof n.l);
    n.m7 = m7;
    n.w = windows;
    n.b = blend;
    memcpy(cur_pal, palette, sizeof cur_pal);
    changes_sort();

    rows = (eng_row *)grow(rows, &cap_rows, (size_t)h, sizeof *rows);
    parts = (eng_part *)grow(parts, &cap_parts_a, (size_t)h * 2 + nchanges * 2 + 1, sizeof *parts);
    /* a state for each change, one where a row's fixed colour begins to fade or stops, and a copy for each part of a row
       that finds no sprites */
    states = (eng_state *)grow(states, &cap_states, nchanges + 1 + (size_t)h * 3 + nchanges * 2 + 1, sizeof *states);
    pals = (uint32_t *)grow(pals, &cap_pals, (nchanges + 1) * 256, 4);
    memcpy(pals, cur_pal, sizeof cur_pal);
    npal = 1;
    /* the pages past entry 255 this picture reads: the game's, and any a line change names (it reads black until changed) */
    build_pages = ext_pages;
    for (c = 0; c < nchanges; c++)
        if (changes[c].field >= NSHVC_LINE_PALETTE + 256) {
            uint32_t pg = ((uint32_t)(changes[c].field - NSHVC_LINE_PALETTE - 256) >> 8) + 1;
            if (pg > build_pages)
                build_pages = pg;
        }
    ncow = 0;
    group = 0;
    if (build_pages) {
        uint32_t k;
        cur_row = (uint32_t *)grow(cur_row, &cap_cur_row, build_pages, 4);
        page_group = (uint32_t *)grow(page_group, &cap_page_group, build_pages, 4);
        ext_tab = (uint32_t *)grow(ext_tab, &cap_ext_tab, (nchanges + 1) * (size_t)build_pages, 4);
        for (k = 0; k < build_pages; k++) {
            cur_row[k] = k;
            page_group[k] = 0;
        }
        memcpy(ext_tab, cur_row, (size_t)build_pages * 4);
    }
    c = 0;
    states[nstates++] = n;
    /* the line above the picture's first: as the picture starts */
    above_blank = n.blank;

    for (r = 0; r < h; r++) {
        uint32_t line = (uint32_t)(r - oy);
        uint32_t first = (uint32_t)nparts, cnt = 0;
        int have_part = 0;
        if (n.fade != (fade_of(r, oy) != 0)) {
            n.fade = !n.fade;
            states[nstates++] = n;
            cur = nstates - 1;
        }
        /* changes before or at this row's start, then within it */
        while (c < nchanges && (r < oy ? 0 : changes[c].line <= line)) {
            uint32_t ln = changes[c].line;
            int32_t col = ln == line ? changes[c].column : 0;
            int pal_changed = 0;
            size_t before = cur;
            group++;
            /* those at this column together */
            while (c < nchanges && changes[c].line == ln && (ln == line ? changes[c].column : 0) == col) {
                apply(&n, cur_pal, changes[c].field, changes[c].value, ln, &pal_changed);
                c++;
            }
            if (pal_changed) {
                memcpy(pals + npal * 256, cur_pal, sizeof cur_pal);
                if (build_pages)
                    memcpy(ext_tab + npal * build_pages, cur_row, (size_t)build_pages * 4);
                n.pal = (int)npal++;
            }
            states[nstates++] = n;
            cur = nstates - 1;
            if (ln == line && col > 0) {
                /* a split inside the row */
                if (!have_part) {
                    parts[nparts].x0 = 0;
                    parts[nparts].state = (uint32_t)before;
                    nparts++;
                    cnt++;
                    have_part = 1;
                }
                parts[nparts].x0 = col + screen.origin_x;
                parts[nparts].state = (uint32_t)cur;
                nparts++;
                cnt++;
            }
        }
        if (!have_part) {
            parts[nparts].x0 = 0;
            parts[nparts].state = (uint32_t)cur;
            nparts++;
            cnt++;
        }
        if (r >= oy && limits.blank_hides_sprites) {
            /* the limit nshvc_limits.blank_hides_sprites: the console finds a line's sprites during the line above
               it, and finds none while the screen is blanked, so a row below a line blanked anywhere shows none (a
               line blanked from partway finds those it looked at before; that is not kept apart here) */
            uint32_t k;
            int blank = 0;
            for (k = first; k < first + cnt; k++)
                blank |= states[parts[k].state].blank;
            if (above_blank)
                for (k = first; k < first + cnt; k++) {
                    states[nstates] = states[parts[k].state];
                    states[nstates].no_sprites = 1;
                    parts[k].state = (uint32_t)nstates++;
                }
            above_blank = blank;
        }
        rows[r].first = first;
        rows[r].count = cnt;
    }
    sets = eng_shader_smooths() || shades_most ? shades_smooth(h, &nstates) : 0;

    /* the palette's versions: a row of the palette texture each; past them (6.8) the pages of entries 256 on, once a game
       has any: the game's pages, then the copies line changes made. Only a page the game wrote since it was sent is
       written again; the copies, and the versions, are of this picture. */
    if (!palette_tex)
        palette_tex = eng_texture_id();
    {
        uint32_t need = build_pages ? build_pages + ncow : 0, ecap = ext_ecap, rows = palette_rows ? palette_rows : 16, k;
        while (rows < (uint32_t)npal)
            rows *= 2;
        while (ecap < need)
            ecap = ecap ? ecap * 2 : 64;
        if (rows + ecap > PAL_ROWS_MAX && need) {
            ecap = ecap > PAL_ROWS_MAX - rows ? PAL_ROWS_MAX - rows : ecap;
            if (need > ecap) {
                eng_report("nativeshvc", "the picture's palette needs %u rows past its %u versions' (a texture holds %u): sprite palettes past 7 read as unwritten",
                           (unsigned)need, (unsigned)npal, PAL_ROWS_MAX);
                build_pages = 0;
                need = 0;
                ecap = ext_ecap;
            }
        }
        if (rows > palette_rows || ecap > ext_ecap) {
            palette_rows = rows;
            ext_ecap = ecap;
            eng_texture_create(f, palette_tex, 256, palette_rows + ext_ecap, RR_BGRA8, 0);
            for (k = 0; k < ext_pages; k++)         /* a new texture holds none of the game's pages */
                ext_dirty[k] = 1;
        }
        {
            size_t i;
            bgra = (uint32_t *)grow(bgra, &cap_bgra, npal * 256, 4);
            for (i = 0; i < npal * 256; i++)
                bgra[i] = bgra_of(pals[i]);
            memcpy(eng_texture_write(f, palette_tex, 0, 0, 256, (uint32_t)npal, 4), bgra, npal * 256 * 4);
        }
        if (build_pages) {
            uint32_t row0 = palette_rows, run;
            for (k = 0; k < ext_pages; k += run) {
                uint32_t j, e;
                uint32_t *out;
                run = 1;
                if (!ext_dirty[k])
                    continue;
                while (k + run < ext_pages && ext_dirty[k + run])
                    run++;
                out = (uint32_t *)eng_texture_write(f, palette_tex, 0, row0 + k, 256, run, 4);
                for (j = 0; j < run; j++) {
                    for (e = 0; e < 256; e++)
                        out[j * 256 + e] = bgra_of(ext[(size_t)(k + j) * 256 + e]);
                    ext_dirty[k + j] = 0;
                }
            }
            if (build_pages > ext_pages) {              /* pages only a line change names: black under it */
                uint32_t n_ = build_pages - ext_pages, e;
                uint32_t *out = (uint32_t *)eng_texture_write(f, palette_tex, 0, row0 + ext_pages, 256, n_, 4);
                for (e = 0; e < n_ * 256; e++)
                    out[e] = bgra_of(0);
            }
            if (ncow) {
                uint32_t *out = (uint32_t *)eng_texture_write(f, palette_tex, 0, row0 + build_pages, 256, ncow, 4);
                size_t e;
                for (e = 0; e < (size_t)ncow * 256; e++)
                    out[e] = bgra_of(cow[e]);
            }
            for (k = 0; k < (uint32_t)npal * build_pages; k++)
                ext_tab[k] += row0;
        }
    }

    memset(&p, 0, sizeof p);
    p.w = w;
    p.h = h;
    p.ox = screen.origin_x;
    p.oy = oy;
    p.lines = screen.overscan ? 239 : 224;
    p.interlace = screen.interlace != 0;
    p.limits = limits;
    p.rows = rows;
    p.parts = sets ? parts_smooth : parts;
    p.states = states;
    if (nfade_lines || sets) {
        if (!sets)
            fades = (uint32_t *)grow(fades, &cap_fades, (size_t)h, sizeof *fades);
        for (r = 0; r < h; r++)
            fades[r] = fade_of(r, oy);
        p.fade = fades;
        p.fade_sets = sets ? sets : 1;
        p.fade_steep = fades_steep(h, p.fade_sets);
    }
    p.palettes = bgra;
    p.npalettes = (int)npal;
    p.ext_rows = build_pages ? ext_tab : NULL;
    p.ext_pages = (int)build_pages;
    p.sprites = sprites;
    p.nsprites = nsprites;
    p.sprite_first = sprite_first;
    p.obj_interlace = sprite_interlace;
    compose(f, &p);
}

/* the shape the screen is shown at: the game's, else the original's pixels,
   7:6 wide, which make 256 x 224 4:3 */
float eng_picture_aspect(void)
{
    const int w = screen.width > 0 ? screen.width : 256, h = screen.height > 0 ? screen.height : 224;
    if (screen.aspect != 0.0f)
        return screen.aspect;
    return (float)w * 7.0f / ((float)h * 6.0f);
}

void eng_picture_size(int *w, int *h)
{
    *w = last_screen_w;
    *h = last_screen_h;
}

void eng_picture_init(void) { memset(palette, 0, sizeof palette); }

/* draw sets the whole picture: nothing carries over but the objects, palette and overlays */
void eng_picture_begin(void)
{
    memset(&screen, 0, sizeof screen);
    screen_set = 0;
    memset(&limits, 0, sizeof limits);
    mode = bg3 = mode_hires = 0;
    memset(layers, 0, sizeof layers);
    memset(&m7, 0, sizeof m7);
    memset(&windows, 0, sizeof windows);
    memset(&blend, 0, sizeof blend);
    nsprites = 0;
    show_main = 1;                      /* until set, main only: nothing carries over */
    show_sub = 0;
    sprite_interlace = 0;
    nchanges = 0;
    nfade_lines = 0;
    nto_images = 0;
    plain = 0;
    nplain = 0;
}

static void inspect(FILE *f)
{
    int i;
    uint32_t k;
    fprintf(f, "picture\n  screen %d x %d origin %d,%d brightness %u blank %u\n  mode %u bg3 %u hires %u\n", screen.width, screen.height,
            screen.origin_x, screen.origin_y, screen_set ? screen.brightness : 15, screen.blank, mode, bg3, mode_hires);
    if (plain) {
        fprintf(f, "  over %08x, draw lists alone:", plain_over);
        for (k = 0; k < nplain; k++)
            fprintf(f, " %u", plain_lists[k]);
        fprintf(f, "\n");
    }
    for (i = 0; i < 4; i++) {
        const nshvc_layer *l = &layers[i];
        fprintf(f, "  layer %d main %u sub %u tiles %u map %u tile_size %u scroll %d,%d mosaic %u wrap %u image %u list %u\n", i, l->enabled_main,
                l->enabled_sub, l->tiles.id, l->map.id, l->tile_size, l->scroll_x, l->scroll_y, l->mosaic, l->wrap, l->image.id, l->draw_list.id);
    }
    fprintf(f, "  mode7 %d %d %d %d centre %d,%d scroll %d,%d outside %u whole_map %u\n", m7.a, m7.b, m7.c, m7.d, m7.centre_x, m7.centre_y, m7.scroll_x,
            m7.scroll_y, m7.outside, m7.whole_map);
    fprintf(f, "  windows %d-%d %d-%d\n  blend subtract %u half %u fixed %04x layers %02x\n", windows.w[0].left, windows.w[0].right, windows.w[1].left,
            windows.w[1].right, blend.subtract, blend.half, blend.fixed_bgr15, blend.layers);
    fprintf(f, "  palette");
    for (k = 0; k < 256; k++)
        fprintf(f, "%s%06x", k % 16 ? " " : "\n    ", palette[k]);
    if (ext_pages) {
        fprintf(f, "\n  palette past 255");
        for (k = 0; k < ext_pages * 256; k++)
            fprintf(f, "%s%06x", k % 16 ? " " : "\n    ", ext[k]);
    }
    fprintf(f, "\n  sprites %u first %u\n", nsprites, sprite_first);
    for (k = 0; k < nsprites; k++)
        fprintf(f, "    %u at %d,%d size %ux%u tile %u palette %u priority %u flips %u%u\n", k, sprites[k].x, sprites[k].y, sprites[k].width,
                sprites[k].height, sprites[k].tile, sprites[k].palette, sprites[k].priority, sprites[k].hflip, sprites[k].vflip);
    fprintf(f, "  line changes %zu\n", nchanges);
    for (k = 0; k < nchanges; k++)
        fprintf(f, "    line %u column %d field %d value %d\n", changes[k].line, changes[k].column, changes[k].field, changes[k].value);
    for (k = 1; k < eng_nlists; k++)
        fprintf(f, "  draw list %u: %u x %u, %zu vertices, %zu commands\n", k, eng_lists_of[k].w, eng_lists_of[k].h, eng_lists_of[k].nv,
                eng_lists_of[k].nc);
    for (k = 0; k < nto_images; k++)
        fprintf(f, "  draw list %u into image %u\n", to_images[k].list, to_images[k].image);
    eng_inspect_voices(f);
    fflush(f);
}

rr_frame *eng_picture_end(void)
{
    rr_frame *done = &frames[cur];
    FILE *f;
    if ((f = eng_inspect_take()))
        inspect(f);
    if (plain)
        build_lists(done);
    else
        build(done);
    cur = (cur + 1) % FRAMES;
    /* the frame to fill next was drawn two before the one just finished: the render thread has taken the one between */
    frames[cur].ntexops = 0;
    frames[cur].upload_bytes = 0;
    frames[cur].nshaders = 0;
    return done;
}
