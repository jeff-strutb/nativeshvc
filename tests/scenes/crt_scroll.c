/* Run with --headless --updates 132, at any RR_SIZE >= 512x448. A scene that scrolls between dots under the display filter:
   a stroke one dot wide and one a line tall, of tiles that cover all behind them, of see-through ones and of sprites, is as
   bright at every sixteenth of a dot as on one, and lies where it was put; so nothing pulses or jumps as it moves, nor as
   the scene comes to rest on whole dots, which the beam is sent another way. A white line as tall as a scanline is over the
   window's white in its middle and gives up a little of its light there (show_tube lines_light): 4 hundredths at most, where
   nothing else may lose 2. RR_SAY=1 prints every number. */
#include "nshvc/nshvc.h"
#include "steady.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>

enum { SOLID, CLEAR, SPRITE, KINDS };
enum { PLACES = 11, HELD = 2 };       /* pictures each place is held: a stroke's glow is gone from the last */
static const char *const names[KINDS] = { "solid", "see-through", "sprite" };
static const int at[PLACES] = { 0, 1, 16, 48, 64, 100, 128, 160, 192, 240, 255 };     /* 256ths of a dot */
static nshvc_tiles tiles;
static nshvc_map maps[2][2], plain;
static int drawn, read_so_far, w, h, failed;

static nshvc_map stroke(int upright, uint16_t line, uint16_t rest)
{
    static nshvc_map_entry e[32 * 32];
    nshvc_map m = nshvc_map_create(32, 32);
    for (int k = 0; k < 32 * 32; ++k)
        e[k].tile = (upright ? k % 32 == 16 : k / 32 == 14) ? line : rest;
    nshvc_map_write(m, 0, 0, 32, 32, e);
    return m;
}

static void init(void)
{
    static uint8_t t[6][64];
    const uint16_t colours[4] = { 0, 0x7fff, 0, 0 };
    for (int k = 0; k < 64; ++k) {
        int x = k & 7, y = k >> 3;
        t[1][k] = x == 0 ? 1 : 2, t[2][k] = y == 0 ? 1 : 2;     /* at the tile's own edge, where one tile ends and another begins */
        t[3][k] = x == 0, t[4][k] = y == 0;
        t[5][k] = 2;
    }
    tiles = nshvc_tiles_create(4, 6, 1);
    nshvc_tiles_write(tiles, 0, t, 6, NSHVC_TILES_PACKED);
    for (int upright = 0; upright < 2; ++upright) {
        maps[SOLID][upright] = stroke(upright, upright ? 1 : 2, 5);
        maps[CLEAR][upright] = stroke(upright, upright ? 3 : 4, 0);
    }
    plain = stroke(0, 0, 0);
    nshvc_palette_write(0, 4, colours);
    nshvc_palette_write(128, 4, colours);
}

static void draw(float between)
{
    int c = drawn / HELD, place = c % PLACES, upright = c / PLACES % 2, kind = c / PLACES / 2;
    nshvc_screen screen = { .width = 256, .height = 224, .aspect = NSHVC_ASPECT_FILL, .brightness = 15 };
    nshvc_layer l = { .enabled_main = 1, .tile_size = 8, .mosaic = 1, .wrap = 1, .tiles = tiles };
    static nshvc_sprite s[32];
    (void)between;
    if (kind >= KINDS)
        return;
    nshvc_display_filter(NSHVC_FILTER_CRT);
    nshvc_screen_set(&screen);
    nshvc_mode_set(1, 0, 0);
    l.map = kind == SPRITE ? plain : maps[kind][upright];
    if (kind != SPRITE && upright)
        l.scroll_x_sub = (int16_t)at[place];
    else if (kind != SPRITE)
        l.scroll_y_sub = (int16_t)at[place];
    nshvc_layer_set(0, &l);
    for (int k = 0; k < 32; ++k) {
        s[k] = (nshvc_sprite){ .x = upright ? 128 : k * 8, .y = upright ? k * 8 : 112, .width = 1, .height = 1, .tiles = tiles,
                               .tile = upright ? 3 : 4, .priority = 3 };
        if (upright)
            s[k].x_sub = (int16_t)-at[place];
        else
            s[k].y_sub = (int16_t)-at[place];
    }
    nshvc_limits_set(&(nshvc_limits){ 0 });
    nshvc_sprites_set(s, kind != SPRITE ? 0 : upright ? 28 : 32, 0);
    ++drawn;
}

static void update(const nshvc_input *in)
{
    static double light0, place0;
    int c = read_so_far / HELD, place = c % PLACES, upright = c / PLACES % 2, kind = c / PLACES / 2;
    int last = read_so_far % HELD == HELD - 1;
    double sum = 0, mean = 0, off, scale;
    const uint32_t *p;
    (void)in;
    if (drawn == read_so_far)
        return;
    ++read_so_far;
    if (!last)
        return;
    p = nshvc_picture_read(&w, &h);
    if (!p || w < 512 || h < 448) {
        fprintf(stderr, "crt_scroll: no picture, or one too small\n");
        exit(1);
    }
    /* across the stroke, six dots each side of it, along the middle half of its length */
    scale = upright ? w / 256.0 : h / 224.0;
    for (int k = (int)((upright ? 122 : 106) * scale); k < (int)((upright ? 135 : 119) * scale); ++k)
        for (int n = (upright ? h : w) / 4; n < (upright ? h : w) * 3 / 4; ++n) {
            double v = pow((p[upright ? n * w + k : k * w + n] >> 8 & 255) / 255.0, 2.2);
            sum += v, mean += v * (k + 0.5);
        }
    mean /= sum * scale;
    if (!place)
        light0 = sum, place0 = mean;
    off = mean - place0 + at[place] / 256.0;
    if (getenv("RR_SAY"))
        printf("%-12s %-8s %3d/256: light %.4f, off its place by %.4f\n", names[kind], upright ? "upright" : "level", at[place], sum / light0, off);
    if (sum < 1 || fabs(sum / light0 - 1) > (upright ? 0.02 : 0.04) || fabs(off) > 0.075) {
        fprintf(stderr, "crt_scroll: %dx%d: %s, %s, %d/256 of a dot: light %.4f, off its place by %.4f\n", w, h, names[kind],
                upright ? "upright" : "level", at[place], sum / light0, off);
        failed = 1;
    }
    if (c == KINDS * 2 * PLACES - 1) {
        if (!failed)
            printf("crt_scroll: %dx%d ok\n", w, h);
        exit(failed);
    }
}

int main(int argc, char **argv)
{
    nshvc_game game = { .id = "crt-scroll", .update_hz = 60, .init = init, .update = update, .draw = draw };
    steady(1);
    return nshvc_run(&game, argc, argv);
}
