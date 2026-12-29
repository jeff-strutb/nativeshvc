/* fixed_fade.c: the fixed colour as a fade down the picture (nshvc_fixed_fade, 6.38). Headless, the screen 256 x 224 with four
 * window pixels to a screen pixel each way:
 *
 *   RR_SIZE=1024x896 fixed_fade --headless --updates 6
 *
 * The backdrop takes part in the colour maths. Lines 40 to 167 fade, each channel along a slope of its own; the lines above and
 * below keep the plain fixed colour. Every window row must have the backdrop with the fade's own value there: between the
 * middles of two lines the value between theirs, above the first middle and below the last that of the first and the last,
 * to within two of the 255 levels (the maths rounds to eighths of a step, and a step is 8 levels). Scenarios: 0 taken away,
 * 1 added, 2 added and halved, 3 the sub screen's where it is empty (a sprite is on it elsewhere; not halved), 4 taken away
 * at brightness 9, 5 no fade, which must be the plain colour everywhere.
 *
 * Prints FAIL and exits 1 on any difference. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nshvc/nshvc.h"

#define W 256
#define H 224
#define ZOOM 4
#define SCENARIOS 6
#define FIRST 40
#define COUNT 128

static nshvc_tiles tiles;
static int failed, pics, checked;
static const int BACK[3] = { 20, 14, 9 };               /* the backdrop's channels, 5 bits */
static const int PLAIN[3] = { 3, 2, 1 };                /* the plain fixed colour's */

#define CHECK(c, ...) do { if (!(c)) { failed = 1; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

/* a channel's fade on a line of it, in 32nds of a step */
static int fade_at(int channel, int line)
{
    return channel == 0 ? line * 3 : channel == 1 ? 400 - line * 3 : 100 + line;
}

static uint16_t bgr(const int *c) { return (uint16_t)(c[0] | c[1] << 5 | c[2] << 10); }

static void init(void)
{
    static uint8_t t[64];
    uint16_t c = bgr(BACK);

    memset(t, 1, sizeof t);
    tiles = nshvc_tiles_create(4, 1, 1);
    nshvc_tiles_write(tiles, 0, t, 1, NSHVC_TILES_PACKED);
    nshvc_palette_write(0, 1, &c);
}

static void draw(float between)
{
    nshvc_screen scr;
    nshvc_blend b;
    nshvc_sprite s;
    uint32_t fade[COUNT];
    int sc = pics;

    (void)between;
    memset(&scr, 0, sizeof scr);
    scr.width = W;
    scr.height = H;
    scr.aspect = (float)W / (float)H;
    scr.brightness = sc == 4 ? 9 : 15;
    nshvc_screen_set(&scr);
    nshvc_mode_set(1, 0, 0);
    memset(&b, 0, sizeof b);
    b.subtract = sc == 0 || sc == 4 || sc == 5;
    b.half = sc == 2 || sc == 3;
    b.use_fixed = sc != 3;
    b.layers = 1 << 5;
    b.fixed_bgr15 = bgr(PLAIN);
    nshvc_blend_set(&b);
    memset(&s, 0, sizeof s);
    s.width = s.height = 1;
    s.tiles = tiles;
    nshvc_sprites_show(0, sc == 3);
    nshvc_sprites_set(&s, 1, 0);
    for (int i = 0; i < COUNT; i++)
        fade[i] = NSHVC_FADE(fade_at(0, i), fade_at(1, i), fade_at(2, i));
    if (sc != 5)
        nshvc_fixed_fade(FIRST, COUNT, fade);
    pics++;
}

/* the level, 0 to 255, that window row `y` should have in a channel */
static double want(int sc, int channel, int y)
{
    double line = (y + 0.5) / ZOOM, z = BACK[channel] * 8.0, f = PLAIN[channel] * 8.0;

    if (sc != 5 && line >= FIRST && line < FIRST + COUNT) {
        double at = line - FIRST - 0.5;
        int a;

        at = at < 0 ? 0 : at > COUNT - 1 ? COUNT - 1 : at;
        a = at >= COUNT - 1 ? COUNT - 2 : (int)at;
        f = (fade_at(channel, a) + (fade_at(channel, a + 1) - fade_at(channel, a)) * (at - a)) / 4.0;
    }
    z = sc == 0 || sc == 4 || sc == 5 ? z - f : z + f;
    if (sc == 2)
        z /= 2;
    z = z < 0 ? 0 : z > 248 ? 248 : z;
    if (sc == 4)
        z = z * 9 / 15;
    return z * 255 / 248;
}

static void check(int sc, const uint32_t *p, int w, int h)
{
    if (!p || w != W * ZOOM || h != H * ZOOM) {
        CHECK(0, "scenario %d: a picture of %d x %d: run with RR_SIZE=%dx%d", sc, w, h, W * ZOOM, H * ZOOM);
        return;
    }
    for (int y = 0; y < h; y++) {
        uint32_t c = p[y * w + w / 2];
        int line = y / ZOOM;
        for (int k = 0; k < 3; k++) {
            int got = (int)(c >> (16 - 8 * k)) & 255;
            double off = got - want(sc, k, y), most = line >= FIRST && line < FIRST + COUNT && sc != 5 ? 2.0 : 8.5;

            CHECK(off <= most && off >= -most, "scenario %d row %d channel %d: %d, want %.1f", sc, y, k, got, want(sc, k, y));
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
    printf(failed ? "fixed_fade: FAILED\n" : "fixed_fade: ok\n");
    fflush(stdout);
    if (failed)
        exit(1);
}

int main(int argc, char **argv)
{
    static nshvc_game g;

    g.id = "fixed-fade";
    g.update_hz = 60;
    g.init = init;
    g.update = update;
    g.draw = draw;
    g.shutdown = shutdown;
    return nshvc_run(&g, argc, argv);
}
