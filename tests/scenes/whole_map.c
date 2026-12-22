/* whole_map.c: Mode 7's plane of a whole map (6.26), checked against window pixels worked out by hand. Headless, the
 * screen 256 x 224 at square pixels in a window four times its size:
 *
 *   RR_SIZE=1024x896 whole_map --headless --updates 6
 *
 * The map is 256 x 256 tiles, a plane of 2048 x 2048 texels. Its tiles show nothing but two: green at tile (200, 200), so
 * from texel 1600, past the console's plane, and red at tile (72, 72), from texel 576. The plane's row at the screen's
 * first is its row 1, as the console's.
 *
 *  0    whole_map, the identity, scroll 1500 with the centre 0: green on columns 100 to 107 and rows 99 to 106
 *  1    the same without whole_map: the scroll kept to 10 bits is 476, so red is in that place
 *  2    whole_map, scroll 3548: the plane repeats after 2048 texels, so green again
 *  3    whole_map, eight texels a screen pixel (two a window pixel, so read from the plane in colour), the centre on the
 *       green tile's corner and that at column 100, line 100: green on that one screen pixel
 *  4    the same without whole_map about the red tile: the planes made for the console's size again
 *  5    0 once more
 *
 * Prints FAIL and exits 1 on any difference. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nshvc/nshvc.h"

#define SCENARIOS 6
#define SCALE 4
#define W (256 * SCALE)
#define H (224 * SCALE)
#define SIDE 256

static const struct { int whole, scale, centre, scroll, outside, size; uint16_t want; } scene[SCENARIOS] = {
    { 1, 256, 0, 1500, 1, 8, 0x03E0 },
    { 0, 256, 0, 1500, 1, 8, 0x001F },
    { 1, 256, 0, 3548, 0, 8, 0x03E0 },
    { 1, 2048, 1600, 1500, 1, 1, 0x03E0 },
    { 0, 2048, 576, 476, 1, 1, 0x001F },
    { 1, 256, 0, 1500, 1, 8, 0x03E0 }
};

static int failed, pics, checked;
#define CHECK(c, ...) do { if (!(c)) { failed = 1; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static nshvc_tiles tiles;
static nshvc_map map;

static uint32_t rgb_of(uint16_t c)
{
    uint32_t r = c & 31, g = (c >> 5) & 31, b = (c >> 10) & 31;
    return (r << 3 | r >> 2) << 16 | (g << 3 | g >> 2) << 8 | (b << 3 | b >> 2);
}

static void init(void)
{
    static uint8_t t[3 * 64];
    static nshvc_map_entry e[SIDE * SIDE];
    static const uint16_t colours[3] = { 0x1084, 0x03E0, 0x001F };      /* grey, green, red */

    memset(t + 64, 1, 64);
    memset(t + 128, 2, 64);
    tiles = nshvc_tiles_create(8, 3, 1);
    nshvc_tiles_write(tiles, 0, t, 3, NSHVC_TILES_MODE7);
    e[200 * SIDE + 200].tile = 1;
    e[72 * SIDE + 72].tile = 2;
    map = nshvc_map_create(SIDE, SIDE);
    nshvc_map_write(map, 0, 0, SIDE, SIDE, e);
    nshvc_palette_write(0, 3, colours);
}

static void draw(float between)
{
    nshvc_screen s;
    nshvc_layer l;
    nshvc_mode7 m;
    int k = pics < SCENARIOS ? pics : SCENARIOS - 1;

    (void)between;
    memset(&s, 0, sizeof s);
    s.width = 256;
    s.height = 224;
    s.aspect = 256.0f / 224.0f;
    s.brightness = 15;
    nshvc_screen_set(&s);
    nshvc_mode_set(7, 0, 0);
    memset(&l, 0, sizeof l);
    l.enabled_main = 1;
    l.mosaic = 1;
    nshvc_layer_set(0, &l);
    memset(&m, 0, sizeof m);
    m.a = m.d = (int16_t)scene[k].scale;
    m.centre_x = m.centre_y = (int16_t)scene[k].centre;
    m.scroll_x = m.scroll_y = (int16_t)scene[k].scroll;
    m.outside = (uint8_t)scene[k].outside;
    m.whole_map = (uint8_t)scene[k].whole;
    m.tiles = tiles;
    m.map = map;
    nshvc_mode7_set(&m);
    pics++;
}

#define AT(x, y) (p[(y) * W + (x)] & 0xFFFFFFu)

static void check(int k, const uint32_t *p, int w, int h)
{
    int x0 = 100 * SCALE, y0 = 99 * SCALE, x1 = x0 + scene[k].size * SCALE - 1, y1 = y0 + scene[k].size * SCALE - 1;
    uint32_t want = rgb_of(scene[k].want), grey = 0x212121u;
    int x, y, inside = 0, outside = 0;

    if (!p || w != W || h != H) {
        CHECK(0, "scenario %d: no picture of %d x %d (%d x %d): run with RR_SIZE=%dx%d", k, W, H, w, h, W, H);
        return;
    }
    for (y = y0 - 4; y <= y1 + 4; y++)
        for (x = x0 - 4; x <= x1 + 4; x++) {
            if (x >= x0 && x <= x1 && y >= y0 && y <= y1)
                inside += AT(x, y) != want;
            else
                outside += AT(x, y) != grey;
        }
    CHECK(!inside && !outside, "scenario %d: %d pixels of the tile and %d round it not as they should be (%06x at its corner)", k,
          inside, outside, AT(x0, y0));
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
    printf(failed ? "whole_map: FAILED\n" : "whole_map: ok\n");
    fflush(stdout);
    if (failed)
        exit(1);
}

int main(int argc, char **argv)
{
    static nshvc_game g;

    g.id = "whole-map";
    g.update_hz = 60;
    g.init = init;
    g.update = update;
    g.draw = draw;
    g.shutdown = shutdown;
    return nshvc_run(&g, argc, argv);
}
