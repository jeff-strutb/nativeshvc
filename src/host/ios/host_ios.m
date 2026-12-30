/* host_ios.m: the iOS host -- the app, a full-screen view that shows the
 * frames, touches, the keyboard and game controllers, sound out.
 * The counterpart of host/macos/host_macos.m; host/posix under it supplies
 * time and files.
 *
 * UIKit keeps the main thread, so the game's main (its own main, named
 * nshvc_game_main by the build: CMakeLists.txt) runs on a thread of its
 * own, started when the scene first becomes active; it calls nshvc_run, and
 * is the engine's system thread. What UIKit reports reaches that thread
 * through a locked event queue that host_poll_event drains. When the app
 * leaves the foreground, that thread is held inside host_poll_event, and
 * the renderer inside host_window_take, until it comes back: iOS allows no
 * GPU work in the background. The engine's game thread runs on.
 *
 * Frames are drawn by the renderer (render/metal) into the view's
 * CAMetalLayer (host_metal_layer), one drawable pixel per screen pixel. A
 * display link that draws nothing asks for up to 120 Hz on a ProMotion
 * display (the refresh rate, below).
 *
 *   touch     every touch, as it lands, moves and lifts (HOST_EV_TOUCH):
 *             what it means is the game's; the view's safe area
 *             (host_safe_area)
 *   keys      a hardware keyboard's HID usage, as a Win32 virtual key; with
 *             none attached, the system's keyboard while the game asks for
 *             text (host_text_input), each typed character a key where it has
 *             one, and itself (HOST_EV_TYPED)
 *   sound     a RemoteIO output unit pulling the game's mixer
 *   pads      GameController.framework, as on macOS
 *
 * PORT_SAVEDIR names the save folder (default the app's Application
 * Support/<app>); PORT_INPUTLOG=1 reports each key event on stderr (input
 * checks).
 */
#import <UIKit/UIKit.h>
#import <QuartzCore/QuartzCore.h>
#import <Metal/Metal.h>
#import <AVFoundation/AVFoundation.h>
#import <AudioToolbox/AudioToolbox.h>
#import <GameController/GameController.h>
#include <os/lock.h>
#include <pthread.h>
#include <stdatomic.h>
#include <unistd.h>

#include "host.h"

/* the game's main, renamed by the build (on iOS the host keeps main and
   runs the game's on a thread of its own) */
int nshvc_game_main(int argc, char **argv);
static void host_audio_resume(void);

static char s_save[1024];
static const char *s_app_dir = "Game", *s_app_title = "Game";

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
        e = getenv("PORT_SAVEDIR");
        if (e) {
            snprintf(s_save, sizeof s_save, "%s", e);
        } else {
            NSString *base = [NSSearchPathForDirectoriesInDomains(NSApplicationSupportDirectory,
                                                                 NSUserDomainMask, YES) firstObject];
            snprintf(s_save, sizeof s_save, "%s/%s", base ? [base fileSystemRepresentation] : ".", s_app_dir);
        }
        /* (a new app's container has no Application Support yet) */
        [[NSFileManager defaultManager] createDirectoryAtPath:[NSString stringWithUTF8String:s_save]
                                  withIntermediateDirectories:YES attributes:nil error:NULL];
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
/* (6.12) the app's container is the only place an iOS app may write: nothing to choose */
void host_set_save_in_game_folder(int on) { (void)on; }
int host_save_in_game_folder(void) { return 0; }

/* ---- the event queue UIKit fills and host_poll_event drains ----------------------- */
#define QMAX 256
static host_event s_q[QMAX];
static int s_qh, s_qt;
static os_unfair_lock s_qlock = OS_UNFAIR_LOCK_INIT;
/* by virtual key: how many sources hold it, so one letting go of a key
   another holds sends nothing */
static uint8_t s_held[256];

static void qpush(const host_event *e)
{
    int n;
    os_unfair_lock_lock(&s_qlock);
    n = (s_qt + 1) % QMAX;
    if (n != s_qh) {
        s_q[s_qt] = *e;
        s_qt = n;
    }
    os_unfair_lock_unlock(&s_qlock);
}

