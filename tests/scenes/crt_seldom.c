/* crt_seldom.c: a picture of Cathode's read when few are, headless: what the beam, the phosphor and the glass keep from one
   picture to the next is there whether or not any before it was looked at (rr.h, a light target's pass).
     RR_SIZE=1191x893 crt_seldom --headless --updates 120
   The same updates twice over, the shader off for a few before each: a block moves, then stands. In the first round every
   picture is read, in the second only the two looked at: one in which the block moves, and one long after it stopped. */
#include "nshvc/nshvc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { ROUND = 50, OFF = 4, STANDS = 20, MOVING = 12, STOOD = 40 };     /* updates */
static nshvc_layer block;
static int updates, failed, looked;
static uint32_t *seen[2];

static void init(void)
{
    static nshvc_map_entry e[1024];
    uint8_t t[2 * 64];
    int k;
    block = (nshvc_layer){ .enabled_main = 1, .tile_size = 8, .mosaic = 1, .wrap = 1 };
    block.tiles = nshvc_tiles_create(8, 2, 1);
    block.map = nshvc_map_create(32, 32);
    for (k = 0; k < 2 * 64; k++)
        t[k] = (uint8_t)(k / 64);
    nshvc_tiles_write(block.tiles, 0, t, 2, NSHVC_TILES_PACKED);
    for (k = 0; k < 1024; k++)
        e[k].tile = (uint16_t)(k % 32 > 8 && k % 32 < 14 && k / 32 > 8 && k / 32 < 16);
    nshvc_map_write(block.map, 0, 0, 32, 32, e);
}

/* called from the draw after the picture of update `at` of round `which` */
static void look(int which, int at)
{
    const int n = at == MOVING ? 0 : at == STOOD ? 1 : -1;
    const uint32_t *p;
    int w, h, lit = 0;
    size_t i, off = 0, all;
    if ((which && n < 0) || !(p = nshvc_picture_read(&w, &h)) || n < 0)
        return;
    all = (size_t)w * (size_t)h;
    if (!which) {
        seen[n] = malloc(all * 4);
        memcpy(seen[n], p, all * 4);
        return;
    }
    for (i = 0; i < all; i++) {
        off += p[i] != seen[n][i];
        lit |= (p[i] & 255) > 128;
    }
    if (off || !lit) {
        printf("crt_seldom: %dx%d update %d: %lu pixels are not what they are when every picture is read%s\n", w, h, at, (unsigned long)off, lit ? "" : ", and nothing is lit");
        failed = 1;
    }
    looked++;
}

static void draw(float between)
{
    const nshvc_screen s = { .width = 256, .height = 224, .aspect = 4.0f / 3.0f, .brightness = 15 };
    const int now = updates - 1, which = now / (ROUND + OFF), at = now % (ROUND + OFF) - OFF;
    const uint32_t p[2] = { 0x101820, 0xffffff };
    (void)between;
    if (at > 0)
        look(which, at - 1);
    if (which == 2) {
        if (!failed && looked == 2)
            printf("crt_seldom: ok: %d pictures the same\n", looked);
        fflush(stdout);
        exit(failed || looked != 2);
    }
    nshvc_palette_write_rgb(0, 2, p);
    block.scroll_x = 4 * (at < 0 ? 0 : at < STANDS ? at : STANDS);
    nshvc_screen_set(&s);
    nshvc_picture_shader_set(at < 0 ? NSHVC_SHADER_NONE : NSHVC_SHADER_CATHODE);
    nshvc_mode_set(1, 0, 0);
    nshvc_layer_set(0, &block);
}

static void update(const nshvc_input *input)
{
    (void)input;
    updates++;
}

int main(int argc, char **argv)
{
    static const nshvc_game game = { .id = "crt-seldom", .update_hz = 60, .init = init, .update = update, .draw = draw };
    return nshvc_run(&game, argc, argv);
}
