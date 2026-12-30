/* host_macos.m: the macOS host -- a Cocoa window that shows the frames, the
 * keyboard and game controllers, Core Audio out.
 *
 * The engine's system thread is the main thread and keeps its own loop
 * (nshvc_run), so this host never runs [NSApp run]: each host_poll_event
 * drains Cocoa's queue itself. Frames are drawn by the renderer
 * (render/metal) into the view's CAMetalLayer (host_metal_layer), one
 * drawable pixel per window pixel.
 *
 * PORT_SAVEDIR names the save folder (default ~/Library/Application
 * Support/<app>); PORT_NOACTIVATE=1 opens the window without taking the
 * focus (test runs).
 */
#import <Cocoa/Cocoa.h>
#import <QuartzCore/QuartzCore.h>
#import <Metal/Metal.h>
#import <AudioToolbox/AudioToolbox.h>
#import <GameController/GameController.h>
#include <pthread.h>
#include <stdatomic.h>
#include <sys/stat.h>

#include "host.h"

static char s_save[1024];
static const char *s_app_dir = "Game", *s_app_title = "Game";
static int s_want_in_game, s_in_game;

void host_set_save_in_game_folder(int on) { s_want_in_game = on; }
int host_save_in_game_folder(void) { return s_in_game; }

void host_set_app_name(const char *dir, const char *title)
{
    if (dir)
        s_app_dir = dir;
    if (title)
        s_app_title = title;
}

/* ---- process -------------------------------------------------------------------- */
void host_init(int argc, char **argv)
{
    const char *e;
    (void)argc;
    (void)argv;
    @autoreleasepool {
        [NSApplication sharedApplication];
        [NSApp setActivationPolicy:NSApplicationActivationPolicyRegular];
        {
            NSMenu *bar = [NSMenu new], *app = [NSMenu new];
            NSMenuItem *item = [NSMenuItem new];
            [app addItemWithTitle:[NSString stringWithFormat:@"Quit %s", s_app_title] action:@selector(terminate:) keyEquivalent:@"q"];
            [item setSubmenu:app];
            [bar addItem:item];
            {                                         /* View: full screen (the window's own action) */
                NSMenu *view = [[NSMenu alloc] initWithTitle:@"View"];
                NSMenuItem *vi = [NSMenuItem new], *fs;
                fs = [view addItemWithTitle:@"Enter Full Screen" action:@selector(toggleFullScreen:) keyEquivalent:@"f"];
                [fs setKeyEquivalentModifierMask:NSEventModifierFlagControl | NSEventModifierFlagCommand];
                [vi setSubmenu:view];
                [bar addItem:vi];
            }
            [NSApp setMainMenu:bar];
        }
        [NSApp finishLaunching];

        e = getenv("PORT_SAVEDIR");
        if (e) {
            snprintf(s_save, sizeof s_save, "%s", e);
        } else {
            NSString *base = [NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory,
                                                                 NSUserDomainMask, YES) firstObject];
            char old[1024], want[1100], note[2048] = "";
            snprintf(old, sizeof old, "%s/%s", base ? [base fileSystemRepresentation] : ".", s_app_dir);
            if (s_want_in_game) {
                /* (6.12) beside the .app (not inside it: writing there breaks its code signature), as `<id>-save`;
                   a bare executable has its own folder's `save`. Where that cannot be written (a disk image, a
                   quarantined app Gatekeeper runs from a read-only copy, an admin-only folder) the system's folder
                   stays, so a record is never lost. */
                NSString *bundle = [[NSBundle mainBundle] bundlePath];
                NSString *exe = [[NSBundle mainBundle] executablePath];
                if ([bundle hasSuffix:@".app"])
                    snprintf(want, sizeof want, "%s/%s-save", [[bundle stringByDeletingLastPathComponent] fileSystemRepresentation], s_app_dir);
                else
                    snprintf(want, sizeof want, "%s/save", exe ? [[exe stringByDeletingLastPathComponent] fileSystemRepresentation] : ".");
                s_in_game = host_save_place(want, old, s_save, sizeof s_save, note, sizeof note);
                if (note[0])
                    fprintf(stderr, "%s\n", note);
            } else {
                snprintf(s_save, sizeof s_save, "%s", old);
            }
        }
        host_mkdir(s_save);
    }
}

const char *host_resource_dir(void)
{
    static char res[1024];
    const char *e = getenv("PORT_RESDIR");
    if (e)
        return e;
    if (!res[0]) {
        @autoreleasepool {
            NSString *r = [[NSBundle mainBundle] resourcePath];
            snprintf(res, sizeof res, "%s", r ? [r fileSystemRepresentation] : ".");
        }
    }
    return res;
}

void host_shutdown(void)
{
    host_audio_close();
    host_window_close();
}

const char *host_save_dir(void) { return s_save; }

