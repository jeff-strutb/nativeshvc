/* to_image.c: draw lists drawn into images (API 6.16, nshvc_draw_list_to_image), checked without a reference emulator.
 *
 *   tools/nshvc-shaders tests/scenes/shaders OUT RENDER      (builds pixel and texel for every backend)
 *   PORT_RESDIR=OUT to_image --headless --updates 11         (the screen's size: a pixel for a pixel)
 *
 * Prints FAIL and exits 1 on any difference. Two images of 64 x 64, X and Y, are drawn into, and each picture shows them
 * through a list of its own (`show`, 256 x 256 on a screen of 256 x 256, aspect 1) with the texel shader
 * (tests/scenes/shaders/texel.shade), which gives a texel's colour as it is, alpha 1: X's colour at (0, 0), its alpha as grey
 * at (128, 0), Y's colour at (0, 128), its alpha at (128, 128), each a texel to a pixel. So the picture read back holds every
 * texel's four channels exactly, whatever the screens' samples (the shown pixels are covered whole). One picture each:
 *
 *   0 a list of 64 x 64 at 8 samples, an opaque quad (8, 8) to (56, 40) of 0xFF3366CC, into X. The quad's edges lie on
 *     texel edges, so every texel is covered wholly or not at all: X is 0x3366CC, alpha 255, on [8, 56) x [8, 40), and
 *     0x000000, alpha 0, elsewhere (the image is replaced, what the list does not cover cleared).
 *   1 the list's pixels cover the image: a list of 32 x 32, the quad (4, 4) to (28, 20) of 0xFF10E080, into X: X is that
 *     colour on [8, 56) x [8, 40). A list of 32 x 16 drawn whole with the pixel shader (the list's own place of the pixel:
 *     red floor(x), green floor(y)) into Y: texel (x, y) has its centre at list (x + 0.5) / 2, (y + 0.5) / 4, so Y is
 *     (x >> 1, y >> 2, 255), alpha 255, everywhere.
 *   2 a list drawn after another reads the image it drew: picture 0's list into X again, then a list of 64 x 64 that draws X
 *     (nshvc_draw_image, no shader) over (8, 4) to (72, 68), into Y: Y is X moved 8 right and 4 down, 0x3366CC on
 *     [16, 64) x [12, 44); X's see-through texels draw nothing.
 *   3 depth, over z's whole range: quad A (8, 8) to (40, 40) red at z 0.2, then quad B (24, 24) to (56, 56) green at z 0.6.
 *     NEAR_0 into X: A is nearer, so [24, 40) x [24, 40) is red; NEAR_1 into Y: B is nearer, that square green.
 *   4 a share of a texel: the quad (8, 8) to (56, 56) of 0x80C86428 (alpha 128 / 255, which covers int(0.502 n + 0.5) = n / 2
 *     of a texel's n samples, for n of 2, 4, 8 or 16) at 8 samples into X: alpha half, 127 or 128 (the resolve's 0.5 of
 *     255, rounded either way), and the colour straight, (200, 100, 40), to within 2 (the resolve keeps the half colour,
 *     100, 50, 20, in 8 bits, and the copy divides it by the alpha it kept: 100 / (127 or 128) * 255 = 200.8 or 199.2). The
 *     same at 1 sample into Y: int(0.502 + 0.5) = 1 sample, the whole texel: (200, 100, 40), alpha 255, exactly.
 *   5 in order, in one picture: picture 0's list into X; a list drawing X 8 to the right into Y; a list drawing Y 8 down into
 *     X. X is then 0x3366CC on [16, 64) x [16, 48), Y on [16, 64) x [8, 40). (A picture read back after this one does not
 *     draw the images again: what is read is what the picture showed.)
 *   6 no list into an image: X and Y keep what picture 5 drew.
 *   7 a list reads the image it is drawn into: it reads what the image held before. X drawn 8 to the left, into X: X is
 *     0x3366CC on [8, 56) x [16, 48); Y as before.
 *   8 an indexed image through the palette as the picture's first row starts: an 8 x 8 image of entry 5 but texel (0, 0), 0,
 *     drawn over (0, 0) to (64, 64), into X; entry 5 is 15-bit (31, 0, 16), and a line change makes it green from line 100
 *     on, which the list into X does not read. X is (255, 0, 132), alpha 255, but [0, 8) x [0, 8): 0, alpha 0. Y as before.
 *   9 a mesh (nshvc_draw_mesh): a quad at Z 1 with f 1 and the centre at the corner, so a view unit is a list pixel, model
 *     (8, 8) to (56, 40), of 0xFF2050F0, into X: X is that colour on [8, 56) x [8, 40). Y as before.
 *  10 the samples a list asks for kept: picture 0's list at 1 sample into X, as 0 (its edges on texel edges). */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "nshvc/nshvc.h"

