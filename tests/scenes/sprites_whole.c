/* sprites_whole.c: every sprite is whole, wherever on the picture it stands, whatever of it lies between dots. Headless, a wide screen
 * at a window's size that isn't a whole number of pixels to a dot:
 *
 *   RR_SIZE=1920x1080 sprites_whole --headless --updates 9
 *
 * BG1 is solid blue and BG2, over it, green in every other tile, both scrolled by the scenario's fraction. 7 x 5 sprites of 16 x 16 in
 * red stand over all of the picture, one of them across its very middle, moved by the scenario's fraction too. The middle of
 * each quarter of each has to be red. On some Intel GPUs only those in the target's top left quarter were (6.42.2 to 6.43.1).
 *
 * Prints FAIL and exits 1 on any difference. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nshvc/nshvc.h"

#define W 398
#define H 224
#define SCENARIOS 9
#define ACROSS 7
#define DOWN 5

static nshvc_tiles tiles;
static nshvc_map solid, half;
static int failed, pics, checked;
/* the layers' fractions across and down, and the sprites' */
static const int16_t SUB[SCENARIOS][4] = {
    { 0, 0, 0, 0 }, { 99, 0, 0, 0 }, { 0, 99, 0, 0 }, { 99, 131, 0, 0 },
    { 0, 0, 77, 0 }, { 0, 0, 0, 77 }, { 99, 0, 77, 200 }, { 0, 99, 200, 77 }, { 99, 131, 30, 160 }
};

#define CHECK(c, ...) do { if (!(c)) { failed = 1; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int sprite_x(int i) { return W / 2 - 8 + (i - ACROSS / 2) * 58; }
static int sprite_y(int j) { return H / 2 - 8 + (j - DOWN / 2) * 46; }

static void init(void)
{
    static uint8_t t[3 * 64];
    static nshvc_map_entry e[64 * 32];
    uint16_t c;
    int i;

    memset(t, 1, 64);
    memset(t + 64, 0, 64);
    memset(t + 128, 2, 64);
    for (i = 0; i < 64; i++)            /* a tile with holes, so its layer is drawn with them */
        if ((i ^ i >> 3) & 1)
            t[128 + i] = 0;
    tiles = nshvc_tiles_create(4, 32, 1);
    nshvc_tiles_write(tiles, 0, t, 3, NSHVC_TILES_PACKED);
    for (i = 16; i < 32; i++)
        nshvc_tiles_write(tiles, (uint16_t)i, t, 1, NSHVC_TILES_PACKED);
    solid = nshvc_map_create(64, 32);
    nshvc_map_write(solid, 0, 0, 64, 32, e);
    for (i = 0; i < 64 * 32; i++)
        e[i].tile = (i + i / 64) & 1 ? 2 : 1;
    half = nshvc_map_create(64, 32);
    nshvc_map_write(half, 0, 0, 64, 32, e);
    c = 0x0000;
    nshvc_palette_write(0, 1, &c);
    c = 0x7C00;
    nshvc_palette_write(1, 1, &c);
    c = 0x03E0;
    nshvc_palette_write(2, 1, &c);
    c = 0x001F;
    nshvc_palette_write(129, 1, &c);
}

static void draw(float between)
{
    nshvc_screen scr;
    nshvc_sprite s[ACROSS * DOWN];
    nshvc_layer l;
    const int16_t *sub = SUB[pics < SCENARIOS ? pics : SCENARIOS - 1];
    int i;

    (void)between;
    memset(&scr, 0, sizeof scr);
    scr.width = W;
    scr.height = H;
    scr.aspect = 16.0f / 9.0f;
    scr.brightness = 15;
    nshvc_screen_set(&scr);
    memset(&l, 0, sizeof l);
    for (i = 0; i < 4; i++)
        nshvc_layer_set((uint8_t)i, &l);
    nshvc_mode_set(1, 0, 0);
    l.enabled_main = 1;
    l.tiles = tiles;
    l.tile_size = 8;
    l.mosaic = 1;
    l.wrap = 1;
    l.scroll_x_sub = sub[0];
    l.scroll_y_sub = sub[1];
    l.map = half;
    nshvc_layer_set(0, &l);
    l.map = solid;
    nshvc_layer_set(1, &l);
    memset(s, 0, sizeof s);
    for (i = 0; i < ACROSS * DOWN; i++) {
        s[i].x = sprite_x(i % ACROSS);
        s[i].y = sprite_y(i / ACROSS);
        s[i].x_sub = sub[2];
        s[i].y_sub = sub[3];
        s[i].width = s[i].height = 2;
        s[i].tiles = tiles;
        s[i].tile = 0;
        s[i].priority = 3;
    }
    nshvc_sprites_set(s, ACROSS * DOWN, 0);
    pics++;
}

static void check(int sc, const uint32_t *p, int w, int h)
{
    int i, k, lost = 0;
    if (!p || w < W || h < H) {
        CHECK(0, "scenario %d: a picture of %d x %d: run with RR_SIZE=1920x1080", sc, w, h);
        return;
    }
    for (i = 0; i < ACROSS * DOWN; i++) {
        int seen = 0;
        for (k = 0; k < 4; k++) {
            /* the sprite's tiles are 0, 1 over 16, 17: the second is see-through, so three quarters of it are red */
            const float x = (float)sprite_x(i % ACROSS) + (float)SUB[sc][2] / 256.0f + (k & 1 ? 12.0f : 4.0f);
            const float y = (float)sprite_y(i / ACROSS) + (float)SUB[sc][3] / 256.0f + (k & 2 ? 12.0f : 4.0f);
            const uint32_t c = p[(int)(y * (float)h / H) * w + (int)(x * (float)w / W)] & 0xFFFFFFu;
            if (k != 1 && c == 0xFF0000u)
                seen |= 1 << k;
        }
        if (seen != 13) {
            lost++;
            CHECK(0, "scenario %d: sprite %d, %d is not whole (%x)", sc, i % ACROSS, i / ACROSS, seen);
        }
    }
    printf("scenario %d: %d of %d sprites whole\n", sc, ACROSS * DOWN - lost, ACROSS * DOWN);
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
    printf(failed ? "sprites_whole: FAILED\n" : "sprites_whole: ok\n");
    fflush(stdout);
    if (failed)
        exit(1);
}

int main(int argc, char **argv)
{
    static nshvc_game g;

    g.id = "sprites-whole";
    g.update_hz = 60;
    g.init = init;
    g.update = update;
    g.draw = draw;
    g.shutdown = shutdown;
    return nshvc_run(&g, argc, argv);
}