/* ---- keys: mac virtual key -> Win32 virtual key ------------------------------------ */
static const struct { uint16_t mac; uint8_t vk; } k_keys[] = {
    { 0x35, 0x1B }, { 0x24, 0x0D }, { 0x4C, 0x0D }, { 0x31, 0x20 }, { 0x30, 0x09 }, { 0x33, 0x08 },
    { 0x7B, 0x25 }, { 0x7C, 0x27 }, { 0x7E, 0x26 }, { 0x7D, 0x28 },
    { 0x38, 0x10 }, { 0x3C, 0x10 }, { 0x3B, 0x11 }, { 0x3E, 0x11 }, { 0x3A, 0x12 }, { 0x3D, 0x12 },
    { 0x00, 'A' }, { 0x0B, 'B' }, { 0x08, 'C' }, { 0x02, 'D' }, { 0x0E, 'E' }, { 0x03, 'F' },
    { 0x05, 'G' }, { 0x04, 'H' }, { 0x22, 'I' }, { 0x26, 'J' }, { 0x28, 'K' }, { 0x25, 'L' },
    { 0x2E, 'M' }, { 0x2D, 'N' }, { 0x1F, 'O' }, { 0x23, 'P' }, { 0x0C, 'Q' }, { 0x0F, 'R' },
    { 0x01, 'S' }, { 0x11, 'T' }, { 0x20, 'U' }, { 0x09, 'V' }, { 0x0D, 'W' }, { 0x07, 'X' },
    { 0x10, 'Y' }, { 0x06, 'Z' },
    { 0x12, '1' }, { 0x13, '2' }, { 0x14, '3' }, { 0x15, '4' }, { 0x17, '5' }, { 0x16, '6' },
    { 0x1A, '7' }, { 0x1C, '8' }, { 0x19, '9' }, { 0x1D, '0' },
    { 0x7A, 0x70 }, { 0x78, 0x71 }, { 0x63, 0x72 }, { 0x76, 0x73 }, { 0x60, 0x74 }, { 0x61, 0x75 },
    { 0x62, 0x76 }, { 0x64, 0x77 }, { 0x65, 0x78 }, { 0x6D, 0x79 }, { 0x67, 0x7A }, { 0x6F, 0x7B },
    { 0x32, 0xC0 }, { 0x1B, 0xBD }, { 0x18, 0xBB }, { 0x21, 0xDB }, { 0x1E, 0xDD }, { 0x2A, 0xDC },
    { 0x29, 0xBA }, { 0x27, 0xDE }, { 0x2B, 0xBC }, { 0x2F, 0xBE }, { 0x2C, 0xBF },
    { 0x73, 0x24 }, { 0x74, 0x21 }, { 0x77, 0x23 }, { 0x79, 0x22 }, { 0x72, 0x2D }, { 0x75, 0x2E },
    { 0x52, 0x60 }, { 0x53, 0x61 }, { 0x54, 0x62 }, { 0x55, 0x63 }, { 0x56, 0x64 }, { 0x57, 0x65 },
    { 0x58, 0x66 }, { 0x59, 0x67 }, { 0x5B, 0x68 }, { 0x5C, 0x69 }, { 0x41, 0x6E }, { 0x43, 0x6A },
    { 0x45, 0x6B }, { 0x4E, 0x6D }, { 0x4B, 0x6F },
    { 0x37, 0x5B }, { 0x36, 0x5C }, { 0x39, 0x14 }, { 0x47, 0x90 }, { 0x51, 0xBB }, { 0x69, 0x7C },
    { 0x6B, 0x7D }, { 0x71, 0x7E },
};

/* ---- the event queue the host fills and host_poll_event drains ------------------- */
#define QMAX 256
static host_event s_q[QMAX];
static int s_qh, s_qt;
static uint8_t s_down[128];          /* by mac key code: held, for modifier changes */

static void qpush(const host_event *e)
{
    int n = (s_qt + 1) % QMAX;
    if (n != s_qh) {
        s_q[s_qt] = *e;
        s_qt = n;
    }
}

static void key_event(uint16_t mac, int down)
{
    size_t i;
    if (mac < 128) {
        if (s_down[mac] == down)
            return;               /* auto-repeat and modifier duplicates */
        s_down[mac] = (uint8_t)down;
    }
    for (i = 0; i < sizeof k_keys / sizeof k_keys[0]; i++)
        if (k_keys[i].mac == mac) {
            host_event e;
            memset(&e, 0, sizeof e);
            e.type = HOST_EV_KEY;
            e.vk = k_keys[i].vk;
            e.down = down;
            qpush(&e);
            return;
        }
}

/* ---- the window ----------------------------------------------------------------- */
@interface PortView : NSView
@end

@interface PortWindowDelegate : NSObject <NSWindowDelegate>
@end

static NSWindow *s_win;
/* The pointer over the game's window is hidden once it has been still (no move, no button) for POINTER_IDLE_NS, and shown at its
   next move: a game is played with keys and pads, and a pointer left over the picture is in the way; a menu the pointer can use
   gets it back as soon as the mouse moves. */