#define SCREEN 256
#define SIDE 64
#define SCENARIOS 11
static int failed;
#define CHECK(c, ...) do { if (!(c)) { failed = 1; printf("FAIL %d: ", __LINE__); printf(__VA_ARGS__); printf("\n"); } } while (0)

static nshvc_draw_list show, a, b, c;
static nshvc_shader texel, pixel;
static nshvc_image X, Y, Q;
static nshvc_mesh quad;
static int pics, checked;

static void init(void)
{
    nshvc_mesh_vertex m[6];
    uint8_t q[64];
    int k;
    show = nshvc_draw_list_create();
    a = nshvc_draw_list_create();
    b = nshvc_draw_list_create();
    c = nshvc_draw_list_create();
    texel = nshvc_shader_load("texel");
    pixel = nshvc_shader_load("pixel");
    CHECK(texel.id && pixel.id, "the shaders are not loaded (PORT_RESDIR/shaders/texel.<backend>, pixel.<backend>)");
    X = nshvc_image_create(SIDE, SIDE, NSHVC_IMAGE_RGBA);
    Y = nshvc_image_create(SIDE, SIDE, NSHVC_IMAGE_RGBA);
    Q = nshvc_image_create(8, 8, NSHVC_IMAGE_INDEXED);
    for (k = 0; k < 64; k++)
        q[k] = k ? 5 : 0;
    nshvc_image_write(Q, q);
    quad = nshvc_mesh_create(6);
    memset(m, 0, sizeof m);
    for (k = 0; k < 6; k++)
        m[k].colour = 0xFF2050F0u;
    m[0].x = 8;  m[0].y = 8;  m[1].x = 56; m[1].y = 8;  m[2].x = 8;  m[2].y = 40;
    m[3].x = 56; m[3].y = 8;  m[4].x = 56; m[4].y = 40; m[5].x = 8;  m[5].y = 40;
    nshvc_mesh_write(quad, m, 6);
}

static void quad_of(nshvc_draw_list d, float x0, float y0, float x1, float y1, float z, uint32_t colour, const nshvc_material *m)
{
    nshvc_vertex v[6];
    int k;
    memset(v, 0, sizeof v);
    for (k = 0; k < 6; k++) {
        v[k].colour = colour;
        v[k].z = z;
    }
    v[0].x = x0; v[0].y = y0; v[1].x = x1; v[1].y = y0; v[2].x = x0; v[2].y = y1;
    v[3].x = x1; v[3].y = y0; v[4].x = x1; v[4].y = y1; v[5].x = x0; v[5].y = y1;
    nshvc_draw_tris(d, v, 6, m);
}

/* a list of w x h at `samples`, cleared, its order NEAR_0 */
static void fresh(nshvc_draw_list d, uint32_t w, uint32_t h, uint32_t samples)
{
    nshvc_draw_list_clear(d, w, h);
    nshvc_draw_samples(d, samples);
    nshvc_draw_depth_order(d, NSHVC_DEPTH_NEAR_0);
}

/* list d draws image i (no shader) over the rectangle, into image to */
static void copy_into(nshvc_draw_list d, nshvc_image i, float x0, float y0, nshvc_image to)
{
    nshvc_rect r = { x0, y0, x0 + SIDE, y0 + SIDE };
    fresh(d, SIDE, SIDE, 8);
    nshvc_draw_image(d, i, &r, NULL);
    nshvc_draw_list_to_image(d, to);
}

/* picture 0's list into X */
static void base_into_x(uint32_t samples)
{
    fresh(a, SIDE, SIDE, samples);
    quad_of(a, 8, 8, 56, 40, 0.0f, 0xFF3366CCu, NULL);
    nshvc_draw_list_to_image(a, X);
}

