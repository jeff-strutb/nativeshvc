/* crt_scan.c: the television's beam crossing the screen over several refreshes (cathode.c, screen.frag), checked as a
   display would add it up. Each picture read is one refresh. Over a whole crossing every pixel gives the light the steady
   picture has; at any moment a lit pixel has the steady one's hue; and no point is lit for longer than its own light asks.
   Then the picture goes black: while the beam is still on its way down, what it has not reached is lit as it was.
     RR_SCAN=4 RR_SIZE=1371x893 crt_scan --headless --updates 40        (RR_HDR=2.2: a display that goes brighter) */
#include "nshvc/nshvc.h"
#include "steady.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 256, H = 224, STEADY = 6, SETTLE = 2 };
static uint32_t art[W * H];
static nshvc_image image;
static nshvc_draw_list list;
static int drawn, over, width, height;
static uint32_t *begun;                 /* the first refresh of that crossing */
static float *whole, *sum;              /* the steady picture's light, and the crossing's so far */
static unsigned char *lit;              /* how many of its refreshes lit a pixel */
static float *peak;                     /* the most light a pixel gives in one of them */
static double hue_worst, long_worst;

static void fail(const char *what, double got)
{
    fprintf(stderr, "crt_scan: %dx%d over %d: %s (%.4f)\n", width, height, over, what, got);
    exit(1);
}

static float light(uint32_t v, int shift) { return powf((float)(v >> shift & 255) / 255.0f, 2.2f); }

static void init(void)
{
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x) {
            /* greys along the top, strong and pale colours below, and fine detail */
            int k = x / 32, d = y / 32, v = x;
            uint32_t c = 0xff000000u | (uint32_t)v * 0x10101u;
            if (d > 0)
                c = 0xff000000u | (uint32_t)(k & 1 ? 230 - 30 * d : 20 * d) << 16 | (uint32_t)(k & 2 ? 230 - 20 * d : 12 * d) << 8 |
                    (uint32_t)(k & 4 ? 240 - 25 * d : 15 * d);
            if (d == 5 && (x & 1))
                c = 0xffffffffu;
            art[y * W + x] = c;
        }
    image = nshvc_image_create(W, H, NSHVC_IMAGE_RGBA);
    nshvc_image_write(image, art);
    list = nshvc_draw_list_create();
}

/* the first refresh of the crossing that brings black: what is above the beam is new, and what is below it the picture before's */
static void look_after(const uint32_t *p, int w, int h)
{
    int tall = h * 4 > w * 3 ? w * 3 / 4 : h, top = (h - tall) / 2, y, x, k;
    double was = 0, is = 0;
    for (y = 0; y < tall; ++y)
        for (x = 0; x < w; ++x) {
            uint32_t a = begun[(top + y) * w + x], b = p[(top + y) * w + x];
            for (k = 0; k < 24; k += 8) {
                int off = abs((int)(a >> k & 255) - (int)(b >> k & 255));
                if (y * over > tall + over * 2 && y < tall - 2 && off > 1)
                    fail("what the beam has not reached yet is not the picture before's, by steps of 255", off);
                if (y * over * 2 < tall)
                    was += light(a, k), is += light(b, k);
            }
        }
    if (is > 0.5 * was)
        fail("what the beam has passed is still the picture before's", is / was);
    fprintf(stderr, "crt_scan: %dx%d over %d ok\n", w, h, over);
}