#define POINTER_IDLE_NS 2000000000ull
static uint64_t s_pointer_moved;      /* when the pointer last moved or a button changed */
static int s_pointer_hidden;            /* hidden for this stillness: the system shows it again at the next move */
static PortView *s_view;
static CGColorSpaceRef s_rgb;
static CAMetalLayer *s_layer;           /* made with the window, on the main thread */
/* the drawable's size in pixels and the view's in points, from one resize:
   written on the main thread under a sequence count (odd while writing), read
   anywhere again until the same even count is seen before and after */
/* told when the window comes, goes or changes size: set by the engine's thread, called on the main one */
static void (*_Atomic s_watch)(void);
static void watch_tell(void)
{
    void (*w)(void) = atomic_load(&s_watch);
    if (w)
        w();
}
static _Atomic uint32_t s_seq;
static _Atomic int s_pw, s_ph;
static _Atomic float s_ptw, s_pth;
static _Atomic double s_hz;           /* the refreshes a second of the display the window is on (0: not known, or not one rate) */
static _Atomic double s_rate_hz;      /* the most it shows, one rate or not (host_display_rate) */
static _Atomic int s_all_w, s_all_h;  /* host_display_pixels */
static _Atomic float s_scale = 1;     /* the window's backingScaleFactor, published with the sizes */

/* the display's light (host_display_light), looked at on the main thread, read on any; under s_light_lock */
static pthread_mutex_t s_light_lock = PTHREAD_MUTEX_INITIALIZER;
static host_light s_light = { 0, 1, 1 };
static CGColorSpaceRef s_light_space;   /* the screen's own colours, on past its white */
static CGColorSpaceRef s_plain_space;   /* the plain layer's colour space while the wide one is there; NULL: it has none */
static int s_wide;                      /* the layer is of floats (host_metal_layer_wide) */
static uint64_t s_light_seen;

static void sizes_publish(int pw, int ph, float tw, float th)
{
    uint32_t q = atomic_load_explicit(&s_seq, memory_order_relaxed);
    atomic_store_explicit(&s_seq, q + 1, memory_order_relaxed);
    atomic_thread_fence(memory_order_release);
    atomic_store_explicit(&s_pw, pw, memory_order_relaxed);
    atomic_store_explicit(&s_ph, ph, memory_order_relaxed);
    atomic_store_explicit(&s_ptw, tw, memory_order_relaxed);
    atomic_store_explicit(&s_pth, th, memory_order_relaxed);
    atomic_store_explicit(&s_seq, q + 2, memory_order_release);
}

static void sizes_read(int *pw, int *ph, float *tw, float *th)
{
    uint32_t a, b;
    for (;;) {
        a = atomic_load_explicit(&s_seq, memory_order_acquire);
        if (a & 1)
            continue;
        *pw = atomic_load_explicit(&s_pw, memory_order_relaxed);
        *ph = atomic_load_explicit(&s_ph, memory_order_relaxed);
        *tw = atomic_load_explicit(&s_ptw, memory_order_relaxed);
        *th = atomic_load_explicit(&s_pth, memory_order_relaxed);
        atomic_thread_fence(memory_order_acquire);
        b = atomic_load_explicit(&s_seq, memory_order_relaxed);
        if (a == b)
            return;
    }
}

/* on the main thread, when the window may be on another display */
static void rate_publish(void)
{
    double hz = 0;
    if (@available(macOS 12.0, *)) {
        NSScreen *on = [s_win screen];
        double most = on ? (double)on.maximumFramesPerSecond : 0;
        /* a laptop's own display is held to 60 in Low Power Mode, and still says 120 */
        if (on && on.minimumRefreshInterval != on.maximumRefreshInterval && most > 60 && [NSProcessInfo processInfo].lowPowerModeEnabled)
            most = 60;
        atomic_store_explicit(&s_rate_hz, most, memory_order_relaxed);
        if (on) {
            atomic_store_explicit(&s_all_w, (int)(on.frame.size.width * on.backingScaleFactor + 0.5), memory_order_relaxed);
            atomic_store_explicit(&s_all_h, (int)(on.frame.size.height * on.backingScaleFactor + 0.5), memory_order_relaxed);
        }
        /* one rate only: a display that varies it shows a picture when it comes */
        if (on && on.minimumRefreshInterval == on.maximumRefreshInterval)
            hz = (double)on.maximumFramesPerSecond;
    }
    atomic_store_explicit(&s_hz, hz, memory_order_relaxed);
}

/* on the main thread, when the view's size or scale changes: the drawable
   kept at the view's size in pixels (one pixel per window pixel), and the
   sizes published for the other threads */
static void layer_publish(void)
{
    CGFloat sc;
    CGSize b, want;
    if (!s_view || !s_layer || !s_win)
        return;
    sc = [s_win backingScaleFactor];
    b = [s_view bounds].size;
    want = CGSizeMake(floor(b.width * sc + 0.5), floor(b.height * sc + 0.5));
    if ([s_layer contentsScale] != sc)
        [s_layer setContentsScale:sc];
    if (want.width >= 1 && want.height >= 1 && !CGSizeEqualToSize([s_layer drawableSize], want))
        [s_layer setDrawableSize:want];
    atomic_store_explicit(&s_scale, sc > 0 ? (float)sc : 1.0f, memory_order_relaxed);
    rate_publish();
    sizes_publish((int)want.width, (int)want.height, (float)b.width, (float)b.height);
    watch_tell();
}

