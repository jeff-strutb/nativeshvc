/* shades_smooth.c: nshvc_shades_smooth, without the display filter: shading that goes down the picture in steps of the console's
 * 32, drawn smooth at the window's own pixels. Headless, at four rows to a line:
 *
 *   RR_SIZE=1024x896 shades_smooth --headless --updates 4
 *
 * The backdrop has the fixed colour added or taken away: a step each ten lines at the left; right of column 128 two boxes, a
 * step each two lines in one and each four in the other, from 7 steps lighter to 7 darker. Scenarios: 0 not asked for, every row
 * is the game's own step; 1 asked for with single steps, 2 with four: no row more than half a step from the game's or more than
 * three of the display's levels from the row above (two eighths of a step, and one more where 32 steps become 256 levels), also
 * where the shade goes from added to taken away, and the edges sharp.
 *
 * Prints FAIL and exits 1 on any difference. */
#include <stdio.h>
#include <stdlib.h>

#include "nshvc/nshvc.h"

#define W 256
#define H 224
#define ZOOM 4
#define SPLIT 128
#define SCENARIOS 3
#define BACK 16

enum { BOX_1 = 20, BOX_2 = 50, BOX_END = 110 };     /* 15 runs of 2 lines, 15 of 4 */

static int failed, pics;

#define CHECK(c, ...) do { if (!(c)) { failed = 1; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static int side(int l) { return 11 - l / 10; }
static int middle(int l)
{
    return l >= BOX_1 && l < BOX_2 ? 7 - (l - BOX_1) / 2 : l >= BOX_2 && l < BOX_END ? 7 - (l - BOX_2) / 4 : side(l);
}

static void init(void)
{
    uint16_t c = BACK | BACK << 5 | BACK << 10;
    nshvc_palette_write(0, 1, &c);
}

static void draw(float between)
{
    static const uint8_t most[SCENARIOS] = { 0, 1, 4 };
    nshvc_screen s = { .width = W, .height = H, .aspect = NSHVC_ASPECT_FILL, .brightness = 15 };
    nshvc_blend b = { .use_fixed = 1, .layers = 1 << 5 };

    (void)between;
    nshvc_shades_smooth(most[pics % SCENARIOS]);
    nshvc_screen_set(&s);
    nshvc_mode_set(1, 0, 0);
    nshvc_blend_set(&b);
    for (int l = 0; l < H; l++)
        for (int right = 0; right < 2; right++) {
            int v = right ? middle(l) : side(l);
            nshvc_line_from((uint32_t)l, right * SPLIT, NSHVC_LINE_FIXED, abs(v) * 0x421);
            nshvc_line_from((uint32_t)l, right * SPLIT, NSHVC_LINE_SUBTRACT, v < 0);
        }
    pics++;
}

static void check(int sc, const uint32_t *p, int w, int h)
{
    const double step = 255.0 / 31;

    if (!p || w != W * ZOOM || h != H * ZOOM) {
        CHECK(0, "scenario %d: a picture of %d x %d: run with RR_SIZE=%dx%d", sc, w, h, W * ZOOM, H * ZOOM);
        return;
    }
    for (int right = 0; right < 2; right++)
        for (int y = 0, before = 0; y < h; y++) {
            int l = y / ZOOM, steps = right ? middle(l) : side(l), c = BACK + steps;
            int got = (int)(p[y * w + w * (right ? 6 : 2) / 8] >> 8 & 255), apart = abs(got - before);
            int was = l ? abs(steps - (right ? middle(l - 1) : side(l - 1))) : 0;

            before = got;
            if (sc == 0) {
                CHECK(got == (c << 3 | c >> 2), "scenario 0, row %d: %d, not %d", y, got, c << 3 | c >> 2);
                continue;
            }
            /* two steps apart at the first box's upper edge: one shade to the third scenario */
            if (!right || l < BOX_1 - 5 || l > BOX_1 + 1)
                CHECK(abs(got - (int)(c * step + 0.5)) <= step / 2 + 1.5, "scenario %d, row %d: %d, the game's %d", sc, y, got, c << 3 | c >> 2);
            if (y == 0)
                continue;
            if (y % ZOOM == 0 && was > (sc == 1 ? 1 : 4))
                CHECK(apart > (was - 1) * step - 2, "scenario %d, row %d: an edge of %d levels", sc, y, apart);
            else
                CHECK(apart <= 3, "scenario %d, row %d: %d levels from the row above", sc, y, apart);
        }
}

static void update(const nshvc_input *in)
{
    (void)in;
    if (pics) {
        int w = 0, h = 0;
        const uint32_t *p = nshvc_picture_read(&w, &h);
        check(pics - 1, p, w, h);
        if (pics == SCENARIOS) {
            printf("shades_smooth: %s\n", failed ? "FAILED" : "ok");
            fflush(stdout);
            exit(failed);
        }
    }
}

int main(int argc, char **argv)
{
    nshvc_game g = { .id = "shades-smooth", .update_hz = 60, .init = init, .update = update, .draw = draw };
    return nshvc_run(&g, argc, argv);
}
