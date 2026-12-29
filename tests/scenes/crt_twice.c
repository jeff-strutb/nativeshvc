/* Cathode on a display that asks for more pictures than the game has updates (cathode.c same_picture): a picture asked for
   again is the one that is there, to the bit, whatever moves from update to update.
     RR_SIZE=1191x893 crt_twice --headless --updates 60
   A bright block runs over a ground that changes colour, and its tile is written anew in every draw, as games do. The shader
   is off for a while and comes back. Then the second draw of an update writes another tile, or moves the block: that is a new
   picture, and has to be seen. */
#include "nshvc/nshvc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { DRAWS = 3, OFF = 20, ON = 26, WRITES = 40, MOVES = 50, END = 58 };       /* updates */
static nshvc_layer ground, block;
static nshvc_tiles tiles;
static int updates, draws, failed, held, changed;
static uint32_t *was;
static size_t was_size;

static void fill(uint8_t *t, int colour) { memset(t, colour, 64); }

static void init(void)
{
    static nshvc_map_entry e[1024];
    nshvc_map a = nshvc_map_create(32, 32), b = nshvc_map_create(32, 32);
    int k;
    uint8_t t[64];
    tiles = nshvc_tiles_create(8, 4, 1);
    for (k = 0; k < 4; k++) {
        fill(t, k);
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
}

/* the picture read is the one before the draw this is called from */
static void look(int update, int nth)
{
    int w, h;
    const uint32_t *p = nshvc_picture_read(&w, &h);
    size_t size = (size_t)w * (size_t)h * 4;
    if (!p)
        return;
    if (nth > 0 && was_size == size) {
        const int same = !memcmp(was, p, size), wanted = update < WRITES || nth > 1;
        if (same != wanted) {
            printf("crt_twice: %dx%d update %d: its picture %d is %s\n", w, h, update, nth + 1, same ? "the one before, and should not be" : "not the one before");
            failed = 1;
        }
        held += same;
        changed += !same;
    }
    if (was_size != size)
        was = realloc(was, size);
    memcpy(was, p, size);
    was_size = size;
}

static void draw(float between)
{
    nshvc_screen s = { .width = 256, .height = 224, .aspect = 4.0f / 3.0f, .brightness = 15 };
    const int n = draws % DRAWS, u = updates;
    const uint32_t p[4] = { 0, 0x101820u + 0x030201u * (unsigned)(u % 9), 0x203018, u % 4 < 2 ? 0xffffff : 0xf0c040 };
    uint8_t t[64];
    (void)between;
    if (draws)
        look(n ? u : u - 1, n ? n - 1 : DRAWS - 1);
    if (u == END && n == DRAWS - 1) {
        if (!failed && (held < 2 * (WRITES - 2) || changed < END - WRITES - 2)) {
            printf("crt_twice: %d held and %d changed: RR_DRAWS did not take\n", held, changed);
            failed = 1;
        }
        if (!failed)
            printf("crt_twice: ok: %d pictures held, %d new\n", held, changed);
        fflush(stdout);
        exit(failed);
    }
    draws++;
    nshvc_palette_write_rgb(0, 4, p);
    fill(t, 1);                             /* the block's tile, written twice over: the last is what counts */
    nshvc_tiles_write(tiles, 3, t, 1, NSHVC_TILES_PACKED);
    fill(t, 3);
    if (u >= WRITES && u < MOVES && n)
        memset(t, 2, 32);
    nshvc_tiles_write(tiles, 3, t, 1, NSHVC_TILES_PACKED);
    block.scroll_x = 5 * u + (u >= MOVES && n);
    block.scroll_y = 3 * u;
    nshvc_screen_set(&s);
    nshvc_picture_shader_set(u >= OFF && u < ON ? NSHVC_SHADER_NONE : NSHVC_SHADER_CATHODE);
    nshvc_mode_set(1, 0, 0);
    nshvc_layer_set(0, &block);
    nshvc_layer_set(1, &ground);
}

static void update(const nshvc_input *input)
{
    (void)input;
    updates++;
}

int main(int argc, char **argv)
{
    static const nshvc_game game = { .id = "crt-twice", .update_hz = 60, .init = init, .update = update, .draw = draw };
#ifdef _WIN32
    _putenv_s("RR_DRAWS", "3");
#else
    setenv("RR_DRAWS", "3", 1);
#endif
    return nshvc_run(&game, argc, argv);
}
