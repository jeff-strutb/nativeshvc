/* Run with --headless --updates 126, at any RR_SIZE >= 256x224, and with RR_HDR=N
   as for a display N times as bright as its white. What the display
   filter does to a picture, in numbers: tones and primaries keep their light,
   colours their strength and hue, flat or in small things beside white,
   dithers run together while a letter's stroke does not, nor writing
   sent at two columns to a dot, on a sheet over the picture, on a hires row or in finer tiles, nothing beats with
   the window's pixels, the halo is slight, the phosphor is quick, an
   interlaced screen is as bright as any and steady, and the picture keeps its shape.
   RR_SAY=1 prints every number. */
#include "nshvc/nshvc.h"
#include "steady.h"
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { GREY_32, GREY_96, GREY_160, GREY_224, RED, GREEN, BLUE, COLUMNS, CHECKS, LINES, STROKE, BLOCK, DOT, DARK, SHAPE,
       FIELDS, SHEET, HIRES, FINE, COLOURS, SMALL, CARDS };
static const char *const names[CARDS] = { "grey 32", "grey 96", "grey 160", "grey 224", "red", "green", "blue", "columns",
    "checks", "lines", "stroke", "block", "dot", "dark", "shape", "fields", "sheet", "hires", "fine", "colours",
    "small" };
enum { HELD = 6 };              /* pictures each card is held for, the last measured: by then the one before has faded past the last step of 255 */

static nshvc_image card, sheet;
static nshvc_draw_list list;
static uint32_t dots[256 * 224];
static int drawn, read_so_far, w, h, say;
static uint32_t *previous;              /* the picture before */
static double field_light;
static double above = 1;        /* RR_HDR: what is read is dimmed so many times */

static void require(int ok, const char *card_name, const char *what, double got)
{
    if (say)
        printf("%-9s %-34s %.4f\n", card_name, what, got);
    if (!ok) {
        fprintf(stderr, "crt_look: %dx%d: %s: %s (%.4f)\n", w, h, card_name, what, got);
        exit(1);
    }
}

static uint32_t grey(int v) { return 0xff000000u | (uint32_t)v * 0x10101u; }

/* 8 hues across; down, full and paler and darker: the strongest a picture has, and what art is mostly made of */
static uint32_t colour(int hue, int kind)
{
    static const double sat[7] = { 1, 1, 1, 0.6, 0.6, 0.3, 0.3 }, most[7] = { 1, 0.7, 0.4, 1, 0.7, 1, 0.6 };
    uint32_t v = 0xff000000u;
    for (int k = 0; k < 3; ++k) {
        double at = fmod(hue * 0.75 + (k == 0 ? 5 : k == 1 ? 3 : 1), 6), lit = fmax(0, fmin(1, fmin(at, 4 - at)));
        v |= (uint32_t)(255 * most[kind] * (1 - sat[kind] * lit) + 0.5) << (16 - 8 * k);
    }
    return v;
}

static uint32_t dot(int c, int x, int y)
{
    switch (c) {
    case GREY_32: return grey(32);
    case GREY_96: return grey(96);
    case GREY_160: return grey(160);
    case GREY_224: return grey(224);
    case RED: return 0xffd00000u;
    case GREEN: return 0xff00d000u;
    case BLUE: return 0xff0000d0u;
    case COLUMNS: return grey(x & 1 ? 255 : 0);
    case CHECKS: return grey((x + y) & 1 ? 255 : 0);
    case LINES: return grey(y & 1 ? 255 : 0);
    case STROKE: return grey(x == 128 || x == 129 ? 255 : 0);
    case BLOCK: return grey(x >= 112 && x < 144 && y >= 96 && y < 128 ? 255 : 0);
    case DOT: return grey(x == 128 && y == 112 ? 255 : 0);
    case SHAPE: return grey(200);
    case COLOURS: return colour(x / 32, y / 32);
    /* the same as 4 dot squares, every other one white above and black below */
    case SMALL: return ((x / 4 + y / 4) & 1) ? grey(y / 32 & 1 ? 0 : 255) : colour(x / 32, y / 32);
    default: return grey(0);
    }
}

