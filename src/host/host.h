/* host.h: what each operating system supplies under a native port.
 *
 * The engine is written once, for every OS, against this small interface. Each OS implements only this:
 *
 *   host/posix    time, files, the local network (macOS, Linux, iOS)
 *   host/win32    the same on Windows
 *   host/null     a headless window, input and audio (tests, comparisons)
 *   host/macos    a Cocoa window, keyboard and game controllers, Core Audio
 *   host/windows  a Win32 window, keyboard, XInput controllers, WASAPI
 *   host/linux    an X11 window, keyboard, joysticks, ALSA
 *   host/ios      the iOS app: a full-screen view, touch controls, keyboard
 *                 and game controllers, RemoteIO (the game's main runs on a
 *                 thread of its own as port_main)
 *
 * An app that brings its own host (a builder) links none of the window
 * hosts and supplies these functions itself.
 *
 */
#ifndef PORT_HOST_H
#define PORT_HOST_H

#include <stdint.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---- time ----------------------------------------------------------------- */
uint64_t host_ticks_ns(void);                 /* monotonic, arbitrary origin */
void     host_sleep_ms(uint32_t ms);
/* the calling thread keeps time for the game (paces frames): ask the OS to
   wake it on time (no timer coalescing) */
void     host_thread_interactive(void);

/* ---- threads ---------------------------------------------------------------- */
typedef struct host_thread host_thread;
typedef struct host_mutex host_mutex;
typedef struct host_cond host_cond;
#define HOST_WAIT_FOREVER UINT64_MAX

/* the threads this machine can run at once (at least 1) */
uint32_t     host_cores(void);
/* fn(arg) on a new thread; failure to make one ends the program */
host_thread *host_thread_start(void (*fn)(void *), void *arg, const char *name);
void         host_thread_join(host_thread *t);
host_mutex  *host_mutex_new(void);
void         host_mutex_lock(host_mutex *m);
void         host_mutex_unlock(host_mutex *m);
host_cond   *host_cond_new(void);
void         host_cond_broadcast(host_cond *c);
/* m held; released while waiting, for at most timeout_ns (HOST_WAIT_FOREVER:
   no limit). May wake early, so callers re-check what they wait for. */
void         host_cond_wait(host_cond *c, host_mutex *m, uint64_t timeout_ns);

/* ---- files ------------------------------------------------------------------ */
int         host_mkdir(const char *path);
/* where the player's saves and settings go (made by host_init) */
const char *host_save_dir(void);
/* (6.12) before host_init: the game asks for its saves in its own folder
 * (nshvc_game.save_in_game_folder). The desktop hosts then use the folder the
 * program is in (Windows, Linux: its `save` folder; macOS: `<id>-save` beside
 * the .app, or `save` beside a bare executable) when it can be written, and
 * the system's save folder when it cannot. iOS, Android and host/null keep
 * their own folder and ignore this. PORT_SAVEDIR still overrides both. */
void        host_set_save_in_game_folder(int on);
/* 1 when host_save_dir is in the game's folder, 0 when it is the system's
 * (not asked for, not possible on this host, or not writable) */
int         host_save_in_game_folder(void);
/* the choosing, shared by the desktop hosts (host/posix, host/win32): `want`
 * is the folder in the game's folder, `old` the system's save folder. Makes
 * `want` and tries to write in it; when that works, carries the files of
 * `old` into it once (never overwriting, never deleting, never the log or a
 * half-written .new file) and puts `want` in out, returning 1; when it does
 * not, puts `old` in out (made) and returns 0. note gets one line saying what
 * happened that a log should keep ("" when nothing). */
int         host_save_place(const char *want, const char *old, char *out, size_t n, char *note, size_t note_n);
/* where the program's own files are: a macOS app's Resources, else the
 * executable's folder (PORT_RESDIR overrides) */
const char *host_resource_dir(void);

/* ---- window and input --------------------------------------------------------- */
enum {
    HOST_EV_NONE,
    HOST_EV_KEY,          /* vk (a Win32 virtual key code on every OS), down */
    HOST_EV_FOCUS,        /* down: 1 gained, 0 lost */
    HOST_EV_AWAY,         /* down: 1 the app goes into the background, 0 it is back (Android alone) */
    HOST_EV_CLOSE,
    HOST_EV_TOUCH,        /* a touch: id, phase (0 began, 1 moved, 2 ended), x, y in points */
    HOST_EV_MOUSE,        /* the mouse: x, y where the pointer is, dx, dy how far it moved (points),
                             buttons held (bit 0 left, 1 right, 2 middle) */
    HOST_EV_WHEEL,        /* the mouse wheel or a trackpad's scroll: dx, dy in lines, positive right and up */
    HOST_EV_TYPED         /* typed on the system's on-screen keyboard: vk, the character itself (' ' to '~', 8, 13) */
};
typedef struct host_event {
    int type;
    int vk, down;
    int id, phase;
    float x, y;
    float dx, dy;
    int buttons;
} host_event;