static void draw(float between)
{
    nshvc_material m;
    nshvc_layer l;
    nshvc_screen s;
    int sc = pics++, k;
    (void)between;
    if (sc >= SCENARIOS)
        return;
    memset(&m, 0, sizeof m);
    switch (sc) {
    case 0:
        base_into_x(8);
        break;
    case 1:
        fresh(a, 32, 32, 8);
        quad_of(a, 4, 4, 28, 20, 0.0f, 0xFF10E080u, NULL);
        nshvc_draw_list_to_image(a, X);
        fresh(b, 32, 16, 8);
        m.shader = pixel;
        quad_of(b, 0, 0, 32, 16, 0.0f, 0xFFFFFFFFu, &m);
        nshvc_draw_list_to_image(b, Y);
        break;
    case 2:
        base_into_x(8);
        copy_into(b, X, 8, 4, Y);
        break;
    case 3:
        fresh(a, SIDE, SIDE, 8);
        quad_of(a, 8, 8, 40, 40, 0.2f, 0xFFFF0000u, NULL);
        quad_of(a, 24, 24, 56, 56, 0.6f, 0xFF00FF00u, NULL);
        nshvc_draw_list_to_image(a, X);
        fresh(b, SIDE, SIDE, 8);
        nshvc_draw_depth_order(b, NSHVC_DEPTH_NEAR_1);
        quad_of(b, 8, 8, 40, 40, 0.2f, 0xFFFF0000u, NULL);
        quad_of(b, 24, 24, 56, 56, 0.6f, 0xFF00FF00u, NULL);
        nshvc_draw_list_to_image(b, Y);
        break;
    case 4:
        fresh(a, SIDE, SIDE, 8);
        quad_of(a, 8, 8, 56, 56, 0.0f, 0x80C86428u, NULL);
        nshvc_draw_list_to_image(a, X);
        fresh(b, SIDE, SIDE, 1);
        quad_of(b, 8, 8, 56, 56, 0.0f, 0x80C86428u, NULL);
        nshvc_draw_list_to_image(b, Y);
        break;
    case 5:
        base_into_x(8);
        copy_into(b, X, 8, 0, Y);
        copy_into(c, Y, 0, 8, X);
        break;
    case 6:
        break;
    case 7:
        copy_into(a, X, -8, 0, X);
        break;
    case 8: {
        uint16_t e = 31 | 16 << 10;
        nshvc_rect r = { 0, 0, SIDE, SIDE };
        nshvc_palette_write(5, 1, &e);
        nshvc_line(100, (nshvc_line_field)(NSHVC_LINE_PALETTE + 5), 0x03E0);
        fresh(a, SIDE, SIDE, 8);
        nshvc_draw_image(a, Q, &r, NULL);
        nshvc_draw_list_to_image(a, X);
        break;
    }
    case 9: {
        nshvc_view view;
        nshvc_instance inst = { 0, 0, 1, 1 };
        memset(&view, 0, sizeof view);
        view.rot[0] = view.rot[4] = view.rot[8] = 1.0f;
        view.f = 1.0f; view.near = 0.5f; view.depth_a = 1.0f; view.depth_b = 0.5f; view.depth_max = 0.99f;
        fresh(a, SIDE, SIDE, 8);
        nshvc_draw_mesh(a, quad, &view, &inst, 1, NULL);
        nshvc_draw_list_to_image(a, X);
        break;
    }
    case 10:
        base_into_x(1);
        break;
    }
    /* the images shown, a texel to a pixel: colour, and alpha as grey */
    nshvc_draw_list_clear(show, SCREEN, SCREEN);
    memset(&m, 0, sizeof m);
    m.shader = texel;
    for (k = 0; k < 4; k++) {
        nshvc_rect r;
        r.x0 = (float)(k & 1) * 128.0f;
        r.y0 = (float)(k >> 1) * 128.0f;
        r.x1 = r.x0 + SIDE;
        r.y1 = r.y0 + SIDE;
        m.inputs[0] = (float)(k & 1);
        nshvc_draw_image(show, k >> 1 ? Y : X, &r, &m);
    }
    memset(&l, 0, sizeof l);
    l.enabled_main = 1;
    l.draw_list = show;
    nshvc_mode_set(1, 0, 0);
    nshvc_layer_set(0, &l);
    memset(&s, 0, sizeof s);
    s.brightness = 15;
    s.width = s.height = SCREEN;
    s.aspect = 1.0f;
    nshvc_screen_set(&s);
}

/* what texel (x, y) of image `im` (0 X, 1 Y) is after scenario sc: colour, alpha, and the tolerance of each */
typedef struct { uint32_t rgb; int a, tol_rgb, tol_a; } Texel;
static int in(int x, int y, int x0, int y0, int x1, int y1) { return x >= x0 && x < x1 && y >= y0 && y < y1; }
static Texel solid(uint32_t rgb) { Texel t = { rgb, 255, 0, 0 }; return t; }
static const Texel NONE = { 0, 0, 0, 0 };

