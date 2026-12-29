/* crt_paused.c: Cathode while a game is paused: the same update drawn again for as long as it lasts (cathode.c same_picture).
     RR_SIZE=1191x893 crt_paused --headless --updates 30
   A block moves and the screen's lower part lights up, and 300 pictures of that update follow. A second or so on, the
   picture is still there, and the set has settled: no trail behind the block and nothing swollen, as if it had stood. */
#include "nshvc/nshvc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { DRAWS = 300, STOPS = 2, STOOD = 5 };     /* pictures to an update; the update paused at, and one after all has settled */
static nshvc_layer layer;
static nshvc_map map;
static int updates, draws, failed;
static uint32_t *kept;

static void init(void)
{
    uint8_t t[2 * 64];
    int k;
    layer = (nshvc_layer){ .enabled_main = 1, .tile_size = 8, .mosaic = 1, .wrap = 1 };
    layer.tiles = nshvc_tiles_create(8, 2, 1);
    layer.map = map = nshvc_map_create(32, 32);
    for (k = 0; k < 2 * 64; k++)
        t[k] = (uint8_t)(k / 64);
    nshvc_tiles_write(layer.tiles, 0, t, 2, NSHVC_TILES_PACKED);
}

static double light(const uint32_t *p, size_t n)
{
    double sum = 0.0;
    size_t i;
    for (i = 0; i < n; i++)
        sum += (double)(p[i] >> 8 & 255);
    return sum / (double)n;
}

/* the picture of draw n of update u */
static void look(int u, int n)
{
    static double first;
    int w, h, most = 0;
    size_t i, all;
    const uint32_t *p;
    if ((u != STOPS || (n % 20 && n != DRAWS - 1)) && (u != STOOD || n))
        return;
    if (!(p = nshvc_picture_read(&w, &h)))
        return;
    all = (size_t)w * (size_t)h;
    if (u == STOPS) {
        const double now = light(p, all);
        if (!n)
            first = now;
        if (now < 0.97 * first || now > 1.03 * first) {
            printf("crt_paused: %dx%d: picture %d of a paused update has a light of %.2f, its first %.2f\n", w, h, n + 1, now, first);
            failed = 1;
        }
        if (n == DRAWS - 1) {
            kept = malloc(all * 4);
            memcpy(kept, p, all * 4);
        }
        return;
    }
    for (i = 0; i < all; i++) {
        const int d = abs((int)(p[i] >> 8 & 255) - (int)(kept[i] >> 8 & 255));
        most = d > most ? d : most;
    }
    if (most > 2) {
        printf("crt_paused: %dx%d: the paused picture had not settled, by %d steps of 255\n", w, h, most);
        failed = 1;
    }
    if (!failed)
        printf("crt_paused: ok: %d pictures of one update\n", DRAWS);
    fflush(stdout);
    exit(failed);
}

static void draw(float between)
{
    static nshvc_map_entry e[1024];
    const nshvc_screen s = { .width = 256, .height = 224, .aspect = 4.0f / 3.0f, .brightness = 15 };
    const uint32_t p[2] = { 0x101820, 0xffffff };
    const int moved = updates >= STOPS;
    int k;
    (void)between;
    if (draws)
        look(draws % DRAWS ? updates : updates - 1, (draws - 1) % DRAWS);
    draws++;
    for (k = 0; k < 1024; k++)
        e[k].tile = (uint16_t)((k % 32 > 8 + 9 * moved && k % 32 < 14 + 9 * moved && k / 32 > 3 && k / 32 < 10) || (moved && k / 32 > 14));
    nshvc_map_write(map, 0, 0, 32, 32, e);
    nshvc_palette_write_rgb(0, 2, p);
    nshvc_screen_set(&s);
    nshvc_picture_shader_set(NSHVC_SHADER_CATHODE);
    nshvc_mode_set(1, 0, 0);
    nshvc_layer_set(0, &layer);
}

static void update(const nshvc_input *input)
{
    (void)input;
    updates++;
}

int main(int argc, char **argv)
{
    static const nshvc_game game = { .id = "crt-paused", .update_hz = 60, .init = init, .update = update, .draw = draw };
#ifdef _WIN32
    _putenv_s("RR_DRAWS", "300");
#else
    setenv("RR_DRAWS", "300", 1);
#endif
    return nshvc_run(&game, argc, argv);
}