/* on the main thread: whether the screen the window is on can go brighter than its white, and how far it goes now, and the
   screen's own colours on past that white, for a plain layer matched to no colour space (host_metal_layer_wide) */
static void light_look(void)
{
    NSScreen *on = [s_win screen];
    host_light l = { 0, 1, 1 };
    CGColorSpaceRef own, space = NULL;
    s_light_seen = host_ticks_ns();
    if (!on)
        return;                         /* off every screen: as it was */
    if ([on maximumPotentialExtendedDynamicRangeColorComponentValue] > 1.05) {
        l.hdr = 1;
        l.headroom = (float)[on maximumExtendedDynamicRangeColorComponentValue];
        own = [[on colorSpace] CGColorSpace];
        space = own ? CGColorSpaceCreateExtended(own) : NULL;
        if (!space)                     /* a profile of tables goes no further than white: the nearest that does */
            space = CGColorSpaceCreateWithName(kCGColorSpaceExtendedDisplayP3);
    }
    pthread_mutex_lock(&s_light_lock);
    s_light = l;
    if (space && !(s_light_space && CFEqual(space, s_light_space))) {
        CGColorSpaceRelease(s_light_space);
        s_light_space = CGColorSpaceRetain(space);
        if (s_wide && !s_plain_space)
            [s_layer setColorspace:space];
    }
    pthread_mutex_unlock(&s_light_lock);
    CGColorSpaceRelease(space);
}

void host_display_light(host_light *l)
{
    pthread_mutex_lock(&s_light_lock);
    *l = s_light;
    pthread_mutex_unlock(&s_light_lock);
}

/* the layer made to take light above white, or as it was made. The wide one's colours are the plain one's, on past white: its
   colour space (sRGB, as macOS gives it), or with none the screen's own. The same numbers are the same colours in both */
void host_metal_layer_wide(int on)
{
    pthread_mutex_lock(&s_light_lock);
    if (s_layer && on != s_wide) {
        CGColorSpaceRef space;
        if (on) {
            CGColorSpaceRelease(s_plain_space);
            s_plain_space = CGColorSpaceRetain([s_layer colorspace]);
        }
        space = !on ? CGColorSpaceRetain(s_plain_space) : s_plain_space ? CGColorSpaceCreateExtended(s_plain_space) : CGColorSpaceRetain(s_light_space);
        s_wide = on;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        [s_layer setPixelFormat:on ? MTLPixelFormatRGBA16Float : MTLPixelFormatBGRA8Unorm];
        [s_layer setColorspace:space];
        [s_layer setWantsExtendedDynamicRangeContent:on ? YES : NO];
        [CATransaction commit];
        CGColorSpaceRelease(space);
    }
    pthread_mutex_unlock(&s_light_lock);
}

@implementation PortView
- (BOOL)acceptsFirstResponder { return YES; }
- (BOOL)wantsUpdateLayer { return YES; }
- (void)setFrameSize:(NSSize)size
{
    [super setFrameSize:size];
    layer_publish();
}
- (void)viewDidChangeBackingProperties
{
    [super viewDidChangeBackingProperties];
    layer_publish();
}
- (void)keyDown:(NSEvent *)ev
{
    if (!([ev modifierFlags] & NSEventModifierFlagCommand))
        key_event([ev keyCode], 1);
}
- (void)keyUp:(NSEvent *)ev { key_event([ev keyCode], 0); }
- (void)flagsChanged:(NSEvent *)ev
{
    /* a modifier's own key code: down when its flag is now set */
    NSEventModifierFlags f = [ev modifierFlags];
    uint16_t k = [ev keyCode];
    int down = 0;
    switch (k) {
    case 0x38: case 0x3C: down = (f & NSEventModifierFlagShift) != 0; break;
    case 0x3B: case 0x3E: down = (f & NSEventModifierFlagControl) != 0; break;
    case 0x3A: case 0x3D: down = (f & NSEventModifierFlagOption) != 0; break;
    case 0x37: case 0x36: down = (f & NSEventModifierFlagCommand) != 0; break;
    case 0x39: down = (f & NSEventModifierFlagCapsLock) != 0; break;
    default: return;
    }
    key_event(k, down);
}
/* the mouse: where the pointer is in the view (points, from the top
   left), how far it moved, the buttons held. The buttons are kept from
   each button's own press and release, not read from the buttons held when
   the event is handled: a click let go before then (a trackpad's tap, or
   any click quicker than a frame) would read as no press at all. */
static unsigned s_buttons;