/* (main thread) */
static void key_event(int vk, int down)
{
    host_event e;
    if (vk <= 0 || vk >= 256)
        return;
    if (down ? s_held[vk]++ != 0 : s_held[vk] == 0 || --s_held[vk] != 0)
        return;
    memset(&e, 0, sizeof e);
    e.type = HOST_EV_KEY;
    e.vk = vk;
    e.down = down;
    qpush(&e);
    if (getenv("PORT_INPUTLOG"))
        fprintf(stderr, "input: key %02X %s\n", vk, down ? "down" : "up");
}

/* ---- keys: a hardware keyboard's HID usage -> Win32 virtual key ------------------- */
static int hid_vk(long u)
{
    static const struct { uint8_t hid, vk; } k[] = {
        { 0x28, 0x0D }, { 0x58, 0x0D }, { 0x29, 0x1B }, { 0x2A, 0x08 }, { 0x2B, 0x09 }, { 0x2C, 0x20 },
        { 0x4F, 0x27 }, { 0x50, 0x25 }, { 0x51, 0x28 }, { 0x52, 0x26 },
        { 0xE1, 0x10 }, { 0xE5, 0x10 }, { 0xE0, 0x11 }, { 0xE4, 0x11 }, { 0xE2, 0x12 }, { 0xE6, 0x12 },
        { 0x35, 0xC0 }, { 0x2D, 0xBD }, { 0x2E, 0xBB }, { 0x2F, 0xDB }, { 0x30, 0xDD }, { 0x31, 0xDC },
        { 0x33, 0xBA }, { 0x34, 0xDE }, { 0x36, 0xBC }, { 0x37, 0xBE }, { 0x38, 0xBF },
        { 0x4A, 0x24 }, { 0x4B, 0x21 }, { 0x4D, 0x23 }, { 0x4E, 0x22 }, { 0x49, 0x2D }, { 0x4C, 0x2E },
        { 0x39, 0x14 }, { 0xE3, 0x5B }, { 0xE7, 0x5C }, { 0x53, 0x90 }, { 0x54, 0x6F }, { 0x55, 0x6A },
        { 0x56, 0x6D }, { 0x57, 0x6B }, { 0x62, 0x60 }, { 0x63, 0x6E },
    };
    size_t i;
    if (u >= 0x04 && u <= 0x1D)
        return 'A' + (int)(u - 0x04);
    if (u >= 0x1E && u <= 0x26)
        return '1' + (int)(u - 0x1E);
    if (u == 0x27)
        return '0';
    if (u >= 0x3A && u <= 0x45)
        return 0x70 + (int)(u - 0x3A);
    if (u >= 0x68 && u <= 0x73)                 /* F13-F24 */
        return 0x7C + (int)(u - 0x68);
    if (u >= 0x59 && u <= 0x61)                 /* the keypad's 1-9 */
        return 0x61 + (int)(u - 0x59);
    for (i = 0; i < sizeof k / sizeof k[0]; i++)
        if (k[i].hid == u)
            return k[i].vk;
    return 0;
}

static uint8_t s_kb[256];            /* by HID usage: held */

static void kb_event(long u, int down)
{
    if (u < 0 || u >= 256 || s_kb[u] == down)
        return;
    s_kb[u] = (uint8_t)down;
    key_event(hid_vk(u), down);
}

/* ---- text entry: the system's keyboard (host_text_input) -------------------------- */
/* A view of no size that takes text: the first responder while text entry
   is on and no hardware keyboard is attached, so the system shows its
   keyboard; what is typed goes to the game as keys, each down then up, and
   as the characters themselves, which signs are alone. A
   hardware keyboard's keys come through the view controller's presses, as
   always, so with one attached the view stays out of the way. */
static _Atomic int s_text_on, s_hwkb;

