/* ahead.c: run-ahead (6.28), a made-up world that changes every kind of thing the engine keeps for a game, a part at a
 * time, so that anything a step ahead left behind stays to be seen: tiles, maps, images, meshes, the palette (past entry
 * 255 too), overlays, draw lists emptied and draw lists added to, and objects made while it runs. It sends messages to its
 * music code, loads samples and writes saves. tests/scenes/ahead.py runs it with and without steps ahead and holds the
 * runs against each other.
 *
 *   AHEAD_STOP=N     every step ahead N ends with nshvc_ahead_stop: the picture is the real update's
 *   AHEAD_LEAK=1     one variable is left out of the kept memory, which the checks must catch
 *   AHEAD_DRAW=1      draw makes an image of its own, just after a step ahead made some, and goes on showing it
 *   AHEAD_MUSIC=FILE each message the music code is given
 *
 * Exits 1 if a step ahead gets what it must not (typed text, new presses) or the update count is not the world's. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nshvc/nshvc.h"

#define SIDE 32
#define MOST 3
#define MADE 6

static struct {
    uint64_t n;                         /* updates run */
    uint32_t random;
    int32_t x, y, presses;
    nshvc_tiles tiles;
    nshvc_map map;
    nshvc_image picture, badge;
    nshvc_mesh mesh;
    nshvc_draw_list list, built;
    uint32_t objects;                   /* sets of them made */
    uint32_t last_sample;
} w;
static uint32_t leak = 1;               /* kept but with AHEAD_LEAK */
static nshvc_map_entry cells[SIDE * SIDE];      /* noted before each write, not kept whole */
static uint32_t *grown;                 /* memory that moves as it grows */
static uint32_t grown_n;
static uint32_t outside, outside_saved; /* the game's own save and restore */
static uint32_t stop_at;
static int draw_makes;
static nshvc_image drawn;               /* draw's own: not kept */
static FILE *music_file;
static int failed;

#define CHECK(c, ...) do { if (!(c)) { failed = 1; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static uint32_t rnd(void)
{
    w.random ^= w.random << 13;
    w.random ^= w.random >> 17;
    w.random ^= w.random << 5;
    return w.random;
}

static void write_tile(uint32_t t)
{
    uint8_t d[64];
    int i;
    for (i = 0; i < 64; i++)
        d[i] = (uint8_t)(rnd() & 15);
    nshvc_tiles_write(w.tiles, t, d, 1, NSHVC_TILES_PACKED);
}

static void write_cell(uint32_t at)
{
    nshvc_ahead_log(&cells[at], sizeof cells[at]);
    cells[at].tile = (uint16_t)(rnd() % 16);
    cells[at].palette = (uint8_t)(rnd() % 4);
    cells[at].hflip = (uint8_t)(rnd() & 1);
    nshvc_map_write(w.map, at % SIDE, at / SIDE, 1, 1, &cells[at]);
}

static void write_image(nshvc_image i, int side)
{
    static uint32_t px[32 * 32];
    int k;
    for (k = 0; k < side * side; k++)
        px[k] = 0xFF000000u | (rnd() & 0xFFFFFF);
    nshvc_image_write(i, px);
}

static void write_mesh(uint32_t tris)
{
    nshvc_mesh_vertex v[3 * 8];
    uint32_t i;
    memset(v, 0, sizeof v);
    for (i = 0; i < tris * 3; i++) {
        v[i].x = (float)(rnd() % 100) - 50;
        v[i].y = (float)(rnd() % 100) - 50;
        v[i].colour = 0xFF000000u | (rnd() & 0xFFFFFF);
    }
    nshvc_mesh_write(w.mesh, v, tris * 3);
}

static void add_tri(void)
{
    nshvc_vertex v[3];
    int i;
    memset(v, 0, sizeof v);
    for (i = 0; i < 3; i++) {
        v[i].x = (float)(rnd() % 256);
        v[i].y = (float)(rnd() % 224);
        v[i].colour = 0xFF000000u | (rnd() & 0xFFFFFF);
    }
    nshvc_draw_tris(w.built, v, 3, NULL);
}

static void colours(uint32_t first, uint32_t n)
{
    uint16_t c[64];
    uint32_t i;
    for (i = 0; i < n; i++)
        c[i] = (uint16_t)(rnd() & 0x7FFF);
    nshvc_palette_write(first, n, c);
}

