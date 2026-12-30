/* host_null.c: a host with no window, no input and no audio device.
 *
 * The game runs exactly as it would on screen; nothing is shown and no key
 * is ever pressed except what a script injects. For tests and for
 * comparisons with the original.
 *
 * PORT_SAVEDIR names the save folder (default build/<dir>/save).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

static char s_save[1024];
static const char *s_app_dir = "game";

void host_set_app_name(const char *dir, const char *title)
{
    (void)title;
    if (dir)
        s_app_dir = dir;
}

void host_init(int argc, char **argv)
{
    const char *e = getenv("PORT_SAVEDIR");
    (void)argc;
    (void)argv;
    if (e) {
        snprintf(s_save, sizeof s_save, "%s", e);
    } else {
        snprintf(s_save, sizeof s_save, "build/%s", s_app_dir);
        host_mkdir("build");
        host_mkdir(s_save);
        snprintf(s_save, sizeof s_save, "build/%s/save", s_app_dir);
    }
    host_mkdir(s_save);
}

void host_shutdown(void) {}

#ifndef _WIN32
#include <dlfcn.h>
/* Vulkan with no window: the system's loader, or MoltenVK directly on macOS */
void *host_vulkan_loader(void)
{
    static const char *const names[] = { "libvulkan.so.1", "libvulkan.1.dylib", "libMoltenVK.dylib", "/opt/homebrew/lib/libMoltenVK.dylib" };
    size_t i;
    for (i = 0; i < sizeof names / sizeof names[0]; i++) {
        void *h = dlopen(names[i], RTLD_NOW);
        void *f = h ? dlsym(h, "vkGetInstanceProcAddr") : NULL;
        if (f)
            return f;
    }
    return NULL;
}
#else
#include <windows.h>
/* Vulkan with no window: the system's loader */
void *host_vulkan_loader(void)
{
    HMODULE h = LoadLibraryA("vulkan-1.dll");
    return h ? (void *)GetProcAddress(h, "vkGetInstanceProcAddr") : NULL;
}
#endif

/* no window, so no display (rr_vulkan.c's surface on Linux) */
void *host_x11_display(void) { return NULL; }

const char *host_resource_dir(void)
{
    const char *e = getenv("PORT_RESDIR");
    return e ? e : ".";
}

const char *host_save_dir(void) { return s_save; }
/* (6.12) tests keep build/<id>/save whatever a game asks */
void host_set_save_in_game_folder(int on) { (void)on; }
int host_save_in_game_folder(void) { return 0; }

int host_window_open(int width, int height, const char *title)
{
    (void)width;
    (void)height;
    (void)title;
    return 1;
}

void host_window_close(void) {}
int host_window_visible(void) { return 0; }
/* no window: a renderer draws offscreen */
void *host_window_handle(void) { return NULL; }
void host_window_pixels(int *w, int *h) { *w = *h = 0; }
int host_windowed(void) { return 0; }
void *host_window_take(int *w, int *h)
{
    if (w)
        *w = 0;
    if (h)
        *h = 0;
    return NULL;
}
void host_window_give(void *kept) { (void)kept; }
void host_window_watch(void (*changed)(void)) { (void)changed; }
void host_window_points(float *w, float *h) { *w = *h = 0; }
float host_display_scale(void) { return 1; }
void host_display_light(host_light *l) { l->hdr = 0; l->headroom = l->white = 1; }
double host_display_hz(void) { return 0; }
double host_display_rate(void) { return 0; }
void host_display_pixels(int *w, int *h) { *w = *h = 0; }
int host_phone(void) { return 0; }
void host_window_sizes(int *pw, int *ph, float *tw, float *th) { *pw = *ph = 0; *tw = *th = 0; }
#ifdef _WIN32
void *host_win32_instance(void) { return NULL; }
#endif

int host_poll_event(host_event *ev, uint32_t wait_ms)
{
    (void)ev;
    if (wait_ms && wait_ms != 0xFFFFFFFFu)
        host_sleep_ms(wait_ms);
    return 0;
}

void host_message_box(const char *text, const char *caption)
{
    fprintf(stderr, "%s: %s\n", caption ? caption : "message", text ? text : "");
}

int host_audio_open(int rate, host_audio_fn fn, void *user)
{
    (void)rate;
    (void)fn;
    (void)user;
    return 0;
}

void host_audio_close(void) {}
void host_audio_hold(int on) { (void)on; }

int host_pad_read(int index, host_pad *p)
{
    (void)index;
    memset(p, 0, sizeof *p);
    return 0;
}

void host_safe_area(float *l, float *t, float *r, float *b) { *l = *t = *r = *b = 0; }

void host_text_input(int on) { (void)on; }
void host_knock(float strength) { (void)strength; }

int host_keyboard_attached(void) { return 0; }
/* no window to switch */
int host_full_screen_switch(void) { return 0; }
int host_window_full_screen(void) { return 0; }
void host_window_set_full_screen(int on) { (void)on; }
void host_window_show(void) {}