/* a typed character's virtual key, 0 for one sent only as itself */
static int text_vk(unichar c)
{
    if (c >= 'a' && c <= 'z')
        return 'A' + (c - 'a');
    if ((c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9'))
        return c;
    if (c == ' ')
        return 0x20;
    if (c == '\n' || c == '\r')
        return 0x0D;
    return 0;
}

static void text_key(int vk)
{
    key_event(vk, 1);
    key_event(vk, 0);
}

static void text_character(int c)
{
    host_event e;
    memset(&e, 0, sizeof e);
    e.type = HOST_EV_TYPED;
    e.vk = c;
    qpush(&e);
}

@interface PortText : UIView <UIKeyInput>
@end

@implementation PortText
- (BOOL)canBecomeFirstResponder { return YES; }
- (BOOL)hasText { return YES; }     /* Backspace is always sent */
- (void)insertText:(NSString *)text
{
    NSUInteger i;
    for (i = 0; i < text.length; i++) {
        unichar c = [text characterAtIndex:i];
        int vk = text_vk(c);
        if (vk)
            text_key(vk);
        if (vk == 0x0D)
            text_character(vk);
        else if (c >= ' ' && c <= '~')
            text_character(c);
    }
}
- (void)deleteBackward
{
    text_key(0x08);
    text_character(0x08);
}
- (UIKeyboardType)keyboardType { return UIKeyboardTypeASCIICapable; }
- (UITextAutocorrectionType)autocorrectionType { return UITextAutocorrectionTypeNo; }
- (UITextAutocapitalizationType)autocapitalizationType { return UITextAutocapitalizationTypeNone; }
- (UITextSpellCheckingType)spellCheckingType { return UITextSpellCheckingTypeNo; }
- (UITextSmartQuotesType)smartQuotesType { return UITextSmartQuotesTypeNo; }
- (UITextSmartDashesType)smartDashesType { return UITextSmartDashesTypeNo; }
- (UIReturnKeyType)returnKeyType { return UIReturnKeyDone; }
@end

static PortText *s_text;
static UIViewController *s_vc;

/* (main thread) the keyboard shown while text entry is on and no hardware
   keyboard is attached, else the view controller first again (a hardware
   keyboard's presses) */
static void text_update(void)
{
    if (!s_text || !s_vc)
        return;
    if (atomic_load(&s_text_on) && !atomic_load(&s_hwkb)) {
        if (!s_text.isFirstResponder)
            [s_text becomeFirstResponder];
    } else if (s_text.isFirstResponder) {
        [s_text resignFirstResponder];
        [s_vc becomeFirstResponder];
    }
}

void host_text_input(int on)
{
    atomic_store(&s_text_on, on != 0);
    dispatch_async(dispatch_get_main_queue(), ^{ text_update(); });
}

/* the system plays it only on an iPhone, and not where its owner has turned System Haptics off */
void host_knock(float strength)
{
    dispatch_async(dispatch_get_main_queue(), ^{
        static UIImpactFeedbackGenerator *knocks;
        if (knocks == nil)
            knocks = [[UIImpactFeedbackGenerator alloc] initWithStyle:UIImpactFeedbackStyleHeavy];
        [knocks impactOccurredWithIntensity:strength];
        [knocks prepare];
    });
}

int host_keyboard_attached(void) { return atomic_load(&s_hwkb); }
/* the app's window is the system's to size: full screen, not switched */
int host_full_screen_switch(void) { return 0; }
int host_window_full_screen(void) { return 1; }
void host_window_set_full_screen(int on) { (void)on; }
void host_window_show(void) {}

/* ---- touch: every touch to the game (HOST_EV_TOUCH), in points ------------------- */
/* What a touch means is the game's (nshvc_input's touches): the host only
   says where each finger is, as it lands, moves and lifts. A touch's id is
   small and stays its own while it lasts. */
static _Atomic float s_safe[4];             /* the view's safe area: left, top, right, bottom */

void host_safe_area(float *l, float *t, float *r, float *b)
{
    *l = atomic_load(&s_safe[0]);
    *t = atomic_load(&s_safe[1]);
    *r = atomic_load(&s_safe[2]);
    *b = atomic_load(&s_safe[3]);
}

@interface PortTouch : UIView
- (void)reset;
@end

@implementation PortTouch {
    NSMutableDictionary<NSValue *, NSNumber *> *_ids;   /* touch -> its id */
}

- (instancetype)initWithFrame:(CGRect)f
{
    if (!(self = [super initWithFrame:f]))
        return nil;
    self.multipleTouchEnabled = YES;
    self.backgroundColor = UIColor.clearColor;
    _ids = [NSMutableDictionary new];
    return self;
}

- (void)layoutSubviews
{
    UIEdgeInsets s = self.safeAreaInsets;
    [super layoutSubviews];
    atomic_store(&s_safe[0], (float)s.left);
    atomic_store(&s_safe[1], (float)s.top);
    atomic_store(&s_safe[2], (float)s.right);
    atomic_store(&s_safe[3], (float)s.bottom);
}

- (int)idFor:(UITouch *)t
{
    NSValue *k = [NSValue valueWithNonretainedObject:t];
    NSNumber *n = _ids[k];
    int i = 0;
    if (n)
        return n.intValue;
    for (;;) {
        BOOL used = NO;
        for (NSNumber *v in _ids.allValues)
            if (v.intValue == i)
                used = YES;
        if (!used)
            break;
        i++;
    }
    _ids[k] = @(i);
    return i;
}

- (void)send:(NSSet<UITouch *> *)touches phase:(int)phase
{
    for (UITouch *t in touches) {
        CGPoint p = [t locationInView:self];
        host_event e;
        memset(&e, 0, sizeof e);
        e.type = HOST_EV_TOUCH;
        e.id = [self idFor:t];
        e.phase = phase;
        e.x = (float)p.x;
        e.y = (float)p.y;
        qpush(&e);
        if (phase == 2)
            [_ids removeObjectForKey:[NSValue valueWithNonretainedObject:t]];
    }
}

- (void)touchesBegan:(NSSet<UITouch *> *)t withEvent:(UIEvent *)ev { (void)ev; [self send:t phase:0]; }
- (void)touchesMoved:(NSSet<UITouch *> *)t withEvent:(UIEvent *)ev { (void)ev; [self send:t phase:1]; }
- (void)touchesEnded:(NSSet<UITouch *> *)t withEvent:(UIEvent *)ev { (void)ev; [self send:t phase:2]; }
- (void)touchesCancelled:(NSSet<UITouch *> *)t withEvent:(UIEvent *)ev { (void)ev; [self send:t phase:2]; }

/* the app leaves the foreground: every touch lifted */
- (void)reset
{
    for (NSValue *k in _ids.allKeys) {
        host_event e;
        memset(&e, 0, sizeof e);
        e.type = HOST_EV_TOUCH;
        e.id = _ids[k].intValue;
        e.phase = 2;
        qpush(&e);
    }
    [_ids removeAllObjects];
}
@end

/* ---- the view ------------------------------------------------------------------------ */
@interface PortView : UIView
@end

static PortView *s_view;
static PortTouch *s_controls;
static CAMetalLayer *s_layer;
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
static _Atomic float s_scale = 1;     /* the view's contentScaleFactor, published with the sizes */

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

@implementation PortView
+ (Class)layerClass { return [CAMetalLayer class]; }

- (void)layoutSubviews
{
    CGFloat sc = self.window.windowScene.screen.nativeScale ?: 1;
    CGSize b = self.bounds.size, want = CGSizeMake(floor(b.width * sc + 0.5), floor(b.height * sc + 0.5));
    [super layoutSubviews];
    self.contentScaleFactor = sc;
    atomic_store_explicit(&s_scale, (float)self.contentScaleFactor, memory_order_relaxed);
    if (want.width >= 1 && want.height >= 1 && !CGSizeEqualToSize(s_layer.drawableSize, want))
        s_layer.drawableSize = want;
    sizes_publish((int)want.width, (int)want.height, (float)b.width, (float)b.height);
    watch_tell();
}
@end

@interface PortViewController : UIViewController
@end

@implementation PortViewController
- (void)loadView
{
    s_view = [[PortView alloc] initWithFrame:CGRectZero];
    s_view.backgroundColor = [UIColor blackColor];
    s_layer = (CAMetalLayer *)s_view.layer;
    s_layer.pixelFormat = MTLPixelFormatBGRA8Unorm;
    s_layer.framebufferOnly = YES;    /* drawn into and shown, never read: so the GPU can keep it compressed, and the display read less */
    s_layer.magnificationFilter = kCAFilterNearest;
    s_layer.opaque = YES;
    s_controls = [[PortTouch alloc] initWithFrame:CGRectZero];
    s_controls.autoresizingMask = UIViewAutoresizingFlexibleWidth | UIViewAutoresizingFlexibleHeight;
    [s_view addSubview:s_controls];
    s_text = [[PortText alloc] initWithFrame:CGRectMake(0, 0, 1, 1)];
    s_text.alpha = 0;
    [s_view addSubview:s_text];
    s_vc = self;
    atomic_store(&s_hwkb, GCKeyboard.coalescedKeyboard != nil);
    [[NSNotificationCenter defaultCenter] addObserverForName:GCKeyboardDidConnectNotification object:nil
                                                       queue:[NSOperationQueue mainQueue]
                                                  usingBlock:^(NSNotification *n) {
                                                      (void)n;
                                                      atomic_store(&s_hwkb, 1);
                                                      text_update();
                                                  }];
    [[NSNotificationCenter defaultCenter] addObserverForName:GCKeyboardDidDisconnectNotification object:nil
                                                       queue:[NSOperationQueue mainQueue]
                                                  usingBlock:^(NSNotification *n) {
                                                      (void)n;
                                                      atomic_store(&s_hwkb, GCKeyboard.coalescedKeyboard != nil);
                                                      text_update();
                                                  }];
    self.view = s_view;
}
- (void)viewDidLayoutSubviews
{
    [super viewDidLayoutSubviews];
    s_controls.frame = s_view.bounds;
}
- (BOOL)prefersStatusBarHidden { return YES; }
- (BOOL)prefersHomeIndicatorAutoHidden { return YES; }
- (UIRectEdge)preferredScreenEdgesDeferringSystemGestures { return UIRectEdgeAll; }
/* the ways the app's Info.plist lists (UISupportedInterfaceOrientations), as the system takes only those of these; with none listed, on its side */
- (UIInterfaceOrientationMask)supportedInterfaceOrientations
{
    return [NSBundle.mainBundle objectForInfoDictionaryKey:@"UISupportedInterfaceOrientations"] ? UIInterfaceOrientationMaskAll
                                                                                                : UIInterfaceOrientationMaskLandscape;
}
- (BOOL)canBecomeFirstResponder { return YES; }
- (void)viewDidAppear:(BOOL)animated
{
    [super viewDidAppear:animated];
    [self becomeFirstResponder];
    text_update();
}
- (void)pressesBegan:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)ev
{
    int any = 0;
    for (UIPress *p in presses)
        if (p.key) {
            kb_event((long)p.key.keyCode, 1);
            any = 1;
        }
    if (!any)
        [super pressesBegan:presses withEvent:ev];
}
- (void)pressesEnded:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)ev
{
    int any = 0;
    for (UIPress *p in presses)
        if (p.key) {
            kb_event((long)p.key.keyCode, 0);
            any = 1;
        }
    if (!any)
        [super pressesEnded:presses withEvent:ev];
}
- (void)pressesCancelled:(NSSet<UIPress *> *)presses withEvent:(UIPressesEvent *)ev
{
    [self pressesEnded:presses withEvent:ev];
}
@end