static void mouse_event(NSView *v, NSEvent *ev)
{
    s_pointer_moved = host_ticks_ns();
    s_pointer_hidden = 0;
    host_event e;
    NSPoint p = [v convertPoint:[ev locationInWindow] fromView:nil];
    NSInteger n = [ev buttonNumber];
    unsigned bit = n == 0 ? 1u : n == 1 ? 2u : n == 2 ? 4u : 0u;
    switch ([ev type]) {
    case NSEventTypeLeftMouseDown: s_buttons |= 1u; break;
    case NSEventTypeLeftMouseUp: s_buttons &= ~1u; break;
    case NSEventTypeRightMouseDown: s_buttons |= 2u; break;
    case NSEventTypeRightMouseUp: s_buttons &= ~2u; break;
    case NSEventTypeOtherMouseDown: s_buttons |= bit; break;
    case NSEventTypeOtherMouseUp: s_buttons &= ~bit; break;
    default: break;
    }
    memset(&e, 0, sizeof e);
    e.type = HOST_EV_MOUSE;
    e.x = (float)p.x;
    e.y = (float)([v bounds].size.height - p.y);
    if ([ev type] == NSEventTypeMouseMoved || [ev type] == NSEventTypeLeftMouseDragged ||
        [ev type] == NSEventTypeRightMouseDragged || [ev type] == NSEventTypeOtherMouseDragged) {
        e.dx = (float)[ev deltaX];
        e.dy = (float)[ev deltaY];
    }
    e.buttons = (int)s_buttons;
    qpush(&e);
}
- (void)mouseMoved:(NSEvent *)ev { mouse_event(self, ev); }
- (void)mouseDragged:(NSEvent *)ev { mouse_event(self, ev); }
- (void)rightMouseDragged:(NSEvent *)ev { mouse_event(self, ev); }
- (void)otherMouseDragged:(NSEvent *)ev { mouse_event(self, ev); }
- (void)mouseDown:(NSEvent *)ev { mouse_event(self, ev); }
- (void)mouseUp:(NSEvent *)ev { mouse_event(self, ev); }
- (void)rightMouseDown:(NSEvent *)ev { mouse_event(self, ev); }
- (void)rightMouseUp:(NSEvent *)ev { mouse_event(self, ev); }
- (void)otherMouseDown:(NSEvent *)ev { mouse_event(self, ev); }
- (void)otherMouseUp:(NSEvent *)ev { mouse_event(self, ev); }
/* the wheel, in lines: AppKit's deltaY is positive scrolling up, its deltaX
   positive scrolling left */
- (void)scrollWheel:(NSEvent *)ev
{
    host_event e;
    memset(&e, 0, sizeof e);
    e.type = HOST_EV_WHEEL;
    e.dx = -(float)[ev deltaX];
    e.dy = (float)[ev deltaY];
    if (e.dx != 0 || e.dy != 0)
        qpush(&e);
}
@end

/* full screen, the window's own (toggleFullScreen:, as the View menu's):
   s_full which it is or is going to, for any thread, s_open while there is
   a window; on the main thread, s_moving while AppKit moves between the two,
   and s_want what was asked meanwhile (-1 nothing), switched to after it */
static _Atomic int s_full, s_open;
static int s_moving, s_want = -1, s_shown;

int host_full_screen_switch(void) { return atomic_load(&s_open); }
int host_window_full_screen(void) { return atomic_load(&s_full); }

void host_window_set_full_screen(int on)
{
    on = on != 0;
    if (!s_win)
        return;
    atomic_store(&s_full, on);
    if (!s_shown)                       /* switched when shown (host_window_show) */
        return;
    if (s_moving) {
        s_want = on;
        return;
    }
    if ((([s_win styleMask] & NSWindowStyleMaskFullScreen) != 0) != on)
        [s_win toggleFullScreen:nil];
}

/* shown, then full screen when asked before: AppKit's full screen is a
   window's move to a space of its own, which a window not yet on screen
   is not reliably given */
void host_window_show(void)
{
    if (!s_win || s_shown)
        return;
    s_shown = 1;
    if (@available(macOS 12.0, *))
        [[NSNotificationCenter defaultCenter] addObserverForName:NSProcessInfoPowerStateDidChangeNotification object:nil
                                                           queue:[NSOperationQueue mainQueue] usingBlock:^(NSNotification *n) { (void)n; rate_publish(); }];
    [s_win makeKeyAndOrderFront:nil];
    rate_publish();             /* known before the first picture */
    if (!getenv("PORT_NOACTIVATE"))       /* a test run launched in the background stays there */
        [NSApp activateIgnoringOtherApps:YES];
    if (atomic_load(&s_full) && !([s_win styleMask] & NSWindowStyleMaskFullScreen))
        [s_win toggleFullScreen:nil];
}

static void full_screen_moved(int failed, int now)
{
    int w = s_want;
    s_moving = 0;
    s_want = -1;
    if (failed)
        atomic_store(&s_full, now);
    else if (w >= 0)
        host_window_set_full_screen(w);
}