static void init(void)
{
    say = getenv("RR_SAY") != NULL;
    if (getenv("RR_HDR"))
        above = fmax(atof(getenv("RR_HDR")), 1);
    card = nshvc_image_create(256, 224, NSHVC_IMAGE_RGBA);
    list = nshvc_draw_list_create();
}

/* strokes of two columns of the 512 with two between them, and dark ones where a letter ends: on a sheet a game lays over its
   picture, as mode 5 has them, and in tiles of two texels to a dot. In dots that is every other one, as a dither is */
static void writing(int c)
{
    static uint32_t on[512 * 224];
    static uint8_t tile[256];
    static nshvc_map_entry entries[32 * 32];
    static nshvc_tiles tiles, fine;
    static nshvc_map map;
    nshvc_layer l = { .enabled_main = 1, .enabled_sub = 1, .tile_size = 8, .mosaic = 1, .wrap = 1 };
    uint16_t white = 0x7fff;
    if (c == SHEET) {
        for (int i = 0; i < 512 * 224; ++i)
            on[i] = grey(i & 2 ? 255 : 0);
        sheet = nshvc_image_create(512, 224, NSHVC_IMAGE_RGBA);
        nshvc_image_write(sheet, on);
        nshvc_overlay_set(0, sheet, (const float[6]){ 0, 0, (float)w, 0, 0, (float)h }, 1);
        return;
    }
    if (!map.id) {
        for (int i = 0; i < 256; ++i)
            tile[i] = i & 2 ? 1 : 0;
        tiles = nshvc_tiles_create(4, 2, 1);
        nshvc_tiles_write(tiles, 0, tile, 2, NSHVC_TILES_PACKED);
        fine = nshvc_tiles_create(4, 1, 2);
        nshvc_tiles_write(fine, 0, tile, 1, NSHVC_TILES_PACKED);
        map = nshvc_map_create(32, 32);
        nshvc_map_write(map, 0, 0, 32, 32, entries);
        nshvc_palette_write(1, 1, &white);
        white = 0;
        nshvc_palette_write(0, 1, &white);
    }
    l.tiles = c == FINE ? fine : tiles;
    l.map = map;
    nshvc_mode_set(c == FINE ? 1 : 5, 0, 0);
    nshvc_layer_set(0, &l);
}

static void draw(float between)
{
    int c = drawn / HELD, x, y;
    nshvc_screen screen = { .width = 256, .height = 224, .aspect = NSHVC_ASPECT_FILL };
    nshvc_rect all = { 0, 0, 256, 224 };
    (void)between;
    if (c >= CARDS)
        return;
    /* the colour cards begin with the filter off, so it is also turned on again */
    nshvc_picture_shader_set(c >= COLOURS && drawn % HELD == 0 ? NSHVC_SHADER_NONE : NSHVC_SHADER_CATHODE);
    if (c == FIELDS) {
        uint16_t half = 0x4210;
        nshvc_palette_write(0, 1, &half);
        screen.interlace = 1;
        screen.brightness = 15;
        nshvc_screen_set(&screen);
        ++drawn;
        return;
    }
    if (c == HIRES || c == FINE) {
        nshvc_overlay_set(0, (nshvc_image){ 0 }, NULL, 0);
        screen.brightness = 15;
        nshvc_screen_set(&screen);
        writing(c);
        ++drawn;
        return;
    }
    if (c == SHEET && drawn % HELD == 0)
        writing(c);
    if (c == SHAPE)
        screen.aspect = w > h ? 0.75f : 3.0f;       /* bars at the sides, or above and below */
    nshvc_screen_set(&screen);
    if (drawn % HELD == 0) {
        for (y = 0; y < 224; ++y)
            for (x = 0; x < 256; ++x)
                dots[y * 256 + x] = dot(c, x, y);
        nshvc_image_write(card, dots);
    }
    nshvc_draw_list_clear(list, 256, 224);
    nshvc_draw_image(list, card, &all, NULL);
    nshvc_picture_lists(&list, 1, 0);
    ++drawn;
}

static double light(const uint32_t *p, int x, int y, int channel)
{
    static double of[256];
    if (of[255] == 0.0)
        for (int i = 0; i < 256; ++i)
            of[i] = pow(i / 255.0, 2.2) * above;
    return of[p[y * w + x] >> channel & 255];
}

