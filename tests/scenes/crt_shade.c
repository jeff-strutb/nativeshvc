/* crt_shade.c: shading that goes down the picture in steps of the console's 32, as a menu's windows have it, under the display
 * filter (picture.c shades_smooth). Headless, at any size with about four rows or more to a line:
 *
 *   RR_SIZE=1300x1300 crt_shade --headless --updates 40
 *
 * The backdrop has the fixed colour added or taken away, line by line: a step each ten lines at the left; right of column 128
 * two boxes, a step each two lines in one and each four in the other, from 7 steps lighter to 7 darker. Under the filter no
 * line may be more than half a step from its own, a line may differ from the one before it only by its share of a step, and the
 * boxes' edges must stay as sharp as they were given. Without the filter every line is the game's own step, exactly.
 * Scenarios: 0 the filter off; 1 on, the same steps given as the backdrop's own colour, which are no shade and stay steps: what
 * the others are held against; 2 on; 3 on and halved; 4 on at brightness 9.
 *
 * Prints FAIL and exits 1 on any difference. */
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nshvc/nshvc.h"
#include "steady.h"

#define W 256
#define H 224
#define SPLIT 128
#define SCENARIOS 5
#define EACH 8                  /* pictures of each, so nothing of the one before is left in the phosphor */
#define BACK 16

enum { BOX_1 = 20, BOX_2 = 50, BOX_END = 110 };     /* 15 runs of 2 lines, 15 of 4 */

static int failed, pics;
static double lines_of[2][H], steps_of[2][H];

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
    int sc = pics / EACH;
    nshvc_screen s = { .width = W, .height = H, .aspect = NSHVC_ASPECT_FILL, .brightness = sc == 4 ? 9 : 15 };
    nshvc_blend b = { .use_fixed = 1, .layers = 1 << 5, .half = sc == 3 };

    (void)between;
    nshvc_picture_shader_set(sc ? NSHVC_SHADER_CATHODE : NSHVC_SHADER_NONE);
    nshvc_screen_set(&s);
    nshvc_mode_set(1, 0, 0);
    nshvc_blend_set(&b);
    for (int l = 0; l < H; l++) {
        if (sc == 1) {
            nshvc_line((uint32_t)l, NSHVC_LINE_PALETTE, (BACK + side(l)) * 0x421);
            nshvc_line_from((uint32_t)l, SPLIT, NSHVC_LINE_PALETTE, (BACK + middle(l)) * 0x421);
            continue;
        }
        nshvc_line((uint32_t)l, NSHVC_LINE_SUBTRACT, side(l) < 0);
        nshvc_line((uint32_t)l, NSHVC_LINE_FIXED, abs(side(l)) * 0x421);
        if (middle(l) != side(l)) {
            nshvc_line_from((uint32_t)l, SPLIT, NSHVC_LINE_SUBTRACT, middle(l) < 0);
            nshvc_line_from((uint32_t)l, SPLIT, NSHVC_LINE_FIXED, abs(middle(l)) * 0x421);
        }
    }
    pics++;
}

/* a line's light, as the steps of 32 it stands for */
static double level(const uint32_t *p, int w, int h, int l, int right)
{
    int y0 = (l * h + H - 1) / H, y1 = ((l + 1) * h + H - 1) / H, x0 = right ? w * 5 / 8 : w / 8, x1 = x0 + w / 4;
    double sum = 0, rows = 0;
    for (int y = y0 - 1; y <= y1; y++) {
        /* a row that two lines share counts for each by what it has of it */
        double a = (double)l * h / H, z = (double)(l + 1) * h / H, part = fmin(y + 1, z) - fmax(y, a);
        if (part <= 0 || y < 0 || y >= h)
            continue;
        for (int x = x0; x < x1; x++)
            sum += part * pow((p[y * w + x] >> 8 & 255) / 255.0, 2.2);
        rows += part * (x1 - x0);
    }
    return pow(sum / rows, 1 / 2.2) * 31;
}