@implementation PortWindowDelegate
- (void)windowWillEnterFullScreen:(NSNotification *)n
{
    (void)n;
    s_moving = 1;
    atomic_store(&s_full, 1);
}
- (void)windowWillExitFullScreen:(NSNotification *)n
{
    (void)n;
    s_moving = 1;
    atomic_store(&s_full, 0);
}
- (void)windowDidEnterFullScreen:(NSNotification *)n { (void)n; full_screen_moved(0, 1); }
- (void)windowDidExitFullScreen:(NSNotification *)n { (void)n; full_screen_moved(0, 0); }
- (void)windowDidFailToEnterFullScreen:(NSWindow *)w { (void)w; full_screen_moved(1, 0); }
- (void)windowDidFailToExitFullScreen:(NSWindow *)w { (void)w; full_screen_moved(1, 1); }
- (BOOL)windowShouldClose:(NSWindow *)w
{
    host_event e;
    (void)w;
    memset(&e, 0, sizeof e);
    e.type = HOST_EV_CLOSE;
    qpush(&e);
    return NO;                /* the game decides */
}
- (void)windowDidBecomeKey:(NSNotification *)n
{
    host_event e;
    (void)n;
    memset(&e, 0, sizeof e);
    e.type = HOST_EV_FOCUS;
    e.down = 1;
    qpush(&e);
}
- (void)windowDidChangeScreen:(NSNotification *)n { (void)n; rate_publish(); }
- (void)windowDidResignKey:(NSNotification *)n
{
    host_event e;
    size_t i;
    (void)n;
    /* keys held when focus leaves go up, or they stay down for good */
    for (i = 0; i < 128; i++)
        if (s_down[i])
            key_event((uint16_t)i, 0);
    s_buttons = 0;                      /* and the mouse's: their releases go elsewhere */
    memset(&e, 0, sizeof e);
    e.type = HOST_EV_FOCUS;
    e.down = 0;
    qpush(&e);
}
@end

static PortWindowDelegate *s_delegate;

int host_window_open(int width, int height, const char *title)
{
    @autoreleasepool {
        NSRect r;
        if (s_win)
            return 1;
        r = NSMakeRect(0, 0, width * 3, height * 3);
        s_win = [[NSWindow alloc] initWithContentRect:r
                                            styleMask:NSWindowStyleMaskTitled | NSWindowStyleMaskClosable |
                                                      NSWindowStyleMaskMiniaturizable | NSWindowStyleMaskResizable
                                              backing:NSBackingStoreBuffered
                                                defer:NO];
        [s_win setTitle:[NSString stringWithUTF8String:title ? title : s_app_title]];
        [s_win setCollectionBehavior:NSWindowCollectionBehaviorFullScreenPrimary];
        s_view = [[PortView alloc] initWithFrame:r];
        /* the view's layer is a Metal layer, for the renderer, which draws with Metal */
        s_layer = [CAMetalLayer layer];
        [s_layer setPixelFormat:MTLPixelFormatBGRA8Unorm];
        [s_layer setFramebufferOnly:NO];       /* the renderer copies its frame in */
        [s_layer setMagnificationFilter:kCAFilterNearest];
        [s_layer setBackgroundColor:CGColorGetConstantColor(kCGColorBlack)];
        [s_view setLayer:s_layer];
        [s_view setWantsLayer:YES];
        [s_win setContentView:s_view];
        s_delegate = [PortWindowDelegate new];
        [s_win setDelegate:s_delegate];
        [s_win center];
        [s_win makeFirstResponder:s_view];
        [s_win setAcceptsMouseMovedEvents:YES];
        s_rgb = CGColorSpaceCreateDeviceRGB();
        layer_publish();
        light_look();
        atomic_store(&s_open, 1);
    }
    return 1;
}

void host_window_close(void)
{
    if (s_win) {
        /* nothing more to draw into: the layer itself is kept, the renderer may still hold it */
        sizes_publish(0, 0, 0.0f, 0.0f);
        atomic_store(&s_open, 0);
        [s_win orderOut:nil];
        s_win = nil;
        s_view = nil;
    }
}

int host_window_visible(void)
{
    return s_win && ([s_win occlusionState] & NSWindowOcclusionStateVisible) != 0;
}

/* the window's CAMetalLayer, for the renderer (Metal); made with the
   window, on the main thread */
CAMetalLayer *host_metal_layer(void) { return s_layer; }

/* the drawable's size in pixels, as the main thread last set it (one pixel
   per window pixel): read from any thread, AppKit touched on none but the main */
void host_metal_layer_fit(int *w, int *h)
{
    float tw, th;
    sizes_read(w, h, &tw, &th);
}

void *host_window_handle(void) { return (__bridge void *)s_layer; }
/* the window lasts until it is closed, after the renderer: nothing to wait for */
int host_windowed(void) { return s_layer != nil; }
void *host_window_take(int *w, int *h)
{
    int a, b;
    host_metal_layer_fit(&a, &b);
    if (w)
        *w = a;
    if (h)
        *h = b;
    return (__bridge void *)s_layer;
}
void host_window_give(void *kept) { (void)kept; }
void host_window_watch(void (*changed)(void)) { atomic_store(&s_watch, changed); }
void host_window_pixels(int *w, int *h) { host_metal_layer_fit(w, h); }
void host_window_sizes(int *pw, int *ph, float *tw, float *th) { sizes_read(pw, ph, tw, th); }
float host_display_scale(void) { return atomic_load_explicit(&s_scale, memory_order_relaxed); }
double host_display_hz(void) { return atomic_load_explicit(&s_hz, memory_order_relaxed); }
double host_display_rate(void) { return atomic_load_explicit(&s_rate_hz, memory_order_relaxed); }
void host_display_pixels(int *w, int *h)
{
    *w = atomic_load_explicit(&s_all_w, memory_order_relaxed);
    *h = atomic_load_explicit(&s_all_h, memory_order_relaxed);
}
int host_phone(void) { return 0; }