/* the mean of a part of the picture, in 256ths and 224ths of it, each window pixel by how much of it is inside */
static double mean(const uint32_t *p, double x0, double y0, double x1, double y1, int channel)
{
    double sum = 0, area = 0;
    x0 *= w / 256.0, x1 *= w / 256.0, y0 *= h / 224.0, y1 *= h / 224.0;
    for (int y = (int)y0; y < h && y < y1; ++y) {
        double in_y = fmin(y + 1, y1) - fmax(y, y0);
        for (int x = (int)x0; x < w && x < x1; ++x) {
            double a = in_y * (fmin(x + 1, x1) - fmax(x, x0));
            sum += a * light(p, x, y, channel);
            area += a;
        }
    }
    return sum / area;
}

/* Oklab: how light (0), and the two axes of colour, of light in sRGB's primaries */
static void oklab(const double c[3], double out[3])
{
    double l = cbrt(0.4122214708 * c[0] + 0.5363325363 * c[1] + 0.0514459929 * c[2]);
    double m = cbrt(0.2119034982 * c[0] + 0.6806995451 * c[1] + 0.1073969566 * c[2]);
    double s = cbrt(0.0883024619 * c[0] + 0.2817188376 * c[1] + 0.6299787005 * c[2]);
    out[0] = 0.2104542553 * l + 0.7936177850 * m - 0.0040720468 * s;
    out[1] = 1.9779984951 * l - 2.4285922050 * m + 0.4505937099 * s;
    out[2] = 0.0259040371 * l + 0.7827717662 * m - 0.8086757660 * s;
}

/* the light of a part of the card itself, in dots. The window with no filter is not it: a dot's edge inside a window pixel
   is mixed there as a voltage, which is darker than the light of its two sides, and small squares are nearly all edge */
static double asked(int x0, int y0, int x1, int y1, int channel)
{
    double sum = 0;
    for (int y = y0; y < y1; ++y)
        for (int x = x0; x < x1; ++x)
            sum += pow((dots[y * 256 + x] >> channel & 255) / 255.0, 2.2);
    return sum / ((x1 - x0) * (y1 - y0));
}

/* each patch's colour, seen from where its dots run together, to the card's: how strong, and its hue */
static void colours(const uint32_t *p, int c)
{
    double least = 9, most = 0, turned = 0, dimmest = 9, away = 0;
    for (int j = 0; j < 7; ++j)
        for (int i = 0; i < 8; ++i) {
            double got[3], want[3], a[3], b[3], strong;
            for (int k = 0; k < 3; ++k) {
                got[k] = mean(p, 32 * i + 8, 32 * j + 8, 32 * i + 24, 32 * j + 24, 16 - 8 * k);
                want[k] = asked(32 * i + 8, 32 * j + 8, 32 * i + 24, 32 * j + 24, 16 - 8 * k);
            }
            oklab(got, a);
            oklab(want, b);
            strong = hypot(a[1], a[2]) / hypot(b[1], b[2]);
            away = fmax(away, hypot(a[1] - b[1], a[2] - b[2]));
            least = fmin(least, strong);
            most = fmax(most, strong);
            dimmest = fmin(dimmest, a[0] / b[0]);
            turned = fmax(turned, fabs(remainder(atan2(a[2], a[1]) - atan2(b[2], b[1]), 6.283185307)) * 57.29578);
        }
    if (c == SMALL) {
        /* half of it white or black: too pale for a share of its strength to say much. 0.02 can just be seen */
        require(away < 0.005, names[c], "a colour moved, in Oklab", away);
    } else {
        require(least > 0.975, names[c], "the dullest colour, of its own", least);
        require(most < 1.025, names[c], "the strongest, of its own", most);
        require(turned < 1.5, names[c], "a hue turned, degrees", turned);
    }
    require(dimmest > 0.98, names[c], "the least lightness kept", dimmest);
}

static double peak(const uint32_t *p, double x0, double y0, double x1, double y1, double *least)
{
    double most = 0;
    *least = 9;
    for (int y = (int)(y0 * h / 224); y < y1 * h / 224; ++y)
        for (int x = (int)(x0 * w / 256); x < x1 * w / 256; ++x) {
            double v = light(p, x, y, 8);
            most = fmax(most, v);
            *least = fmin(*least, v);
        }
    return most;
}