/* ---- the foreground: the game thread held while the app is away ------------------- */
static _Atomic int s_active;
static pthread_mutex_t s_pm = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t s_pc = PTHREAD_COND_INITIALIZER;
static int s_parked, s_started, s_taken;    /* s_taken: how many of the renderer's threads are drawing with the layer */

static void focus_event(int down)
{
    host_event e;
    memset(&e, 0, sizeof e);
    e.type = HOST_EV_FOCUS;
    e.down = down;
    qpush(&e);
}

static void *game_thread(void *p)
{
    static char name[] = "game";
    char *argv[] = { name, NULL };
    (void)p;
    exit(nshvc_game_main(1, argv));
}

/* ---- the refresh rate: up to 120 Hz on a ProMotion display ---------------------------- */
/* Core Animation picks a ProMotion display's refresh rate from the rates the app's display
   links and animations ask for; asked for none, it shows the app at 60 Hz at most (Apple,
   "Optimizing iPhone and iPad apps to support ProMotion displays"). The pictures are drawn
   and paced on the render thread, by the layer's drawables (render/metal); this display link
   draws nothing, it asks for Apple's range for a full-motion game, 80 to 120 Hz,
   preferring 120, and looks now and then at how bright the display can go. An iPhone also needs CADisableMinimumFrameDurationOnPhone in Info.plist
   (nshvc_game writes it). Asked only while the app is active; the system still lowers the
   rate in Low Power Mode or when the device is hot. (main thread) */