/* the window, sized for a picture of width x height (shown larger, the
   picture's shape kept), made but not yet shown on the desktop hosts */
int  host_window_open(int width, int height, const char *title);
/* the window shown, as it has been set meanwhile: full screen when
   host_window_set_full_screen(1) came first, opened so with no window seen
   before it where the OS allows (Windows, Linux; macOS shows the window and
   then moves it to full screen, its own way). Once, on the system thread;
   nothing on the hosts whose window is the system's */
void host_window_show(void);
void host_window_close(void);
/* 1 while any of the window can be seen (not minimised, hidden or covered) */
int  host_window_visible(void);
/* the window the renderer draws on:
   the OS's handle (a CAMetalLayer on macOS and iOS, an HWND on Windows; NULL
   without a window) and its drawable size in pixels */
void *host_window_handle(void);
/* 1 when the renderer draws on a window, whether there now or not (Android's
   comes and goes with the app; one may be absent when the renderer opens) */
int  host_windowed(void);
/* the renderer's hold on the window, from any thread, on iOS from two at once (rr_scan.h): take
   gives the window to draw into now (NULL: none, nothing is shown) and that
   window's size in pixels, read with it (w and h may be NULL), and keeps it
   as it is until give; give says which window the renderer still keeps
   anything of its own on (a surface, or its record of having tried one),
   NULL none. A host whose window can go
   (Android's, iOS's to the background) waits, before letting it go, until
   the renderer has given it back keeping nothing on it. */
void *host_window_take(int *w, int *h);
void host_window_give(void *kept);
/* `changed` called, on any thread, whenever the window comes, goes, or
   changes size or whether it can be shown: the engine's render thread then
   wakes, to let go of a window that went (rr_window) or draw for one come */
void host_window_watch(void (*changed)(void));
void host_window_pixels(int *w, int *h);
/* the window's size in points (the OS's units for touches and layout; 0
   without a window) */
void host_window_points(float *w, float *h);
/* both at once, from the same resize: for anything that relates the two */
void host_window_sizes(int *pw, int *ph, float *tw, float *th);
/* (6.9) the window's pixels per system point on the display it is on now, as
   the system gives it (1 where it has no such idea; any thread) */
float host_display_scale(void);
/* how bright the display the window is on can go, now (any thread; it follows
   the window from screen to screen, and the player's brightness). hdr 0: no
   brighter than the white everything else has, or not known to, and nothing
   else is set. hdr 1: it can be given light above that white; headroom: the
   brightest it shows now, of that white (1 and up: a Mac gives more only once
   something asks for it); white: that white in scRGB, where 1 is 80 nits (Windows;
   1 elsewhere) */
typedef struct {
    int hdr;
    float headroom, white;
} host_light;
void host_display_light(host_light *l);
/* the refreshes a second of the display the window is on now; 0 where it is not known, or changes with what is shown (any thread) */
double host_display_hz(void);
/* the refreshes a second that display is at now, as the system has it, never measured from the pictures; 0 not known (any thread) */
double host_display_rate(void);
/* that display's size in pixels as a window filling it has them, 0 not known (any thread) */
void host_display_pixels(int *w, int *h);
/* 1 on a phone or a tablet. They are shown 60 pictures a second, in step with the display, and no beam: few hold 120 for long,
   by their heat and their battery */
int host_phone(void);
#if defined(__ANDROID__)
/* the render thread, before it asks for an image to show: until the refresh that the next picture is due at */
void host_turn_wait(void);
void host_turn_ask(void *window);       /* and once it has made a swapchain on this one: it is asked to be shown at 60 */
#endif
/* full screen: the window filling the display it is on, or a window.
   host_full_screen_switch: 1 when the window can be switched (the desktop
   hosts; iOS and Android, where the system decides, and host/null 0), from
   any thread. host_window_full_screen: 1 full screen, 0 a window, as it is
   or as it is going (a switch asked, by the game or the player, reads at
   once, though the OS may take a while to finish it), from any thread.
   host_window_set_full_screen: switch it, on the thread that opened the
   window (the system thread), before host_window_show too; nothing where it
   cannot be switched. */