/* a set of objects, written whole */
static void make(void)
{
    uint32_t i;
    w.tiles = nshvc_tiles_create(4, 16, 1);
    w.map = nshvc_map_create(SIDE, SIDE);
    w.picture = nshvc_image_create(32, 32, NSHVC_IMAGE_RGBA);
    w.badge = nshvc_image_create(16, 16, NSHVC_IMAGE_RGBA);
    w.mesh = nshvc_mesh_create(24);
    w.built = nshvc_draw_list_create();
    w.objects++;
    for (i = 1; i < 8; i++)             /* the rest left as made: empty */
        write_tile(i);
    for (i = 0; i < SIDE * SIDE; i += 3)
        write_cell(i);
    nshvc_draw_list_clear(w.built, 256, 224);
    if (w.objects & 1)
        write_mesh(4);
}

static void save_outside(void) { outside_saved = outside; }
static void restore_outside(void) { outside = outside_saved; }

static void init(void)
{
    const char *e = getenv("AHEAD_STOP");
    stop_at = e ? (uint32_t)atoi(e) : 0;
    draw_makes = getenv("AHEAD_DRAW") != NULL;
    if ((e = getenv("AHEAD_MUSIC")))
        music_file = fopen(e, "wb");
    w.random = 0x1234567;
    grown = (uint32_t *)calloc(16, sizeof *grown);
    grown_n = 16;
    nshvc_ahead_keep(&w, sizeof w, "w");
    nshvc_ahead_keep(grown, grown_n * sizeof *grown, "grown");
    if (!getenv("AHEAD_LEAK"))
        nshvc_ahead_keep(&leak, sizeof leak, "leak");
    nshvc_ahead_keep_calls(save_outside, restore_outside);
    w.list = nshvc_draw_list_create();
    make();
    colours(0, 64);
}

static void update(const nshvc_input *in)
{
    uint32_t i;
    CHECK(nshvc_updates() == w.n, "update %llu is counted %llu", (unsigned long long)w.n, (unsigned long long)nshvc_updates());
    if (nshvc_ahead()) {
        char text[8];
        for (i = 0; i < 8; i++)
            CHECK(!in->keys_pressed[i] && !in->keys_released[i], "a key newly pressed in a step ahead");
        CHECK(!nshvc_text_read(text, sizeof text), "typed text in a step ahead");
        CHECK(!nshvc_text_typed(text, sizeof text), "typed characters in a step ahead");
        CHECK(!in->controller[0].pressed && !in->controller[0].released, "a button newly pressed in a step ahead");
    } else if (w.n == 200) {
        /* memory that moves as it grows, in a real update */
        nshvc_ahead_keep(grown, 0, NULL);
        grown = (uint32_t *)realloc(grown, 64 * sizeof *grown);
        memset(grown + 16, 0, 48 * sizeof *grown);
        grown_n = 64;
        nshvc_ahead_keep(grown, 64 * sizeof *grown, "grown");
    }
    if (in->keys[0x27 >> 5] & 1u << (0x27 & 31))
        w.x += 3;
    if (in->keys[0x28 >> 5] & 1u << (0x28 & 31))
        w.y += 2;
    if (in->keys_pressed[0x5A >> 5] & 1u << (0x5A & 31)) {
        w.presses++;
        write_image(w.picture, 32);
    }
    leak = leak * 69069 + 1;
    outside += 7;
    w.random ^= leak ^ outside ^ (uint32_t)w.x;
    if (!w.random)
        w.random = 1;
    grown[rnd() % 16] += w.random;
    write_cell(rnd() % (SIDE * SIDE));
    write_cell(rnd() % (SIDE * SIDE));
    if (w.n % 3 == 0)
        write_tile(rnd() % 16);
    if (w.n % 5 == 0)
        colours(rnd() % 60, 3);
    if (w.n % 7 == 0)
        colours(256 + rnd() % 200, 16);
    if (w.n % 11 == 0)
        write_mesh(rnd() % 8);
    if (w.n % 13 == 0)
        write_image(w.badge, 16);
    if (w.n % 17 == 0) {
        float at[6] = { 0 };
        at[0] = at[4] = (float)(rnd() % 100);
        at[1] = at[3] = (float)(rnd() % 100);
        at[2] = at[0] + 20;
        at[5] = at[1] + 20;
        nshvc_overlay_set(rnd() % 3, w.badge, at, 0.5f);
    }
    if (w.n % 19 == 0)
        nshvc_draw_list_clear(w.built, 256, 224);
    add_tri();
    if (w.n % 60 == 59 && w.objects < MADE)
        make();
    if (w.n % 40 == 20) {
        uint8_t brr[9];
        for (i = 1; i < 9; i++)
            brr[i] = (uint8_t)rnd();
        brr[0] = 0xA1;
        w.last_sample = nshvc_sample_load(brr, 9, NSHVC_SAMPLE_BRR, 0).id;
    }
    if (w.n % 4 == 0) {
        uint32_t m[3] = { (uint32_t)w.n, w.random, w.last_sample };
        nshvc_music_send(m, sizeof m);
    }
    if (w.n % 50 == 10)
        nshvc_save_write("ahead.sav", &w.random, sizeof w.random);
    if (nshvc_ahead()) {
        nshvc_quit();                   /* a step ahead ends nothing */
        nshvc_pause(1);
    }
    w.n++;
    if (nshvc_ahead() && nshvc_ahead() == stop_at)
        CHECK(nshvc_ahead_stop() == 1, "nshvc_ahead_stop in a step ahead");
    else if (!nshvc_ahead())
        CHECK(nshvc_ahead_stop() == 0, "nshvc_ahead_stop in a real update");
}

