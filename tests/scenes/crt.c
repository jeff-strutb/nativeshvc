/* Run with --headless --updates 9. RR_SIZE may be any size >= 256x224.
   Exercise an arbitrary list, the physical pixel grid, a white edge on
   black, persistence, and the unfiltered path on either side of the test. */
#include "nshvc/nshvc.h"
#include "steady.h"
#include <stdio.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>

static nshvc_image card;
static nshvc_draw_list list;
static int frame, checked, w, h;
static uint32_t *reference;

static void require(int ok, const char *what)
{
    if (!ok) {
        fprintf(stderr, "crt: frame %d: %s\n", checked, what);
        exit(1);
    }
}

static void init(void)
{
    uint32_t pixels[256];
    int i;
    /* every picture shader has a name, and nothing past them does. This test asks for Cathode by the names it had
       before 6.41, the others by its own */
    for (i = 0; i < NSHVC_SHADERS; ++i)
        require(nshvc_picture_shader_name((nshvc_picture_shader)i) != NULL, "a picture shader without a name");
    require(!nshvc_picture_shader_name(NSHVC_SHADERS), "a name past the last picture shader");
    require(!strcmp(nshvc_picture_shader_name(NSHVC_SHADER_CATHODE), "Cathode"), "Cathode's name");
    for (i = 0; i < 256; ++i)
        pixels[i] = i < 64 ? 0xff808080u : i < 128 ? 0xffffffffu : 0xff000000u;
    card = nshvc_image_create(256, 1, NSHVC_IMAGE_RGBA);
    nshvc_image_write(card, pixels);
    list = nshvc_draw_list_create();
}

static void draw(float between)
{
    nshvc_screen screen = { .width = 256, .height = 224, .aspect = NSHVC_ASPECT_FILL };
    nshvc_rect rect = { 0, 0, 256, 224 };
    (void)between;
    if (frame >= 6) {
        /* Switch to the layer path, on an interlaced screen and off it. Every
           row is drawn in every picture: none may show the one before. */
        uint16_t white = 0x7fff;
        nshvc_palette_write(0, 1, &white);
        screen.interlace = frame != 8;
        screen.brightness = 15;
        nshvc_screen_set(&screen);
        nshvc_display_filter(NSHVC_FILTER_CRT);
        ++frame;
        return;
    }
    nshvc_screen_set(&screen);
    nshvc_display_filter(frame > 0 && frame < 5 ? NSHVC_FILTER_CRT : NSHVC_FILTER_NONE);
    nshvc_draw_list_clear(list, 256, 224);
    nshvc_draw_image(list, card, &rect, NULL);
    nshvc_picture_lists(&list, 1, frame == 3 || frame == 4 ? 0xff000000u : 0);
    ++frame;
}

/* Integrate the actual pixel footprints over each fractional scanline.
   Allow quantization and partial periods at the boundaries of the card. */
static void check_energy(const uint32_t *pixels)
{
    double linear[256], rows[224] = {0}, total = 0, variance = 0;
    int i, x, y, count = w/5 - w/20, whitest = 0;
    for (i = 0; i < 256; ++i)
        linear[i] = pow(i/128.0, 2.2);
    for (y = 0; y < h; ++y) {
        double mean = 0;
        int start = y*224, line = start/h;
        int overflow = start + 224 - (line+1)*h;
        for (x = w/20; x < w/5; ++x) {
            uint32_t c = pixels[y*w+x];
            mean += linear[c & 255] + linear[(c >> 8) & 255] + linear[(c >> 16) & 255];
        }
        mean /= 3.0*count*h;
        rows[line] += mean*224;
        if (overflow > 0) {
            rows[line] -= mean*overflow;
            rows[line+1] += mean*overflow;
        }
        /* white has a gap between its lines, no darker than this, and its lines are the window's own white */
        require((pixels[y*w+3*w/8] & 255) >= 215, "SDR white's gaps too dark");
        whitest = (int)(pixels[y*w+3*w/8] & 255) > whitest ? (int)(pixels[y*w+3*w/8] & 255) : whitest;
    }
    require(whitest >= 248, "lost SDR white");
    for (i = 0; i < 224; ++i) total += rows[i]/224;
    for (i = 0; i < 224; ++i) variance += (rows[i]-total)*(rows[i]-total)/224;
    require(fabs(total-1.0) < 0.035, "grey energy changed");
    require(sqrt(variance) < 0.025, "uneven scanline energy");
}

static void update(const nshvc_input *in)
{
    int width, height, y, lo = 255, hi = 0;
    const uint32_t *p;
    size_t bytes;
    (void)in;
    if (frame == checked)
        return;
    p = nshvc_picture_read(&width, &height);
    require(p && width >= 256 && height >= 224, "missing picture");
    bytes = (size_t)width * height * sizeof *p;
    if (!checked) {
        w = width;
        h = height;
        reference = malloc(bytes);
        require(reference != NULL, "allocation");
        memcpy(reference, p, bytes);
    }
    require(w == width && h == height, "filter resized the target");
    if (checked == 1 || checked == 2) {
        for (y = h/4; y < 3*h/4; ++y) {
            int v = p[y*w + w/8] & 255;
            if (v < lo) lo = v;
            if (v > hi) hi = v;
        }
        check_energy(p);
        require(lo > 35 && hi < 220, "grey field out of range");
        if (h > 3*224) require(hi > lo+5, "no beam modulation");
        require((p[(h/2)*w + w/2+1] & 255) > 0, "no spill across edge");
        require((p[(h/2)*w + 3*w/4] & 0xffffff) == 0, "black floor lifted");
    }
    if (checked == 3)
        require((p[(h/2)*w + 3*w/8] & 255) > 0, "missing phosphor tail");
    if (checked == 4)
        require((p[(h/2)*w + 3*w/8] & 255) < 5, "tail did not decay");
    if (checked == 5)
        require(!memcmp(reference,p,bytes), "disabling filter changed original image");
    if (checked == 7 || checked == 8) {
        unsigned long sum = 0;
        for (y = 0; y < h; ++y)
            sum += p[y*w + w/2] & 255;
        require(sum > 160ul*(unsigned)h, "lost rows of an interlaced or progressive picture");
    }
    ++checked;
}

static void shutdown(void)
{
    update(NULL);
    require(checked == 9, "run with --updates 9");
    free(reference);
    printf("crt: %dx%d ok\n", w, h);
}

int main(int argc, char **argv)
{
    nshvc_game game = { .id = "crt-check", .update_hz = 60, .init = init,
                        .update = update, .draw = draw, .shutdown = shutdown };
    steady(1);
    return nshvc_run(&game, argc, argv);
}