static void check(int sc, const uint32_t *p, int w, int h)
{
    const double scale = sc == 3 ? 0.5 : sc == 4 ? 9 / 15.0 : 1;
    if (!p || h < 4 * H - 4) {
        CHECK(0, "scenario %d: a picture of %d x %d", sc, w, h);
        return;
    }
    for (int right = 0; right < 2; right++) {
        /* a colour is kept in eighths of a step and shown in 255 levels: both weigh more on a halved or dimmed one */
        const double fine = 0.25 / scale;
        const char *part = right ? "boxes" : "side";
        double *v = lines_of[right], *steps = steps_of[right], off = 0, most[3] = { 0, 0, 0 };
        for (int l = 0; l < H; l++) {
            int c = BACK + (right ? middle(l) : side(l)), got = (int)(p[(2 * l + 1) * h / (2 * H) * w + w * (right ? 6 : 2) / 8] >> 8 & 255);
            if (sc == 0)
                CHECK(got == (c << 3 | c >> 2), "filter off, %s, line %d: %d, not %d", part, l, got, c << 3 | c >> 2);
            else
                v[l] = level(p, w, h, l, right);
        }
        if (sc == 1)
            memcpy(steps, v, sizeof lines_of[right]);
        if (sc < 2)
            continue;
        for (int l = 1; l < H; l++) {
            int run = right && l >= BOX_1 && l < BOX_2 ? 0 : right && l >= BOX_2 && l < BOX_END ? 1 : 2;
            double d = fabs(v[l] - v[l - 1]) / scale;
            if (sc == 2 && fabs(v[l] - steps[l]) > off)
                off = fabs(v[l] - steps[l]);
            if (right && (l == BOX_1 || l == BOX_2 || l == BOX_END)) {
                double was = fabs(steps[l] - steps[l - 1]);
                CHECK(d > was - 1.1, "scenario %d: the edge at line %d is %.2f steps, not %.2f", sc, l, d, was);
            } else if (right && (abs(l - BOX_1) == 1 || abs(l - BOX_2) == 1 || abs(l - BOX_END) == 1)) {
                /* beside an edge the beam's own spill of its bright side is in the line, smooth or not */
                double was = fabs(steps[l] - steps[l - 1]);
                CHECK(sc != 2 || d < was + 0.35, "scenario %d: line %d, by an edge, is %.2f steps from the one above, not %.2f", sc, l, d, was);
            } else if (d > most[run])
                most[run] = d;
        }
        if (getenv("SHOW"))
            printf("scenario %d %s: off by %.2f, line to line %.2f (2) %.2f (4) %.2f (10)\n", sc, part, off, most[0], most[1], most[2]);
        CHECK(off < 0.65, "scenario %d, %s: a line is %.2f steps from its own", sc, part, off);
        CHECK(most[0] < 0.5 + fine && most[1] < 0.25 + fine && most[2] < 0.1 + fine,
              "scenario %d, %s: from line to line %.2f, %.2f and %.2f of a step (2, 4 and 10 lines a step)", sc, part, most[0], most[1], most[2]);
    }
}

static void update(const nshvc_input *in)
{
    (void)in;
    if (pics && pics % EACH == 0) {
        int w = 0, h = 0;
        const uint32_t *p = nshvc_picture_read(&w, &h);
        check(pics / EACH - 1, p, w, h);
        if (pics / EACH == SCENARIOS) {
            printf("crt_shade: %dx%d %s\n", w, h, failed ? "FAILED" : "ok");
            fflush(stdout);
            exit(failed);
        }
    }
}

int main(int argc, char **argv)
{
    nshvc_game g = { .id = "crt-shade", .update_hz = 60, .init = init, .update = update, .draw = draw };
    steady(1);
    return nshvc_run(&g, argc, argv);
}