static void draw(float between)
{
    nshvc_screen s;
    nshvc_layer l;
    nshvc_sprite sp;
    nshvc_view view;
    nshvc_instance at = { 0, 0, 200, 1 };
    nshvc_rect to = { 4, 180, 36, 212 };

    (void)between;
    CHECK(nshvc_updates() == w.n && !nshvc_ahead(), "draw: the world is at %llu, counted %llu", (unsigned long long)w.n,
          (unsigned long long)nshvc_updates());
    memset(&s, 0, sizeof s);
    s.brightness = 15;
    nshvc_screen_set(&s);
    nshvc_mode_set(1, 0, 0);
    memset(&l, 0, sizeof l);
    l.enabled_main = l.wrap = 1;
    l.tiles = w.tiles;
    l.map = w.map;
    l.tile_size = 8;
    l.mosaic = 1;
    l.scroll_x = w.x;
    l.scroll_y = w.y;
    nshvc_layer_set(1, &l);
    memset(&l, 0, sizeof l);
    l.enabled_main = l.mosaic = 1;
    /* what update builds up, then this picture's own */
    l.draw_list = (w.n / 8) % 2 ? w.built : w.list;
    nshvc_layer_set(0, &l);
    memset(&view, 0, sizeof view);
    view.rot[0] = view.rot[4] = view.rot[8] = 1;
    view.f = 200;
    view.cx = 128;
    view.cy = 112;
    view.near = 1;
    view.depth_a = 0.998f;
    view.depth_b = 1;
    view.depth_max = 1;
    nshvc_draw_list_clear(w.list, 256, 224);
    nshvc_draw_mesh(w.list, w.mesh, &view, &at, 1, NULL);
    nshvc_draw_image(w.list, w.picture, &to, NULL);
    if (draw_makes && w.n >= 60) {
        nshvc_rect corner = { 200, 8, 232, 40 };
        if (!drawn.id) {
            static uint32_t px[32 * 32];
            int i;
            for (i = 0; i < 32 * 32; i++)
                px[i] = 0xFF00FF00u + (uint32_t)i;
            drawn = nshvc_image_create(32, 32, NSHVC_IMAGE_RGBA);
            nshvc_image_write(drawn, px);
        }
        nshvc_draw_image(w.list, drawn, &corner, NULL);
    }
    memset(&sp, 0, sizeof sp);
    sp.x = 100;
    sp.y = 60;
    sp.width = sp.height = 4;
    sp.tiles = w.tiles;
    sp.palette = 8 + (uint32_t)(w.n / 30) % 8;
    sp.priority = 3;
    nshvc_sprites_set(&sp, 1, 0);
}

static void music(void)
{
    uint32_t m[3];
    while (nshvc_music_receive(m, sizeof m))
        if (music_file)
            fprintf(music_file, "%u %08x %u\n", m[0], m[1], m[2]);
}

static void shutdown(void)
{
    uint32_t saved = 0;
    CHECK(nshvc_updates() == w.n, "shutdown: the world is at %llu, counted %llu", (unsigned long long)w.n,
          (unsigned long long)nshvc_updates());
    nshvc_save_read("ahead.sav", &saved, sizeof saved);
    printf("end %llu random %08x presses %d outside %u saved %08x objects %u\n", (unsigned long long)w.n, w.random, w.presses, outside,
           saved, w.objects);
    if (music_file)
        fclose(music_file);
    fflush(stdout);
    if (failed)
        exit(1);
}

int main(int argc, char **argv)
{
    static nshvc_game g;

    g.id = "ahead";
    g.update_hz = 60;
    g.init = init;
    g.update = update;
    g.draw = draw;
    g.shutdown = shutdown;
    g.music.hz = 1000;
    g.music.tick = music;
    g.music.queue_bytes = 4096;
    g.run_ahead = MOST;
    return nshvc_run(&g, argc, argv);
}