/* How much of the wave of every other dot is left along the middles of the
   lines, of twice its mean: 0.64 for dots with nothing done to them (a square
   wave's first term), 0 for a tone. The mask has a wave of its own, left out. Each next line's wave starts `shift` dots on. */
static double every_other(const uint32_t *p, int shift)
{
    double sum = 0, a = 0, b = 0;
    for (int line = 80; line < 144; ++line) {
        int y = (int)((line + 0.5) * h / 224), odd = line & 1;
        for (int x = w / 4; x < w * 3 / 4; ++x) {
            double t = 3.14159265358979 * ((x + 0.5) * 256 / w + odd * shift), v = light(p, x, y, 8);
            sum += v, a += v * cos(t), b += v * sin(t);
        }
    }
    return sqrt(a * a + b * b) / sum;
}

/* A flat card in 8 by 7 parts, each a whole number of dots and lines: they
   differ only if a pattern of the tube beats with the window's pixels. */
static void flat(const uint32_t *p, int c, int channel, int value)
{
    double want = pow(value / 255.0, 2.2), most = 0, least = 9;
    double all = mean(p, 16, 16, 240, 208, channel) / want;
    require(fabs(all - 1.0) < 0.02, names[c], "light kept", all);
    for (int j = 0; j < 8; ++j)
        for (int i = 0; i < 7; ++i) {
            double v = mean(p, 16 + 32 * i, 16 + 24 * j, 48 + 32 * i, 40 + 24 * j, channel) / want;
            most = fmax(most, v);
            least = fmin(least, v);
        }
    require(most - least < 0.012, names[c], "unevenness", most - least);
}

static void measure(const uint32_t *p, int c)
{
    static const int grey_of[] = { 32, 96, 160, 224 };
    double least, most, v;
    if (c <= GREY_224) {
        flat(p, c, 0, grey_of[c]);
        flat(p, c, 8, grey_of[c]);
        flat(p, c, 16, grey_of[c]);
    }
    if (c >= RED && c <= BLUE)
        for (int k = 0; k < 3; ++k) {
            if (k == c - RED)
                flat(p, c, 16 - 8 * k, 0xd0);
            else {
                v = mean(p, 16, 16, 240, 208, 16 - 8 * k);
                require(v < 0.0005, names[c], "light of another gun", v);
            }
        }
    if (c == COLUMNS || c == CHECKS) {
        v = every_other(p, c == CHECKS);
        /* see-through columns are the video stage's trap's work, in a stretched window too */
        require(v < 0.09, names[c], "dither left along a line", v);
        v = mean(p, 64, 64, 192, 160, 8);
        require(v > 0.33 && v < 0.52, names[c], "its light, of white's", v);
        most = mean(p, 64, 64, 128, 160, 8);
        least = mean(p, 128, 64, 192, 160, 8);
        require(fabs(most - least) < 0.012 * v, names[c], "unevenness", fabs(most - least) / v);
    }
    if (c == LINES) {
        most = peak(p, 126, 100, 130, 124, &least);
        v = (most - least) / (most + least);
        /* a set shows lines apart: they need not melt into each other */
        require(v < 0.98, names[c], "dither left between lines", v);
        v = mean(p, 64, 64, 192, 160, 8);
        require(v > 0.40 && v < 0.54, names[c], "its light, of white's", v);
    }
    if (c == STROKE) {
        most = peak(p, 127, 100, 131, 124, &least);
        require(most > 0.70, names[c], "a letter's stroke, of white", most);
        v = mean(p, 132, 100, 133, 124, 8);
        require(v < 0.06, names[c], "two dots beside it", v);
    }
    if (c == BLOCK) {
        v = mean(p, 64, 48, 192, 176, 8) * 128 * 128 / (32 * 32);
        require(fabs(v - 1.0) < 0.05, names[c], "its light, halo and all", v);
        v = mean(p, 120, 104, 136, 120, 8);
        require(v > 0.94, names[c], "white kept", v);
        v = mean(p, 146, 108, 148, 116, 8);
        require(v > 0.001 && v < 0.05, names[c], "halo 3 dots out", v);
        v = mean(p, 152, 108, 156, 116, 8);
        require(v < 0.012, names[c], "halo 10 dots out", v);
        v = mean(p, 184, 104, 192, 120, 8);
        require(v < 0.0002, names[c], "halo 44 dots out", v);
    }
    if (c == DOT) {
        double sum = 0, sx = 0, sy = 0;
        for (int y = 104 * h / 224; y < 121 * h / 224; ++y)
            for (int x = 120 * w / 256; x < 137 * w / 256; ++x) {
                double a = light(p, x, y, 8);
                sum += a, sx += a * (x + 0.5) * 256 / w, sy += a * (y + 0.5) * 224 / h;
            }
        require(fabs(sx / sum - 128.5) < 0.3, names[c], "dot's place across", sx / sum - 128.5);
        require(fabs(sy / sum - 112.5) < 0.3, names[c], "dot's place down", sy / sum - 112.5);
    }
    if (c == SHEET || c == HIRES || c == FINE) {
        v = every_other(p, 0);
        require(v > 0.28, names[c], "strokes left of two columns", v);
        v = mean(p, 64, 64, 192, 160, 8);
        require(v > 0.33 && v < 0.52, names[c], "its light, of white's", v);
    }
    if (c == COLOURS || c == SMALL)
        colours(p, c);
    if (c == SHAPE) {
        require((p[0] & 0xffffff) == 0 && (p[h / 2 * w] & 0xffffff) == (w > h ? 0 : p[h / 2 * w] & 0xffffff), names[c],
                "nothing round the picture", p[0] & 0xffffff);
        v = light(p, w / 2, h / 2, 8);
        require(v > 0.3, names[c], "the picture in the middle", v);
    }
}

