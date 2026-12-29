/* list_place.c: a layer that has both tiles and a draw list, and lines that say which of them is there and how deep the list
 * lies (nshvc_layer.draw_list_place, NSHVC_LINE_DRAW_LIST, 6.38). Headless, a window pixel to a screen pixel:
 *
 *   RR_SIZE=256x224 list_place --headless --updates 4
 *
 * BG1's tiles are red at priority 0, its list is green, and a column of blue sprites of priority 2 stands at x 96 to 127: before
 * BG1's tiles of priority 0 and behind those of priority 1. Scenarios: 0 the lines say it, a band each: the tiles, the list at the
 * back, the list at the front, and the tiles with the list at the front from column 112 on; 1 to 3 no line says it and the
 * layer's own place is the back, the front and off.
 *
 * Prints FAIL and exits 1 on any difference. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nshvc/nshvc.h"

#define W 256
#define H 224
#define BAND 56
#define SCENARIOS 4
#define SPLIT 112
#define SET 64
#define RED 0xFF0000u
#define GREEN 0x00FF00u
#define BLUE 0x0000FFu

static nshvc_tiles tiles;
static nshvc_map map;
static nshvc_draw_list list;
static int failed, pics, checked;

#define CHECK(c, ...) do { if (!(c)) { failed = 1; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static void init(void)
{
    static uint8_t t[SET * 64];             /* a sprite's rows of tiles are 16 apart */
    static nshvc_map_entry cells[32 * 32];
    uint16_t red = 31, blue = 31 << 10;

    memset(t, 1, sizeof t);
    tiles = nshvc_tiles_create(4, SET, 1);
    nshvc_tiles_write(tiles, 0, t, SET, NSHVC_TILES_PACKED);
    map = nshvc_map_create(32, 32);
    nshvc_map_write(map, 0, 0, 32, 32, cells);
    nshvc_palette_write(1, 1, &red);
    nshvc_palette_write(129, 1, &blue);
    list = nshvc_draw_list_create();
}

static void draw(float between)
{
    static const float corner[6][2] = { { 0, 0 }, { W, 0 }, { 0, H }, { W, 0 }, { W, H }, { 0, H } };
    nshvc_screen scr;
    nshvc_layer l;
    nshvc_sprite s[H / 32];
    nshvc_vertex v[6];
    nshvc_material m;

    (void)between;
    memset(&scr, 0, sizeof scr);
    scr.width = W;
    scr.height = H;
    scr.aspect = (float)W / (float)H;
    scr.brightness = 15;
    nshvc_screen_set(&scr);
    nshvc_mode_set(1, 0, 0);

    memset(v, 0, sizeof v);
    memset(&m, 0, sizeof m);
    for (int i = 0; i < 6; i++) {
        v[i].x = corner[i][0];
        v[i].y = corner[i][1];
        v[i].colour = 0xFF000000u | GREEN;
    }
    nshvc_draw_list_clear(list, W, H);
    nshvc_draw_tris(list, v, 6, &m);

    memset(&l, 0, sizeof l);
    l.enabled_main = 1;
    l.tiles = tiles;
    l.map = map;
    l.tile_size = 8;
    l.mosaic = 1;
    l.wrap = 1;
    l.draw_list = list;
    l.draw_list_place = pics == 0 ? NSHVC_LIST_OFF : (uint8_t)(pics - 1);
    nshvc_layer_set(0, &l);

    memset(s, 0, sizeof s);
    for (int i = 0; i < H / 32; i++) {
        s[i].x = 96;
        s[i].y = i * 32;
        s[i].width = s[i].height = 4;
        s[i].tiles = tiles;
        s[i].priority = 2;
    }
    nshvc_sprites_show(1, 0);
    nshvc_sprites_set(s, H / 32, 0);
    if (pics == 0) {
        nshvc_line(0, NSHVC_LINE_DRAW_LIST, NSHVC_LIST_OFF);
        nshvc_line(BAND, NSHVC_LINE_DRAW_LIST, NSHVC_LIST_BACK);
        nshvc_line(2 * BAND, NSHVC_LINE_DRAW_LIST, NSHVC_LIST_FRONT);
        for (int y = 3 * BAND; y < H; y++) {
            nshvc_line((uint32_t)y, NSHVC_LINE_DRAW_LIST, NSHVC_LIST_OFF);
            nshvc_line_from((uint32_t)y, SPLIT, NSHVC_LINE_DRAW_LIST, NSHVC_LIST_FRONT);
        }
    }
    pics++;
}

/* what a pixel should have where the layer's list has this place */
static uint32_t want(int place, int x)
{
    int sprite = x >= 96 && x < 128;

    return place == NSHVC_LIST_FRONT ? GREEN : sprite ? BLUE : place == NSHVC_LIST_BACK ? GREEN : RED;
}

static void check(int sc, const uint32_t *p, int w, int h)
{
    static const int bands[4] = { NSHVC_LIST_OFF, NSHVC_LIST_BACK, NSHVC_LIST_FRONT, NSHVC_LIST_OFF };

    if (!p || w != W || h != H) {
        CHECK(0, "scenario %d: a picture of %d x %d: run with RR_SIZE=%dx%d", sc, w, h, W, H);
        return;
    }
    for (int y = 0; y < h; y++) {
        for (int x = 0; x < w; x++) {
            int place = sc > 0 ? sc - 1 : y >= 3 * BAND && x >= SPLIT ? NSHVC_LIST_FRONT : bands[y / BAND];
            uint32_t got = p[y * w + x] & 0xFFFFFF;

            if (got != want(place, x)) {
                CHECK(0, "scenario %d at %d,%d: %06X, want %06X", sc, x, y, (unsigned)got, (unsigned)want(place, x));
                return;
            }
        }
    }
}

static void update(const nshvc_input *in)
{
    (void)in;
    if (pics > checked && checked < SCENARIOS) {
        int w = 0, h = 0;
        const uint32_t *p = nshvc_picture_read(&w, &h);

        check(checked++, p, w, h);
    }
}

static void shutdown(void)
{
    update(NULL);
    CHECK(checked == SCENARIOS, "%d of %d scenarios checked: run with --updates %d", checked, SCENARIOS, SCENARIOS);
    printf(failed ? "list_place: FAILED\n" : "list_place: ok\n");
    fflush(stdout);
    if (failed)
        exit(1);
}

int main(int argc, char **argv)
{
    static nshvc_game g;

    g.id = "list-place";
    g.update_hz = 60;
    g.init = init;
    g.update = update;
    g.draw = draw;
    g.shutdown = shutdown;
    return nshvc_run(&g, argc, argv);
}
