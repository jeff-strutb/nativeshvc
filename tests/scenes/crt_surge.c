/* The display filter's supply (tube.glsl): a picture suddenly brighter swells until the supply has caught up.
     RR_SIZE=1191x893 crt_surge --headless --updates 130        (RR_HDR=2.2: a display that goes brighter)
   Bars of black, greys, white and the three guns are held first: every picture is the one before, to the bit. Then the
   screen's lower half turns white, stays, and turns black: a mark near the side goes outward and comes back, then inward and
   back, and the picture drawn long after is the first one again. */
#include "nshvc/nshvc.h"
#include "steady.h"
#include <math.h>
#include <stdio.h>
#include <string.h>

enum { HELD = 20, OUT = HELD + 50, END = OUT + 50 };        /* pictures: when the lower half lights up, when it goes dark, the last */
static const uint32_t colours[8] = { 0x000000, 0x404040, 0x808080, 0xc0c0c0, 0xffffff, 0xa00000, 0x00a000, 0x0000a0 };
static nshvc_layer layer;
static int drawn, failed;
static uint32_t *first;
static double mark[END + 1];

static void require(int ok, const char *what, double v)
{
    if (!ok) {
        printf("crt_surge: %s (%.4f)\n", what, v);
        failed = 1;
    }
}

static void init(void)
{
    static uint8_t texels[9 * 64];
    static nshvc_map_entry e[1024];
    nshvc_tiles t = nshvc_tiles_create(8, 9, 1);
    nshvc_map m = nshvc_map_create(32, 32);
    int k;
    for (k = 0; k < 9 * 64; k++)
        texels[k] = (uint8_t)(k / 64);
    nshvc_tiles_write(t, 0, texels, 9, NSHVC_TILES_PACKED);
    for (k = 0; k < 1024; k++) {
        int x = k % 32, y = k / 32;
        /* the bars above, the part that lights up below, and three rows of black between with the mark in them */
        e[k].tile = (uint16_t)(y < 12 ? x / 4 : y < 15 ? (x == 30 ? 4 : 0) : 8);
    }
    nshvc_map_write(m, 0, 0, 32, 32, e);
    layer = (nshvc_layer){ .enabled_main = 1, .tile_size = 8, .mosaic = 1, .wrap = 1, .tiles = t, .map = m };
}

static void draw(float between)
{
    nshvc_screen s = { .width = 256, .height = 224, .aspect = NSHVC_ASPECT_FILL, .brightness = 15 };
    uint32_t p[9];
    (void)between;
    memcpy(p, colours, sizeof colours);
    p[8] = drawn >= HELD && drawn < OUT ? 0xffffff : 0;
    nshvc_palette_write_rgb(0, 9, p);
    nshvc_screen_set(&s);
    nshvc_display_filter(NSHVC_FILTER_CRT);
    nshvc_mode_set(3, 0, 0);
    nshvc_layer_set(0, &layer);
    drawn++;
}

static void update(const nshvc_input *input)
{
    int w, h, k, x, y, n = drawn - 1;
    double at = 0.0, all = 0.0;
    size_t size;
    const uint32_t *p;
    (void)input;
    if (n < 0 || n > END || !(p = nshvc_picture_read(&w, &h)))
        return;
    size = (size_t)w * (size_t)h * 4;
    if (!first) {
        first = malloc(size);
        memcpy(first, p, size);
    }
    if (n < HELD)
        require(!memcmp(first, p, size), "a held picture is steady, picture", n);
    for (y = 101 * h / 224; y < 115 * h / 224; y++)         /* the mark's middle, across, in dots */
        for (x = 232 * w / 256; x < w; x++) {
            double l = pow((double)(p[y * w + x] >> 8 & 255) / 255.0, 2.2);
            at += l * x;
            all += l;
        }
    mark[n] = all > 0.0 ? at / all / w * 256.0 : 0.0;
    if (n == END) {
        double out = 0.0, in = 0.0, was = mark[HELD - 1];
        for (k = HELD; k < OUT; k++)
            out = fmax(out, mark[k] - was);
        for (k = OUT; k < END; k++)
            in = fmin(in, mark[k] - was);
        require(out > 0.15 && out < 1.0, "the side goes outward when the screen lights up, dots", out);
        require(in < -0.15 && in > -1.0, "the side goes inward when it goes dark, dots", in);
        require(fabs(mark[OUT - 1] - was) < 0.04, "it comes back while the screen is bright, dots", mark[OUT - 1] - was);
        require(!memcmp(first, p, size), "long after, the picture is the first one again", mark[END] - was);
        if (!failed)
            printf("crt_surge: %dx%d ok: the picture's side goes %.2f dots out and %.2f in\n", w, h, out, -in);
        fflush(stdout);
        exit(failed);
    }
}

int main(int argc, char **argv)
{
    static const nshvc_game game = { .id = "crt-surge", .update_hz = 60, .init = init, .update = update, .draw = draw };
    steady(0);
    return nshvc_run(&game, argc, argv);
}
