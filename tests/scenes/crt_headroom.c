/* crt_headroom.c: a display that shows more, or less, above its white from one picture to the next (a laptop's does with the light in
   the room, and for seconds after its window is full screen). A still picture's light under Cathode stays what it was in every
   refresh: the steady picture's, and the beam's also where it has not come yet and the picture before is still shown.
     RR_SCAN=1 RR_DRAWS=2 RR_SIZE=1371x893 crt_headroom --headless --updates 60         (steady; two refreshes to an update)
     RR_SCAN=2 RR_SIZE=1371x893 crt_headroom --headless --updates 40        (RR_SCAN_PART=0.3: crossings that begin within a refresh) */
#include "nshvc/nshvc.h"
#include "steady.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { W = 256, H = 224, SETTLE = 6, STEPS = 4 };
static const float room[STEPS + 1] = { 2.0f, 2.6f, 2.1f, 4.0f, 3.0f };      /* 2 or more: a burst's light is then the same (scan.frag BURST) */
static uint32_t art[W * H];
static nshvc_image image;
static nshvc_draw_list list;
static int drawn, over;
static float *before;                   /* the light of each refresh of the crossing before the first change */
static double worst;

static float room_at(int picture)       /* counted from 0: each crossing after the settled ones has another */
{
    int k = picture / over - SETTLE + 1;
    return room[k < 0 ? 0 : k > STEPS ? STEPS : k];
}

static void init(void)
{
    for (int y = 0; y < H; ++y)
        for (int x = 0; x < W; ++x)
            art[y * W + x] = 0xff000000u | (uint32_t)(40 + x * 180 / W) * 0x10101u;
    image = nshvc_image_create(W, H, NSHVC_IMAGE_RGBA);
    nshvc_image_write(image, art);
    list = nshvc_draw_list_create();
}

static void update(const nshvc_input *in)
{
    int w, h, at = drawn - 1, k = at / over - SETTLE + 1;
    const uint32_t *p;
    size_t n, i, j;
    double was = 0, is = 0, all;
    (void)in;
    if (!drawn || !(p = nshvc_picture_read(&w, &h)))
        return;
    n = (size_t)w * (size_t)h;
    if (!before)
        before = calloc(n * (size_t)over, sizeof *before);
    if (k < 0 || k > STEPS)
        return;
    /* in bands down the screen, as a flash is of one: the test's window is dimmed as many times as the display is brighter */
    for (i = 0; i < n; ++i) {
        float *b = &before[n * (size_t)(at % over) + i], l = powf((float)(p[i] >> 8 & 255) / 255.0f, 2.2f) * room_at(at);
        if (!k)
            *b = l;
        was += *b, is += l;
        if ((i + 1) % ((size_t)w * 16) == 0) {
            /* of what the band gives in a whole crossing */
            for (all = 0, j = 0; j < (size_t)w * 16 * (size_t)over; ++j)
                all += before[n * (j / ((size_t)w * 16)) + i - j % ((size_t)w * 16)];
            if (k)
                worst = fmax(worst, fabs(is - was) / fmax(all, 1));
            was = is = 0;
        }
    }
    if (k == STEPS && at % over == over - 1) {
        fprintf(stderr, "crt_headroom: %dx%d over %d: a band's light off by %.1f%% at the most%s\n", w, h, over, worst * 100, worst > 0.02 ? "" : ", ok");
        if (worst > 0.02)
            exit(1);
    }
}

static void draw(float between)
{
    const nshvc_screen s = { .width = W, .height = H, .aspect = 4.0f / 3.0f };
    const nshvc_rect r = { 0, 0, W, H };
    char v[16];
    (void)between;
    snprintf(v, sizeof v, "%g", (double)room_at(drawn));
#ifdef _WIN32
    _putenv_s("RR_HDR", v);
#else
    setenv("RR_HDR", v, 1);
#endif
    nshvc_screen_set(&s);
    nshvc_picture_shader_set(NSHVC_SHADER_CATHODE);
    nshvc_draw_list_clear(list, W, H);
    nshvc_draw_image(list, image, &r, NULL);
    nshvc_picture_lists(&list, 1, 0);
    ++drawn;
}

int main(int argc, char **argv)
{
    static const nshvc_game game = { .id = "crt-headroom", .update_hz = 60, .init = init, .update = update, .draw = draw };
    const char *e = getenv("RR_SCAN");
    over = e ? atoi(e) : 2;
    steady(1);
    return nshvc_run(&game, argc, argv);
}