static _Atomic double s_rate_hz;        /* host_display_rate: what the display is at, by the last tick */
@interface PortRate : NSObject
- (void)tick:(CADisplayLink *)link;
@end

static void light_look(void);
@implementation PortRate
- (void)tick:(CADisplayLink *)link
{
    static int n;
    const double each = link.targetTimestamp - link.timestamp;
    if (each > 0)
        atomic_store(&s_rate_hz, 1.0 / each);
    if (n++ % 30 == 0)
        light_look();
}
@end

static CADisplayLink *s_rate;

static void rate_ask(int on)
{
    if (!s_rate && on) {
        s_rate = [CADisplayLink displayLinkWithTarget:[PortRate new] selector:@selector(tick:)];
        if (@available(iOS 15.0, *))
            s_rate.preferredFrameRateRange = CAFrameRateRangeMake(80, 120, 120);
        [s_rate addToRunLoop:[NSRunLoop mainRunLoop] forMode:NSRunLoopCommonModes];
    }
    if (s_rate)
        s_rate.paused = !on;
}

static void app_active(void)
{
    rate_ask(1);
    pthread_mutex_lock(&s_pm);
    atomic_store(&s_active, 1);
    pthread_cond_broadcast(&s_pc);
    pthread_mutex_unlock(&s_pm);
    watch_tell();
    focus_event(1);
    if (!s_started) {
        pthread_attr_t a;
        pthread_t t;
        s_started = 1;
        pthread_attr_init(&a);
        pthread_attr_setstacksize(&a, 16u << 20);   /* the main thread's room, and more */
        pthread_create(&t, &a, game_thread, NULL);
        pthread_attr_destroy(&a);
    }
}