void host_window_points(float *w, float *h)
{
    int pw, ph;
    sizes_read(&pw, &ph, w, h);
}

int host_poll_event(host_event *ev, uint32_t wait_ms)
{
    @autoreleasepool {
        NSDate *until = wait_ms == 0 ? [NSDate distantPast]
                      : wait_ms == 0xFFFFFFFFu ? [NSDate distantFuture]
                      : [NSDate dateWithTimeIntervalSinceNow:wait_ms / 1000.0];
        while (s_qh == s_qt) {
            NSEvent *e = [NSApp nextEventMatchingMask:NSEventMaskAny untilDate:until
                                               inMode:NSDefaultRunLoopMode dequeue:YES];
            if (!e)
                break;
            [NSApp sendEvent:e];
            until = [NSDate distantPast];      /* the rest of what is queued, no more waiting */
        }
    }
    if (s_win && host_ticks_ns() - s_light_seen > 250000000ull)
        light_look();
    /* still long enough, this program in front, and the pointer over its window: hidden until it moves (the system's own rule) */
    if (s_win && !s_pointer_hidden && host_ticks_ns() - s_pointer_moved > POINTER_IDLE_NS && [NSApp isActive] &&
        NSPointInRect([NSEvent mouseLocation], [s_win frame])) {
        [NSCursor setHiddenUntilMouseMoves:YES];
        s_pointer_hidden = 1;
    }
    if (s_qh == s_qt)
        return 0;
    *ev = s_q[s_qh];
    s_qh = (s_qh + 1) % QMAX;
    return 1;
}

void host_message_box(const char *text, const char *caption)
{
    @autoreleasepool {
        NSAlert *a = [NSAlert new];
        [a setMessageText:[NSString stringWithUTF8String:caption ? caption : s_app_title]];
        [a setInformativeText:[NSString stringWithUTF8String:text ? text : ""]];
        [a runModal];
    }
}

/* ---- audio out: an output unit pulling the game's mixer --------------------------- */
static AudioComponentInstance s_unit;
static host_audio_fn s_afn;
static void *s_auser;

static OSStatus render(void *ref, AudioUnitRenderActionFlags *flags, const AudioTimeStamp *ts,
                       UInt32 bus, UInt32 frames, AudioBufferList *io)
{
    (void)ref; (void)flags; (void)ts; (void)bus;
    if (s_afn)
        s_afn((float *)io->mBuffers[0].mData, (int)frames, s_auser);
    else
        memset(io->mBuffers[0].mData, 0, io->mBuffers[0].mDataByteSize);
    return noErr;
}

int host_audio_open(int rate, host_audio_fn fn, void *user)
{
    AudioComponentDescription desc = { kAudioUnitType_Output, kAudioUnitSubType_DefaultOutput,
                                       kAudioUnitManufacturer_Apple, 0, 0 };
    AudioStreamBasicDescription fmt;
    AURenderCallbackStruct cb = { render, NULL };
    AudioComponent comp;
    if (s_unit)
        return 1;
    comp = AudioComponentFindNext(NULL, &desc);
    if (!comp || AudioComponentInstanceNew(comp, &s_unit) != noErr)
        return 0;
    memset(&fmt, 0, sizeof fmt);
    fmt.mSampleRate = rate;
    fmt.mFormatID = kAudioFormatLinearPCM;
    fmt.mFormatFlags = kAudioFormatFlagIsFloat | kAudioFormatFlagIsPacked;
    fmt.mFramesPerPacket = 1;
    fmt.mChannelsPerFrame = 2;
    fmt.mBitsPerChannel = 32;
    fmt.mBytesPerFrame = 8;
    fmt.mBytesPerPacket = 8;
    s_afn = fn;
    s_auser = user;
    if (AudioUnitSetProperty(s_unit, kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, 0,
                             &fmt, sizeof fmt) != noErr ||
        AudioUnitSetProperty(s_unit, kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, 0,
                             &cb, sizeof cb) != noErr ||
        AudioUnitInitialize(s_unit) != noErr || AudioOutputUnitStart(s_unit) != noErr) {
        AudioComponentInstanceDispose(s_unit);
        s_unit = NULL;
        return 0;
    }
    return 1;
}

void host_audio_close(void)
{
    if (s_unit) {
        AudioOutputUnitStop(s_unit);
        AudioUnitUninitialize(s_unit);
        AudioComponentInstanceDispose(s_unit);
        s_unit = NULL;
    }
}
void host_audio_hold(int on) { (void)on; }

/* ---- game controllers ------------------------------------------------------------- */
/* the controller's family, product and its buttons' own names (as the
   controller shows them: "A", "Cross", "L1"), by host_pad's bits */
