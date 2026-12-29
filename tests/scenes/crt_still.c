/* Cathode on scenes that stand still for some updates (cathode.c scene_still): the scene is then not drawn again, and the
   picture has to be the one it would be if it were, its phosphor and its glass going on in time. To the bit.
     RR_SIZE=1191x893 crt_still --headless --updates 460
     RR_SIZE=1191x893 RR_SCAN=2 RR_DRAWS=2 crt_still --headless --updates 460
   The same pictures twice over. In the first round each new one stands for a few updates, and one for longer than the scene is
   kept; in the second something that is not seen is drawn elsewhere every update, a sprite of no colour or an image past the
   window's edge, so that every one is drawn whole whatever the engine makes of its textures. Tiles, tiles
   between dots, a sprite, what is written into textures as it stands, and a list with an image that fills the window, as a
   movie is. */
#include "nshvc/nshvc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ROUND = 220, OFF = 4 };      /* updates of a round that are looked at, and before each, with the shader off */
static nshvc_layer ground, block;
static nshvc_tiles tiles;
static nshvc_image film;
static nshvc_draw_list list;
static int updates, drawn, failed, looked;
static uint32_t *seen[ROUND];       /* the first round's, a row in every APART */
enum { APART = 37 };
static uint32_t texels[64 * 56];

static void init(void)
{
    static nshvc_map_entry e[1024];
    nshvc_map a = nshvc_map_create(32, 32), b = nshvc_map_create(32, 32);
    int k;
    uint8_t t[64];
    tiles = nshvc_tiles_create(8, 6, 1);
    for (k = 0; k < 6; k++) {
        memset(t, k < 4 ? k : 0, 64);
        nshvc_tiles_write(tiles, (uint32_t)k, t, 1, NSHVC_TILES_PACKED);
    }
    for (k = 0; k < 1024; k++)
        e[k].tile = (uint16_t)(1 + (k + k / 32) % 2);
    nshvc_map_write(a, 0, 0, 32, 32, e);
    for (k = 0; k < 1024; k++)
        e[k].tile = (uint16_t)(k % 32 / 6 % 2 && k / 32 / 5 % 2 ? 3 : 0);
    nshvc_map_write(b, 0, 0, 32, 32, e);
    ground = (nshvc_layer){ .enabled_main = 1, .tile_size = 8, .mosaic = 1, .wrap = 1, .tiles = tiles, .map = a };
    block = ground;
    block.map = b;
    film = nshvc_image_create(64, 56, NSHVC_IMAGE_RGBA);
    list = nshvc_draw_list_create();
}

/* the picture read is the one before the draw this is called from: that of `at`, updates into round `which` */
static void look(int which, int at)
{
    int w, h;
    int y, k, n, most = 0;
    const uint32_t *p = nshvc_picture_read(&w, &h);
    if (!p)
        return;
    if (!which)
        seen[at] = malloc((size_t)w * (size_t)(h / APART + 1) * 4);
    for (y = 0; y < h; y += APART) {
        uint32_t *was = seen[at] + (size_t)w * (size_t)(y / APART);
        const uint32_t *now = p + (size_t)w * (size_t)y;
        if (!which)
            memcpy(was, now, (size_t)w * 4);
        for (k = 0; k < w; k++)
            for (n = 0; n < 24; n += 8) {
                const int d = abs((int)(was[k] >> n & 255) - (int)(now[k] >> n & 255));
                most = d > most ? d : most;
            }
    }
    if (which)
        free(seen[at]);
    if (most) {
        printf("crt_still: %dx%d: picture %d is not what it is drawn whole, by %d steps of 255\n", w, h, at, most);
        failed = 1;
    }
    looked++;
}

static void draw(float between)
{
    nshvc_screen s = { .width = 256, .height = 224, .aspect = 4.0f / 3.0f, .brightness = 15 };
    const int now = updates - 1, which = now / (ROUND + OFF), at = now % (ROUND + OFF) - OFF;
    /* the picture that stands: a new one every 4 updates, then one for 130, then every 3 */
    const int n = at < 0 ? 0 : at < 60 ? at / 4 : at < 190 ? 15 : 16 + (at - 190) / 3, movie = n % 5 > 2 || n == 15;
    const uint32_t p[4] = { 0, 0x101820u + 0x030201u * (unsigned)(n % 9), 0x203018, n % 4 < 2 ? 0xffffff : 0xf0c040 };
    nshvc_sprite one[2] = { { .x = 40 + 9 * n, .y = 60 + 5 * n, .width = 2, .height = 2, .tiles = tiles, .tile = 3, .priority = 3, .x_sub = (int16_t)(n % 3 == 1 ? 77 : 0) },
                            { .x = updates % 200, .y = 20, .width = 1, .height = 1, .tiles = tiles, .tile = 4, .priority = 3 } };
    uint8_t t[64];
    int k;
    (void)between;
    /* once an update, however many times each is drawn (RR_DRAWS) */
    if (drawn != updates && (at > 0 || (which && at == -OFF)))
        look(at > 0 ? which : which - 1, at > 0 ? at - 1 : ROUND - 1);
    drawn = updates;
    if (which == 2) {
        if (!failed && looked != 2 * ROUND) {
            printf("crt_still: %d pictures looked at\n", looked);
            failed = 1;
        }
        if (!failed)
            printf("crt_still: ok: %d pictures the same\n", ROUND);
        fflush(stdout);
        exit(failed);
    }
    nshvc_palette_write_rgb(0, 4, p);
    nshvc_palette_write_rgb(128, 4, p);
    /* a tile that is seen, written while all else stands */
    memset(t, 3, 64);
    if (at % 8 == 5 && n != 15)
        memset(t, 1, 32);
    nshvc_tiles_write(tiles, 3, t, 1, NSHVC_TILES_PACKED);
    nshvc_picture_shader_set(at < 0 ? NSHVC_SHADER_NONE : NSHVC_SHADER_CATHODE);
    if (movie) {
        const nshvc_rect all = { 0, 0, 1191, 893 };
        if (at < 0 || at % 7 != 3) {        /* and an image, written as it was or, now and then, not at all */
            for (k = 0; k < 64 * 56; k++)
                texels[k] = 0xff000000u | (uint32_t)((k * 2654435761u >> 8 & 0x3f3f3f) + 0x050301u * (unsigned)(n + k / 64));
            nshvc_image_write(film, texels);
        }
        s.aspect = NSHVC_ASPECT_FILL;
        nshvc_screen_set(&s);
        nshvc_draw_list_clear(list, 1191, 893);
        nshvc_draw_image(list, film, &all, NULL);
        if (which) {
            const float x = (float)(1300 + updates % 50);
            const nshvc_rect past = { x, 0, x + 8, 8 };
            nshvc_draw_image(list, film, &past, NULL);
        }
        nshvc_picture_lists(&list, 1, (uint32_t)(at > 200 ? 4 * (at - 200) : 0) << 24);
        return;
    }
    block.scroll_x = 5 * n;
    block.scroll_y = 3 * n;
    block.scroll_x_sub = (int16_t)(n % 4 == 2 ? 100 : 0);
    nshvc_screen_set(&s);
    nshvc_mode_set(1, 0, 0);
    nshvc_layer_set(0, &block);
    nshvc_layer_set(1, &ground);
    nshvc_sprites_set(one, which ? 2 : 1, 0);
}

static void update(const nshvc_input *input)
{
    (void)input;
    updates++;
}

int main(int argc, char **argv)
{
    static const nshvc_game game = { .id = "crt-still", .update_hz = 60, .init = init, .update = update, .draw = draw };
    return nshvc_run(&game, argc, argv);
}