static void app_inactive(void)
{
    struct timespec until;
    int i;
    rate_ask(0);
    /* keys held go up, or they stay down for good */
    [s_controls reset];
    for (i = 0; i < 256; i++)
        kb_event(i, 0);
    focus_event(0);
    pthread_mutex_lock(&s_pm);
    atomic_store(&s_active, 0);
    /* the game thread parks at its next poll, within a frame, and a frame
       the renderer is drawing is finished; a stuck one is not waited for long */
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += 500000000L;
    if (until.tv_nsec >= 1000000000L) {
        until.tv_sec++;
        until.tv_nsec -= 1000000000L;
    }
    while ((s_started && !s_parked) || s_taken)
        if (pthread_cond_timedwait(&s_pc, &s_pm, &until))
            break;
    pthread_mutex_unlock(&s_pm);
    watch_tell();
}

/* ---- the app and its scene ------------------------------------------------------------ */
@interface PortSceneDelegate : UIResponder <UIWindowSceneDelegate>
@property (strong, nonatomic) UIWindow *window;
@end

@implementation PortSceneDelegate
- (void)scene:(UIScene *)scene willConnectToSession:(UISceneSession *)session options:(UISceneConnectionOptions *)opt
{
    (void)session;
    (void)opt;
    self.window = [[UIWindow alloc] initWithWindowScene:(UIWindowScene *)scene];
    self.window.rootViewController = [PortViewController new];
    self.window.backgroundColor = [UIColor blackColor];
    [self.window makeKeyAndVisible];
}
- (void)sceneDidBecomeActive:(UIScene *)scene
{
    (void)scene;
    app_active();
    host_audio_resume();
}
- (void)sceneWillResignActive:(UIScene *)scene
{
    (void)scene;
    app_inactive();
}
@end

@interface PortAppDelegate : UIResponder <UIApplicationDelegate>
@end

@implementation PortAppDelegate
- (UISceneConfiguration *)application:(UIApplication *)app
    configurationForConnectingSceneSession:(UISceneSession *)session
                                   options:(UISceneConnectionOptions *)opt
{
    UISceneConfiguration *c = [[UISceneConfiguration alloc] initWithName:@"Default" sessionRole:session.role];
    (void)app;
    (void)opt;
    c.delegateClass = [PortSceneDelegate class];
    return c;
}
@end

int main(int argc, char **argv)
{
    @autoreleasepool {
        return UIApplicationMain(argc, argv, nil, NSStringFromClass([PortAppDelegate class]));
    }
}

/* ---- the window, from the game thread ------------------------------------------------ */
/* the scene made the view before the game thread started */
int host_window_open(int width, int height, const char *title)
{
    (void)width;
    (void)height;
    (void)title;
    return s_layer != nil;
}

void host_window_close(void) {}

int host_window_visible(void) { return s_layer && atomic_load(&s_active); }

/* the view's CAMetalLayer, for render/metal; its drawable is kept at the
   view's size in pixels on the main thread (PortView's layoutSubviews) */