static void host_pad_identify(GCController *c, GCExtendedGamepad *g, host_pad *o)
{
    NSString *cat = c.productCategory ? c.productCategory : @"";
    GCControllerElement *el[16] = { g.buttonA, g.buttonB, g.buttonX, g.buttonY, g.leftShoulder, g.rightShoulder,
                                    g.buttonOptions, g.buttonMenu, g.leftThumbstickButton, g.rightThumbstickButton,
                                    g.leftTrigger, g.rightTrigger, g.dpad.up, g.dpad.right, g.dpad.down, g.dpad.left };
    int i;
    if ([cat rangeOfString:@"Xbox"].location != NSNotFound)
        o->style = HOST_PAD_XBOX;
    else if ([cat rangeOfString:@"DualShock"].location != NSNotFound ||
             [cat rangeOfString:@"DualSense"].location != NSNotFound ||
             [cat rangeOfString:@"PlayStation"].location != NSNotFound)
        o->style = HOST_PAD_PLAYSTATION;
    else if ([cat rangeOfString:@"Switch"].location != NSNotFound ||
             [cat rangeOfString:@"Joy-Con"].location != NSNotFound ||
             [cat rangeOfString:@"Nintendo"].location != NSNotFound)
        o->style = HOST_PAD_NINTENDO;
    snprintf(o->name, sizeof o->name, "%s", [(c.vendorName ? c.vendorName : cat) UTF8String]);
    for (i = 0; i < 16; i++)
        if (el[i] && el[i].localizedName)
            snprintf(o->label[i], sizeof o->label[i], "%s", [el[i].localizedName UTF8String]);
}

#define PAD_SLOTS 8
/* a controller keeps its index from when it is first seen until it disconnects:
   GCController.controllers has no stable order, so indices are not taken from
   it. A newly seen controller takes the first free index. */
static GCController *host_pad_slot(int index)
{
    static GCController *slots[PAD_SLOTS];
    int k;
    @synchronized([GCController class]) {
        NSArray<GCController *> *all = GCController.controllers;
        for (k = 0; k < PAD_SLOTS; k++)
            if (slots[k] && ![all containsObject:slots[k]])
                slots[k] = nil;
        for (GCController *c in all) {
            int have = 0, free_k = -1;
            if (!c.extendedGamepad)
                continue;
            for (k = 0; k < PAD_SLOTS; k++) {
                if (slots[k] == c)
                    have = 1;
                else if (!slots[k] && free_k < 0)
                    free_k = k;
            }
            if (!have && free_k >= 0)
                slots[free_k] = c;
        }
        return slots[index];
    }
}

/* any controller macOS knows (Xbox, PlayStation, MFi, Switch Pro) through
 * GameController.framework, with a full gamepad profile, each at the
 * index it first appeared at. One plugged in while the game runs is picked up at the
 * next read. */
int host_pad_read(int index, host_pad *o)
{
    @autoreleasepool {
        GCController *c = nil;
        GCExtendedGamepad *g;
        unsigned b = 0;
        memset(o, 0, sizeof *o);
        if (index < 0 || index >= PAD_SLOTS)
            return 0;
        c = host_pad_slot(index);
        if (!c || !(g = c.extendedGamepad))
            return 0;
        host_pad_identify(c, g, o);
        o->x = g.leftThumbstick.xAxis.value;
        o->y = -g.leftThumbstick.yAxis.value;
        o->rx = g.rightThumbstick.xAxis.value;
        o->ry = -g.rightThumbstick.yAxis.value;
        o->lt = g.leftTrigger.value;
        o->rt = g.rightTrigger.value;
        if (g.buttonA.pressed) b |= 1u << 0;
        if (g.buttonB.pressed) b |= 1u << 1;
        if (g.buttonX.pressed) b |= 1u << 2;
        if (g.buttonY.pressed) b |= 1u << 3;
        if (g.leftShoulder.pressed) b |= 1u << 4;
        if (g.rightShoulder.pressed) b |= 1u << 5;
        if (g.buttonOptions.pressed) b |= 1u << 6;
        if (g.buttonMenu.pressed) b |= 1u << 7;
        if (g.leftThumbstickButton.pressed) b |= 1u << 8;
        if (g.rightThumbstickButton.pressed) b |= 1u << 9;
        if (g.leftTrigger.value > 0.5f) b |= 1u << 10;
        if (g.rightTrigger.value > 0.5f) b |= 1u << 11;
        if (g.dpad.up.pressed) b |= 1u << 12;
        if (g.dpad.right.pressed) b |= 1u << 13;
        if (g.dpad.down.pressed) b |= 1u << 14;
        if (g.dpad.left.pressed) b |= 1u << 15;
        o->buttons = b;
        return 1;
    }
}

void host_safe_area(float *l, float *t, float *r, float *b) { *l = *t = *r = *b = 0; }

void host_text_input(int on) { (void)on; }
void host_knock(float strength) { (void)strength; }

int host_keyboard_attached(void) { return 1; }