static Texel expect(int sc, int im, int x, int y)
{
    switch (sc) {
    case 0:
        return im ? NONE /* never drawn: a new image reads 0 */ : in(x, y, 8, 8, 56, 40) ? solid(0x3366CCu) : NONE;
    case 10:
        if (im)
            return in(x, y, 16, 8, 64, 40) ? solid(0x3366CCu) : NONE;     /* as picture 5 drew it */
        return in(x, y, 8, 8, 56, 40) ? solid(0x3366CCu) : NONE;
    case 1:
        if (!im)
            return in(x, y, 8, 8, 56, 40) ? solid(0x10E080u) : NONE;
        return solid((uint32_t)(x >> 1) << 16 | (uint32_t)(y >> 2) << 8 | 255u);
    case 2:
        if (!im)
            return in(x, y, 8, 8, 56, 40) ? solid(0x3366CCu) : NONE;
        return in(x, y, 16, 12, 64, 44) ? solid(0x3366CCu) : NONE;
    case 3:
        if (in(x, y, 24, 24, 40, 40))
            return solid(im ? 0x00FF00u : 0xFF0000u);
        return in(x, y, 8, 8, 40, 40) ? solid(0xFF0000u) : in(x, y, 24, 24, 56, 56) ? solid(0x00FF00u) : NONE;
    case 4:
        if (!in(x, y, 8, 8, 56, 56))
            return NONE;
        if (im)
            return solid(0xC86428u);
        {
            Texel t = { 0xC86428u, 128, 2, 1 };
            return t;
        }
    case 5: case 6: case 7: case 8: case 9:
        if (im)
            return in(x, y, 16, 8, 64, 40) ? solid(0x3366CCu) : NONE;
        if (sc == 7)
            return in(x, y, 8, 16, 56, 48) ? solid(0x3366CCu) : NONE;
        if (sc == 8)
            return in(x, y, 0, 0, 8, 8) ? NONE : solid(0xFF0084u);
        if (sc == 9)
            return in(x, y, 8, 8, 56, 40) ? solid(0x2050F0u) : NONE;
        return in(x, y, 16, 16, 64, 48) ? solid(0x3366CCu) : NONE;
    }
    return NONE;
}

static int near(int a, int b, int tol) { return a - b <= tol && b - a <= tol; }

static void check(int sc, const uint32_t *p, int w, int h)
{
    int im, x, y, bad = 0;
    if (!p || w != SCREEN || h != SCREEN) {
        CHECK(0, "scenario %d: no picture of %d x %d (%d x %d): run headless with no RR_SIZE", sc, SCREEN, SCREEN, w, h);
        return;
    }
    for (im = 0; im < 2; im++)
        for (y = 0; y < SIDE; y++)
            for (x = 0; x < SIDE; x++) {
                Texel e = expect(sc, im, x, y);
                uint32_t rgb = p[(im * 128 + y) * SCREEN + x] & 0xFFFFFFu, grey = p[(im * 128 + y) * SCREEN + 128 + x] & 0xFFFFFFu;
                int ga = (int)(grey & 255u), ok;
                ok = near((int)(rgb >> 16 & 255u), (int)(e.rgb >> 16 & 255u), e.tol_rgb) && near((int)(rgb >> 8 & 255u), (int)(e.rgb >> 8 & 255u), e.tol_rgb) &&
                     near((int)(rgb & 255u), (int)(e.rgb & 255u), e.tol_rgb) && near(ga, e.a, e.tol_a) &&
                     grey >> 16 == (grey & 255u) && (grey >> 8 & 255u) == (grey & 255u);
                if (!ok && bad++ < 4)
                    CHECK(0, "scenario %d: image %c texel (%d, %d): colour %06x alpha %d (grey %06x), expected %06x alpha %d", sc, im ? 'Y' : 'X', x, y,
                          rgb, ga, grey, e.rgb, e.a);
            }
    CHECK(bad == 0, "scenario %d: %d texels differ", sc, bad);
}

static void update(const nshvc_input *in_)
{
    (void)in_;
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
    printf(failed ? "to_image: FAILED\n" : "to_image: ok\n");
    fflush(stdout);
    if (failed)
        exit(1);
}

int main(int argc, char **argv)
{
    static nshvc_game g;
    g.id = "to-image";
    g.update_hz = 60;
    g.init = init;
    g.update = update;
    g.draw = draw;
    g.shutdown = shutdown;
    return nshvc_run(&g, argc, argv);
}