CAMetalLayer *host_metal_layer(void) { return s_layer; }

void host_metal_layer_fit(int *w, int *h)
{
    float tw, th;
    sizes_read(w, h, &tw, &th);
}

void *host_window_handle(void) { return (__bridge void *)s_layer; }

/* the layer, for the frame being drawn. iOS lets no GPU work run in the
   background, so while the app is away the renderer waits here, as the game
   thread does at its poll; going away waits for the frame in hand */
int host_windowed(void) { return s_layer != nil; }
void *host_window_take(int *w, int *h)
{
    void *l;
    int a, b;
    pthread_mutex_lock(&s_pm);
    while (!atomic_load(&s_active))
        pthread_cond_wait(&s_pc, &s_pm);
    l = (__bridge void *)s_layer;
    s_taken++;
    pthread_mutex_unlock(&s_pm);
    host_metal_layer_fit(&a, &b);
    if (w)
        *w = a;
    if (h)
        *h = b;
    return l;
}
void host_window_watch(void (*changed)(void)) { atomic_store(&s_watch, changed); }

void host_window_give(void *kept)
{
    (void)kept;                         /* the layer is the view's for good: nothing to let go of it */
    pthread_mutex_lock(&s_pm);
    s_taken--;
    pthread_cond_broadcast(&s_pc);
    pthread_mutex_unlock(&s_pm);
}
void host_window_pixels(int *w, int *h) { host_metal_layer_fit(w, h); }
void host_window_sizes(int *pw, int *ph, float *tw, float *th) { sizes_read(pw, ph, tw, th); }
float host_display_scale(void) { return atomic_load_explicit(&s_scale, memory_order_relaxed); }
double host_display_hz(void) { return 0; }
double host_display_rate(void) { return atomic_load(&s_rate_hz); }

/* the display's light, looked at on the main thread (PortRate, a few times a second), read on any */
static os_unfair_lock s_light_lock = OS_UNFAIR_LOCK_INIT;
static host_light s_light = { 0, 1, 1 };
static int s_wide;                      /* the layer is of floats (host_metal_layer_wide) */

static void light_look(void)
{
    host_light l = { 0, 1, 1 };
    if (@available(iOS 16.0, *)) {
        UIScreen *on = s_view.window.windowScene.screen;
        if (on && on.potentialEDRHeadroom > 1.05) {
            l.hdr = 1;
            l.headroom = (float)on.currentEDRHeadroom;
        }
    }
    os_unfair_lock_lock(&s_light_lock);
    s_light = l;
    os_unfair_lock_unlock(&s_light_lock);
}

void host_display_light(host_light *l)
{
    os_unfair_lock_lock(&s_light_lock);
    *l = s_light;
    os_unfair_lock_unlock(&s_light_lock);
}

/* the layer made to take light above white, or as it was made, from the render thread. The wide one's colours are the plain
   one's, on past white: its colour space, or with none sRGB, as iOS shows it */
void host_metal_layer_wide(int on)
{
    if (!s_layer || on == s_wide)
        return;
    if (@available(iOS 16.0, *)) {
        static CGColorSpaceRef plain;
        CGColorSpaceRef space;
        if (on) {
            CGColorSpaceRelease(plain);
            plain = CGColorSpaceRetain(s_layer.colorspace);
        }
        space = !on ? CGColorSpaceRetain(plain) : plain ? CGColorSpaceCreateExtended(plain) : CGColorSpaceCreateWithName(kCGColorSpaceExtendedSRGB);
        s_wide = on;
        [CATransaction begin];
        [CATransaction setDisableActions:YES];
        s_layer.pixelFormat = on ? MTLPixelFormatRGBA16Float : MTLPixelFormatBGRA8Unorm;
        s_layer.colorspace = space;
        s_layer.wantsExtendedDynamicRangeContent = on ? YES : NO;
        [CATransaction commit];
        CGColorSpaceRelease(space);
    }
}

void host_window_points(float *w, float *h)
{
    int pw, ph;
    sizes_read(&pw, &ph, w, h);
}