int  host_full_screen_switch(void);
int  host_window_full_screen(void);
void host_window_set_full_screen(int on);
/* the next event, waiting up to wait_ms for one; 1 if *ev was filled */
int  host_poll_event(host_event *ev, uint32_t wait_ms);
void host_message_box(const char *text, const char *caption);

/* ---- audio out ------------------------------------------------------------------ */
/* the callback fills frames of interleaved stereo float, from the host's
   own audio thread */
typedef void (*host_audio_fn)(float *lr, int frames, void *user);
/* opened at rate frames a second; 0 when there is no audio device */
int  host_audio_open(int rate, host_audio_fn fn, void *user);
void host_audio_close(void);
/* the device stops asking for sound, and goes on where it was; nothing where no HOST_EV_AWAY comes */
void host_audio_hold(int on);

/* ---- game controllers ------------------------------------------------------------- */
/* game controller `index` (0 the first), in an XInput pad's layout. A controller
 * keeps its index while it stays connected (others coming and going do not
 * renumber it) and the index is free for the next one when it disconnects:
 *   x, y     left stick, -1..1, y positive downward
 *   rx, ry   right stick, the same
 *   lt, rt   the triggers, 0..1
 *   buttons  0 A  1 B  2 X  3 Y  4 LB  5 RB  6 view  7 menu  8 L3  9 R3
 *            10 LT  11 RT (past half)  12-15 d-pad up/right/down/left
 *   style    the controller's family (HOST_PAD_*), name its product's
 *   label    each button's name as the controller shows it ("A", "Cross",
 *            "LB", "L1"...), by the buttons' bits
 * 0 when none is connected there (the state then reads centred). Called from
 * the game thread and the system thread, never from both at once */
enum { HOST_PAD_GENERIC, HOST_PAD_XBOX, HOST_PAD_PLAYSTATION, HOST_PAD_NINTENDO };
typedef struct host_pad {
    float    x, y, rx, ry, lt, rt;
    unsigned buttons;
    uint64_t id;      /* the device's identity, the same whenever it is connected; 0 when the host cannot tell */
    int      style;
    char     name[64];
    char     label[16][24];
} host_pad;
int host_pad_read(int index, host_pad *p);
/* the window's edges a notch, rounded corners or the system's bars cover, in
   points (host/ios, host/android; the others 0) */
void host_safe_area(float *left, float *top, float *right, float *bottom);
/* text entry (nshvc_ext_text_input): on, a touch host with no hardware
   keyboard shows the system's on-screen keyboard, its keys sent as
   HOST_EV_KEY, each down then up (letters 'A'-'Z', digits, 0x20, 0x08,
   0x0D), and each character as it was typed as HOST_EV_TYPED, signs and
   small letters too; off hides it. The others: nothing (host/ios,
   host/android; any thread) */
void host_text_input(int on);
/* (6.35) a short knock, above 0 to 1, of the device in the player's hand
   (host/ios, host/android; the others nothing; any thread) */
void host_knock(float strength);
/* 1 when the player has a hardware keyboard (host/ios: one attached; the
   desktop hosts 1; host/null 0) */
int host_keyboard_attached(void);

/* ---- the local network (6.31) ------------------------------------------------------ */
/* UDP over IPv4. Addresses and ports are numbers as people write them, the
 * first part highest; every call returns at once, from any one thread at a
 * time. */
typedef struct host_net_if {
    uint32_t ip, mask;                  /* this machine's address on one of its networks */
} host_net_if;
int  host_udp_open(uint16_t port);      /* a socket on that port, 0 any; -1: the port is taken, or there is no network */
void host_udp_close(int s);
int  host_udp_send(int s, uint32_t ip, uint16_t port, const void *data, int size);     /* 1 when it left */
/* the bytes of the next packet; 0 none has come; -1 the socket is dead (a
   phone's, after the app was put away) and a new one is needed */
int  host_udp_receive(int s, uint32_t *ip, uint16_t *port, void *data, int room);
int  host_net_ifs(host_net_if *ifs, int most);  /* the networks this machine is in, without its own loop */

/* ---- process ---------------------------------------------------------------------- */
/* the program's name, before host_init: dir names the save folder, title
   the window and dialogs */
void host_set_app_name(const char *dir, const char *title);
void host_init(int argc, char **argv);
void host_shutdown(void);

#ifdef __cplusplus
}
#endif
#endif