static void update(const nshvc_input *in)
{
    int width, height, c = read_so_far / HELD, held = read_so_far % HELD;
    const uint32_t *p;
    (void)in;
    if (drawn == read_so_far)
        return;
    p = nshvc_picture_read(&width, &height);
    if (!p || width < 256 || height < 224)
        require(0, names[c], "no picture", 0);
    if (!previous)
        previous = malloc((size_t)width * (size_t)height * 4);
    w = width;
    h = height;
    /* the fall of red is read as green takes its place, and green's as blue does */
    if (c == GREEN) {
        double left = mean(p, 64, 64, 192, 160, 16) / pow(0xd0 / 255.0, 2.2);
        if (held == 0)
            require(left > 0.004 && left < 0.08, "red", "glow left one picture on", left);
        if (held == 1)
            require(left < 0.004, "red", "glow left two pictures on", left);
    }
    if (c == BLUE && held == 0) {
        double left = mean(p, 64, 64, 192, 160, 8) / pow(0xd0 / 255.0, 2.2);
        require(left > 0.002 && left < 0.08, "green", "glow left one picture on", left);
    }
    if (c == DARK && held == HELD - 1) {
        int lit = 0;
        for (int i = 0; i < w * h; ++i)
            lit += (p[i] & 0xffffff) != 0;
        require(!lit, names[c], "pixels not black", lit);
    }
    if (c == FIELDS && held >= HELD - 2) {
        double v = mean(p, 16, 16, 240, 208, 8), want = pow(132 / 255.0, 2.2);
        require(fabs(v / want - 1.0) < 0.07, names[c], "light of an interlaced screen", v / want);
        if (held == HELD - 1)
            require(fabs(v / field_light - 1.0) < 0.01, names[c], "one picture to the next", v / field_light);
        field_light = v;
    }
    if (c != FIELDS && held == HELD - 1) {
        require(!memcmp(previous, p, (size_t)w * (size_t)h * 4), names[c], "a held picture is steady", 0);
        measure(p, c);
    }
    memcpy(previous, p, (size_t)w * (size_t)h * 4);
    ++read_so_far;
}

static void shutdown(void)
{
    update(NULL);
    require(read_so_far == HELD * CARDS, "all", "run with --updates 126", read_so_far);
    free(previous);
    printf("crt_look: %dx%d ok\n", w, h);
}

int main(int argc, char **argv)
{
    nshvc_game game = { .id = "crt-look", .update_hz = 60, .init = init, .update = update, .draw = draw, .shutdown = shutdown };
    steady(1);
    return nshvc_run(&game, argc, argv);
}