static void look(const uint32_t *p, int w, int h)
{
    size_t n = (size_t)w * (size_t)h, i;
    int at = drawn - 1;                 /* the picture read */
    if (!whole) {
        width = w, height = h;
        whole = calloc(n * 3, sizeof *whole);
        sum = calloc(n * 3, sizeof *sum);
        lit = calloc(n, 1);
        peak = calloc(n, sizeof *peak);
    }
    if (at == STEADY - 1)
        for (i = 0; i < n * 3; ++i)
            whole[i] = light(p[i / 3], 16 - 8 * (int)(i % 3));
    at -= STEADY + SETTLE * over;
    if (at == 0) {
        begun = malloc(n * sizeof *begun);
        memcpy(begun, p, n * sizeof *begun);
    }
    if (at == over)
        look_after(p, w, h);
    if (at < 0 || at >= over)
        return;
    for (i = 0; i < n; ++i) {
        float c[3], most = 0, most_whole = 0;
        for (int k = 0; k < 3; ++k) {
            c[k] = light(p[i], 16 - 8 * k);
            sum[i * 3 + (size_t)k] += c[k] / (float)over;
            most = fmaxf(most, c[k]);
            most_whole = fmaxf(most_whole, whole[i * 3 + (size_t)k]);
        }
        lit[i] += most > 0.0005f;
        peak[i] = fmaxf(peak[i], most);
        /* each gun's share is the steady picture's, where there is light enough for a byte to say so (a step at 0.3 is 1.5% of it) */
        if (most > 0.3f && most_whole > 0.3f)
            for (int k = 0; k < 3; ++k)
                hue_worst = fmax(hue_worst, fabs(c[k] / most - whole[i * 3 + (size_t)k] / most_whole));
    }
    if (at < over - 1)
        return;
    /* a burst is as bright as the display goes, but no more than twice white (screen.frag BURST) */
    const char *e = getenv("RR_HDR");
    double above = e && atof(e) > 1 ? atof(e) : 1, longer = above > 2 ? above / 2 : 1;
    double worst = 0, mean = 0, all = 0, uneven = 0;
    for (i = 0; i < n * 3; ++i) {
        double off = fabs((double)sum[i] - whole[i]);
        worst = fmax(worst, off);
        mean += sum[i] - whole[i];
        all += whole[i];
    }
    for (i = 0; i < n; ++i) {
        float most = fmaxf(whole[i * 3], fmaxf(whole[i * 3 + 1], whole[i * 3 + 2]));
        /* a burst of this share of a crossing touches at most so many refreshes and one more */
        long_worst = fmax(long_worst, lit[i] - (ceil((double)most * longer * over * 1.02) + 1.0));
        /* and it starts with a refresh wherever on the screen it is, so the first has all of it that fits */
        uneven = fmax(uneven, fabs((double)peak[i] - fmax(most, fmin(1.0 / longer, most * over))));
    }
    if (getenv("RR_SAY"))
        printf("worst %.4f mean %.5f hue %.4f long %.1f uneven %.4f\n", worst, mean / all, hue_worst, long_worst, uneven);
    if (worst > 0.012)
        fail("a pixel's light over a crossing, off the steady picture's by", worst);
    if (fabs(mean / all) > 0.002)
        fail("the picture's light over a crossing, off by", mean / all);
    if (hue_worst > 0.03)
        fail("a moment's hue, off by", hue_worst);
    if (long_worst > 0)
        fail("a point lit for more refreshes than its light asks", long_worst);
    if (uneven > 0.03)
        fail("a point's burst is shared out by where on the screen it is, off by", uneven);
}

static void update(const nshvc_input *in)
{
    int w, h;
    const uint32_t *p;
    (void)in;
    if (!drawn)
        return;
    p = nshvc_picture_read(&w, &h);
    if (!p)
        fail("no picture", 0);
    look(p, w, h);
}

static void draw(float between)
{
    const nshvc_screen s = { .width = W, .height = H, .aspect = 4.0f / 3.0f };
    const nshvc_rect r = { 0, 0, W, H };
    (void)between;
    if (drawn == STEADY + (SETTLE + 1) * over) {
        for (int i = 0; i < W * H; ++i)
            art[i] = 0xff000000u;
        nshvc_image_write(image, art);
    }
    nshvc_screen_set(&s);
    nshvc_picture_shader_set(NSHVC_SHADER_CATHODE);
    nshvc_draw_list_clear(list, W, H);
    nshvc_draw_image(list, image, &r, NULL);
    nshvc_picture_lists(&list, 1, 0);
    if (drawn == STEADY) {
        char v[16];
        snprintf(v, sizeof v, "%d", over);
#ifdef _WIN32
        _putenv_s("RR_SCAN", v);
#else
        setenv("RR_SCAN", v, 1);
#endif
    }
    ++drawn;
}

int main(int argc, char **argv)
{
    static const nshvc_game game = { .id = "crt-scan", .update_hz = 60, .init = init, .update = update, .draw = draw };
    const char *e = getenv("RR_SCAN");
    over = e ? atoi(e) : 4;
#ifdef _WIN32
    _putenv_s("RR_SCAN", "0");          /* steady at first */
#else
    setenv("RR_SCAN", "0", 1);
#endif
    steady(1);
    return nshvc_run(&game, argc, argv);
}