int host_poll_event(host_event *ev, uint32_t wait_ms)
{
    uint64_t until = host_ticks_ns() + (uint64_t)wait_ms * 1000000ull;
    int got;
    /* away from the foreground: held here until the app is back */
    if (!atomic_load(&s_active)) {
        pthread_mutex_lock(&s_pm);
        s_parked = 1;
        pthread_cond_broadcast(&s_pc);
        while (!atomic_load(&s_active))
            pthread_cond_wait(&s_pc, &s_pm);
        s_parked = 0;
        pthread_mutex_unlock(&s_pm);
    }
    for (;;) {
        os_unfair_lock_lock(&s_qlock);
        got = s_qh != s_qt;
        if (got) {
            *ev = s_q[s_qh];
            s_qh = (s_qh + 1) % QMAX;
        }
        os_unfair_lock_unlock(&s_qlock);
        if (got || wait_ms == 0 || (wait_ms != 0xFFFFFFFFu && host_ticks_ns() >= until))
            return got;
        host_sleep_ms(1);
    }
}

void host_message_box(const char *text, const char *caption)
{
    NSString *t = [NSString stringWithUTF8String:text ? text : ""];
    NSString *c = [NSString stringWithUTF8String:caption ? caption : s_app_title];
    dispatch_semaphore_t done = dispatch_semaphore_create(0);
    fprintf(stderr, "%s: %s\n", [c UTF8String], [t UTF8String]);
    if ([NSThread isMainThread] || !s_view)
        return;
    dispatch_async(dispatch_get_main_queue(), ^{
        UIAlertController *a = [UIAlertController alertControllerWithTitle:c message:t
                                                            preferredStyle:UIAlertControllerStyleAlert];
        [a addAction:[UIAlertAction actionWithTitle:@"OK" style:UIAlertActionStyleDefault
                                            handler:^(UIAlertAction *x) { (void)x; dispatch_semaphore_signal(done); }]];
        [s_view.window.rootViewController presentViewController:a animated:YES completion:nil];
    });
    dispatch_semaphore_wait(done, DISPATCH_TIME_FOREVER);
}

/* ---- audio out: a RemoteIO unit pulling the game's mixer --------------------------- */
static AudioComponentInstance s_unit;
static host_audio_fn s_afn;
static void *s_auser;
static int s_arate;
static void audio_watch(void);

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
    AudioComponentDescription desc = { kAudioUnitType_Output, kAudioUnitSubType_RemoteIO,
                                       kAudioUnitManufacturer_Apple, 0, 0 };
    AudioStreamBasicDescription fmt;
    AURenderCallbackStruct cb = { render, NULL };
    AudioComponent comp;
    if (s_unit)
        return 1;
    s_arate = rate;
    @autoreleasepool {
        audio_watch();
        AVAudioSession *as = [AVAudioSession sharedInstance];
        /* the game's sound mixes with what else plays, and the silent
           switch silences it */
        [as setCategory:AVAudioSessionCategoryAmbient error:NULL];
        [as setPreferredSampleRate:rate error:NULL];
        [as setActive:YES error:NULL];
    }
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

/* (main thread) back in the foreground, or an interruption over (a call, Siri, an alarm), which stops the unit and need not
   take the app out of the foreground */
static void host_audio_resume(void)
{
    if (s_unit) {
        [[AVAudioSession sharedInstance] setActive:YES error:NULL];
        AudioOutputUnitStart(s_unit);
    }
}

/* (main thread) the system's sound service started anew: the unit from before is dead */
static void host_audio_again(void)
{
    if (s_unit) {
        host_audio_close();
        host_audio_open(s_arate, s_afn, s_auser);
    }
}

static void audio_watch(void)
{
    static int watching;
    NSNotificationCenter *nc = [NSNotificationCenter defaultCenter];
    if (watching++)
        return;
    [nc addObserverForName:AVAudioSessionInterruptionNotification object:nil queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *n) {
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wdeprecated-declarations"      /* its successor is iOS 27's alone */
        if ([n.userInfo[AVAudioSessionInterruptionTypeKey] unsignedIntegerValue] == AVAudioSessionInterruptionTypeEnded)
            host_audio_resume();
#pragma clang diagnostic pop
    }];
    [nc addObserverForName:AVAudioSessionMediaServicesWereResetNotification object:nil queue:[NSOperationQueue mainQueue]
                usingBlock:^(NSNotification *n) {
        (void)n;
        host_audio_again();
    }];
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

/* any controller iOS knows (Xbox, PlayStation, MFi, Switch Pro), with a full gamepad
 * profile, each at the index it first appeared at */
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
