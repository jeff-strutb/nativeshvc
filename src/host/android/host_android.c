/*
 * host_android.c: the native activity: a full-screen surface for Vulkan, touch,
 * keys and game controllers, AAudio, the app's private folder for saves and the
 * package's assets. Android keeps the activity's thread; the game's main runs
 * on a thread of its own.
 */
#define _GNU_SOURCE
#include <stdatomic.h>
#include <android/choreographer.h>
#include <android/log.h>
#include <android/native_activity.h>
#include <android/asset_manager.h>
#include <aaudio/AAudio.h>
#include <android_native_app_glue.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <time.h>
#include <unistd.h>

#include "host.h"
#include "pad_map.h"

int nshvc_game_main(int argc, char **argv);

static struct android_app *app;
/* (6.9) DisplayMetrics.density, which is the configuration's density in dots per inch over 160 (kept by the
   activity's thread: at the start and when the configuration changes) */
static _Atomic float s_scale = 1;
static void scale_read(void)
{
    int32_t d = AConfiguration_getDensity(app->config);
    atomic_store(&s_scale, d > 0 && d < ACONFIGURATION_DENSITY_ANY ? (float)d / 160.0f : 1.0f);
}
float host_display_scale(void) { return atomic_load(&s_scale); }
/* not asked of Android yet: never brighter than white */
void host_display_light(host_light *l) { l->hdr = 0; l->headroom = l->white = 1; }
void host_display_pixels(int *w, int *h) { *w = *h = 0; }
int host_phone(void) { return 1; }
/* the window, set and taken under w_lock: w_taken while the renderer draws a
   frame with it, w_kept the window the renderer keeps a surface on; w_gone a
   window that went while the renderer still kept a surface on it (it did not
   let go in time), given to it as no window until it lets go, so a window
   made again at the same address is never taken for the one that went */
static ANativeWindow *window, *w_kept, *w_gone;
static int w_taken;
/* told when the window comes, goes or changes size */
static void (*_Atomic w_watch)(void);
static void watch_tell(void)
{
    void (*f)(void) = atomic_load(&w_watch);
    if (f)
        f();
}
static pthread_mutex_t w_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t w_cond = PTHREAD_COND_INITIALIZER;
static char save_dir[1024];
static volatile int surface_ready;

/* ---- 60 pictures a second, in step with the display (host_phone) ---- */
/* Android is asked to have the display at 60 for this window (from Android 11). It may not, and older ones have nothing to ask, so
   the pictures are held to it here too: the display's refreshes come from the choreographer, on the activity's thread, and every so
   many of them is a picture's turn: each at 60, every second at 120. Of a rate that is no multiple, 90 or 144, those are taken that
   come nearest. A turn nobody took is kept, but not two. */
#define SHOWN_HZ 60.0
static pthread_mutex_t t_lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t t_cond = PTHREAD_COND_INITIALIZER;
static int t_turn, t_asked;             /* a picture's turn has come; the next refresh is asked for (the activity's thread's own) */
static double t_last, t_due, t_gaps[8]; /* the refresh before, when the next turn is, and the last times between two, in seconds */
static unsigned t_n;
static _Atomic double t_hz;             /* the turns a second */

static void refresh_ask(void);
static void refresh_came(long ns, void *data)
{
    const double at = (double)ns / 1e9;
    double each, in_order[8];
    int k, j, turn;
    (void)data;
    t_asked = 0;
    if (at - t_last > 0.25)             /* the first, or the first in a while */
        t_n = 0;
    else
        t_gaps[t_n++ % 8] = at - t_last;
    t_last = at;
    for (k = 0; k < 8 && k < (int)t_n; k++) {   /* the middle one of a few: one may have been missed, and none is exact */
        for (j = k; j > 0 && in_order[j - 1] > t_gaps[k]; j--)
            in_order[j] = in_order[j - 1];
        in_order[j] = t_gaps[k];
    }
    each = k ? in_order[k / 2] : 0;
    if (!(each > 0.001)) {
        turn = 1;
        t_due = at + 1.0 / SHOWN_HZ;
    } else {
        const double times = 1.0 / (SHOWN_HZ * each);
        const int whole = times < 1.0 ? 1 : (int)(times + 0.5);
        const int fits = times / whole > 0.97 && times / whole < 1.03;
        /* its own rate where that is near enough, or a turn would be missed or be one too many now and then */
        const double step = times < 1.0 || fits ? whole * each : 1.0 / SHOWN_HZ;
        turn = at + 0.5 * each >= t_due;
        if (turn)
            t_due = (at - t_due > step ? at : fits || times < 1.0 ? at : t_due) + step;
        atomic_store(&t_hz, times < 1.0 && !fits ? 1.0 / step : SHOWN_HZ);
    }
    if (turn) {
        pthread_mutex_lock(&t_lock);
        t_turn = 1;
        pthread_cond_signal(&t_cond);
        pthread_mutex_unlock(&t_lock);
    }
    refresh_ask();
}

/* the activity's thread, while there is a window */
static void refresh_ask(void)
{
    AChoreographer *c = AChoreographer_getInstance();
    if (!c || t_asked || !window)
        return;
    t_asked = 1;
    AChoreographer_postFrameCallback(c, refresh_came, NULL);
}

/* the render thread, once it has made what it shows its pictures with on this window: making it takes back what was asked before */
void host_turn_ask(void *w)
{
    static int32_t (*ask)(ANativeWindow *, float, int8_t);
    static int looked;
    if (!looked) {
        void *h = dlopen("libnativewindow.so", RTLD_NOW);       /* Android 11's; not found by its name alone */
        ask = h ? (int32_t (*)(ANativeWindow *, float, int8_t))dlsym(h, "ANativeWindow_setFrameRate") : NULL;
    }
    looked = 1;
    if (ask && w)
        ask((ANativeWindow *)w, (float)SHOWN_HZ, 0 /* ANATIVEWINDOW_FRAME_RATE_COMPATIBILITY_DEFAULT */);
}

void host_turn_wait(void)
{
    struct timespec until;
    clock_gettime(CLOCK_REALTIME, &until);
    until.tv_nsec += 50000000L;         /* none comes while the system shows no window of the app's */
    if (until.tv_nsec >= 1000000000L) {
        until.tv_sec++;
        until.tv_nsec -= 1000000000L;
    }
    pthread_mutex_lock(&t_lock);
    while (!t_turn)
        if (pthread_cond_timedwait(&t_cond, &t_lock, &until))
            break;
    t_turn = 0;
    pthread_mutex_unlock(&t_lock);
}

double host_display_hz(void) { return atomic_load(&t_hz); }
double host_display_rate(void) { return atomic_load(&t_hz); }

/* ---- events, from the activity's thread to the system thread ---- */
#define QUEUE 512
static host_event queue[QUEUE];
static unsigned q_head, q_tail;
static pthread_mutex_t q_lock = PTHREAD_MUTEX_INITIALIZER;

static void qpush(const host_event *e)
{
    pthread_mutex_lock(&q_lock);
    if (((q_head + 1) % QUEUE) != q_tail) {
        queue[q_head] = *e;
        q_head = (q_head + 1) % QUEUE;
    }
    pthread_mutex_unlock(&q_lock);
}

int host_poll_event(host_event *ev, uint32_t wait_ms)
{
    int got = 0;
    pthread_mutex_lock(&q_lock);
    if (q_head != q_tail) {
        *ev = queue[q_tail];
        q_tail = (q_tail + 1) % QUEUE;
        got = 1;
    }
    pthread_mutex_unlock(&q_lock);
    if (!got && wait_ms && wait_ms != 0xFFFFFFFFu)
        host_sleep_ms(wait_ms);
    return got;
}

/* ---- controllers ---- */
/* one slot per input device (its Android device id); a slot keeps its index
   while the device is connected and is freed when Android no longer lists it */
#define PADS 8
static struct { int on, dev; unsigned buttons; float x, y, rx, ry, lt, rt, hx, hy; char name[64]; uint64_t id; long long checked; } pads[PADS];
static pthread_mutex_t pad_lock = PTHREAD_MUTEX_INITIALIZER;

static long long now_ms(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (long long)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

/* whether InputDevice.getDevice(dev) still finds the device, and its name and
   its descriptor (the system's identity for the device, the same on every run)
   hashed; 1 (kept) when the question cannot be asked */
static int device_present(int dev, char *name, size_t n, uint64_t *id)
{
    JavaVM *vm = app->activity->vm;
    JNIEnv *env;
    jclass cls;
    jmethodID get;
    jobject d;
    int present = 1;
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK &&
        (*vm)->AttachCurrentThread(vm, &env, NULL) != JNI_OK)
        return 1;
    cls = (*env)->FindClass(env, "android/view/InputDevice");
    get = cls ? (*env)->GetStaticMethodID(env, cls, "getDevice", "(I)Landroid/view/InputDevice;") : NULL;
    if (!get) {
        (*env)->ExceptionClear(env);
        return 1;
    }
    d = (*env)->CallStaticObjectMethod(env, cls, get, (jint)dev);
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        return 1;
    }
    if (!d)
        present = 0;
    else {
        if (name) {
            jmethodID gn = (*env)->GetMethodID(env, cls, "getName", "()Ljava/lang/String;");
            jstring js = gn ? (jstring)(*env)->CallObjectMethod(env, d, gn) : NULL;
            if (js) {
                const char *c = (*env)->GetStringUTFChars(env, js, NULL);
                if (c) {
                    snprintf(name, n, "%s", c);
                    (*env)->ReleaseStringUTFChars(env, js, c);
                }
                (*env)->DeleteLocalRef(env, js);
            }
            (*env)->ExceptionClear(env);
        }
        if (id) {
            jmethodID gd = (*env)->GetMethodID(env, cls, "getDescriptor", "()Ljava/lang/String;");
            jstring js = gd ? (jstring)(*env)->CallObjectMethod(env, d, gd) : NULL;
            if (js) {
                const char *c = (*env)->GetStringUTFChars(env, js, NULL);
                if (c) {
                    *id = pad_hash(c);
                    (*env)->ReleaseStringUTFChars(env, js, c);
                }
                (*env)->DeleteLocalRef(env, js);
            }
            (*env)->ExceptionClear(env);
        }
        (*env)->DeleteLocalRef(env, d);
    }
    return present;
}

/* the slot of device dev, taking the first free one for a new device; -1 when all are in use. pad_lock held */
static int pad_slot(int dev)
{
    int k, free_k = -1;
    for (k = 0; k < PADS; k++) {
        if (pads[k].on && pads[k].dev == dev)
            return k;
        if (!pads[k].on && free_k < 0)
            free_k = k;
    }
    if (free_k >= 0) {
        memset(&pads[free_k], 0, sizeof pads[free_k]);
        pads[free_k].on = 1;
        pads[free_k].dev = dev;
        pads[free_k].checked = now_ms();
        snprintf(pads[free_k].name, sizeof pads[free_k].name, "Controller");
        device_present(dev, pads[free_k].name, sizeof pads[free_k].name, &pads[free_k].id);
    }
    return free_k;
}

static int pad_bit(int key)
{
    switch (key) {
    case AKEYCODE_BUTTON_A: return 0;
    case AKEYCODE_BUTTON_B: return 1;
    case AKEYCODE_BUTTON_X: return 2;
    case AKEYCODE_BUTTON_Y: return 3;
    case AKEYCODE_BUTTON_L1: return 4;
    case AKEYCODE_BUTTON_R1: return 5;
    case AKEYCODE_BUTTON_SELECT: return 6;
    case AKEYCODE_BUTTON_START: return 7;
    case AKEYCODE_BUTTON_THUMBL: return 8;
    case AKEYCODE_BUTTON_THUMBR: return 9;
    case AKEYCODE_BUTTON_L2: return 10;
    case AKEYCODE_BUTTON_R2: return 11;
    case AKEYCODE_DPAD_UP: return 12;
    case AKEYCODE_DPAD_RIGHT: return 13;
    case AKEYCODE_DPAD_DOWN: return 14;
    case AKEYCODE_DPAD_LEFT: return 15;
    }
    return -1;
}

int host_pad_read(int i, host_pad *p)
{
    memset(p, 0, sizeof *p);
    if (i < 0 || i >= PADS)
        return 0;
    pthread_mutex_lock(&pad_lock);
    if (pads[i].on && now_ms() - pads[i].checked >= 1000) {
        pads[i].checked = now_ms();
        if (!device_present(pads[i].dev, NULL, 0, NULL))
            memset(&pads[i], 0, sizeof pads[i]);
    }
    if (!pads[i].on) {
        pthread_mutex_unlock(&pad_lock);
        return 0;
    }
    p->x = pads[i].x;
    p->y = pads[i].y;
    p->rx = pads[i].rx;
    p->ry = pads[i].ry;
    p->lt = pads[i].lt;
    p->rt = pads[i].rt;
    p->buttons = pads[i].buttons;
    if (pads[i].hy < -0.5f) p->buttons |= 1u << 12;
    if (pads[i].hx > 0.5f) p->buttons |= 1u << 13;
    if (pads[i].hy > 0.5f) p->buttons |= 1u << 14;
    if (pads[i].hx < -0.5f) p->buttons |= 1u << 15;
    snprintf(p->name, sizeof p->name, "%s", pads[i].name);
    p->id = pads[i].id;
    pthread_mutex_unlock(&pad_lock);
    p->style = HOST_PAD_GENERIC;
    return 1;
}

static int vk_of(int k)
{
    if (k >= AKEYCODE_A && k <= AKEYCODE_Z)
        return 'A' + (k - AKEYCODE_A);
    if (k >= AKEYCODE_0 && k <= AKEYCODE_9)
        return '0' + (k - AKEYCODE_0);
    if (k >= AKEYCODE_F1 && k <= AKEYCODE_F12)
        return 0x70 + (k - AKEYCODE_F1);
    if (k >= AKEYCODE_NUMPAD_0 && k <= AKEYCODE_NUMPAD_9)
        return 0x60 + (k - AKEYCODE_NUMPAD_0);
    switch (k) {
    case AKEYCODE_ESCAPE: return 0x1B;
    case AKEYCODE_CTRL_LEFT: case AKEYCODE_CTRL_RIGHT: return 0x11;
    case AKEYCODE_ALT_LEFT: case AKEYCODE_ALT_RIGHT: return 0x12;
    case AKEYCODE_META_LEFT: return 0x5B;
    case AKEYCODE_META_RIGHT: return 0x5C;
    case AKEYCODE_CAPS_LOCK: return 0x14;
    case AKEYCODE_NUM_LOCK: return 0x90;
    case AKEYCODE_SCROLL_LOCK: return 0x91;
    case AKEYCODE_BREAK: return 0x13;
    case AKEYCODE_SYSRQ: return 0x2C;
    case AKEYCODE_MOVE_HOME: return 0x24;
    case AKEYCODE_MOVE_END: return 0x23;
    case AKEYCODE_PAGE_UP: return 0x21;
    case AKEYCODE_PAGE_DOWN: return 0x22;
    case AKEYCODE_INSERT: return 0x2D;
    case AKEYCODE_FORWARD_DEL: return 0x2E;
    case AKEYCODE_GRAVE: return 0xC0;
    case AKEYCODE_MINUS: return 0xBD;
    case AKEYCODE_EQUALS: return 0xBB;
    case AKEYCODE_LEFT_BRACKET: return 0xDB;
    case AKEYCODE_RIGHT_BRACKET: return 0xDD;
    case AKEYCODE_BACKSLASH: return 0xDC;
    case AKEYCODE_SEMICOLON: return 0xBA;
    case AKEYCODE_APOSTROPHE: return 0xDE;
    case AKEYCODE_COMMA: return 0xBC;
    case AKEYCODE_PERIOD: return 0xBE;
    case AKEYCODE_SLASH: return 0xBF;
    case AKEYCODE_NUMPAD_DIVIDE: return 0x6F;
    case AKEYCODE_NUMPAD_MULTIPLY: return 0x6A;
    case AKEYCODE_NUMPAD_SUBTRACT: return 0x6D;
    case AKEYCODE_NUMPAD_ADD: return 0x6B;
    case AKEYCODE_NUMPAD_DOT: return 0x6E;
    case AKEYCODE_NUMPAD_ENTER: return 0x0D;
    case AKEYCODE_SPACE: return 0x20;
    case AKEYCODE_ENTER: return 0x0D;
    case AKEYCODE_DEL: return 0x08;
    case AKEYCODE_TAB: return 0x09;
    case AKEYCODE_SHIFT_LEFT: case AKEYCODE_SHIFT_RIGHT: return 0x10;
    case AKEYCODE_DPAD_LEFT: return 0x25;
    case AKEYCODE_DPAD_UP: return 0x26;
    case AKEYCODE_DPAD_RIGHT: return 0x27;
    case AKEYCODE_DPAD_DOWN: return 0x28;
    }
    return 0;
}

/* The character an on-screen keyboard's key types, 0 for none. Such a keyboard sends each character as the key and the
   shift that give it on a US keyboard (KeyCharacterMap.VIRTUAL_KEYBOARD). */
static int typed_of(int k, int meta)
{
    static const struct { int key; char plain, shifted; } signs[] = {
        { AKEYCODE_GRAVE, '`', '~' }, { AKEYCODE_MINUS, '-', '_' }, { AKEYCODE_EQUALS, '=', '+' },
        { AKEYCODE_LEFT_BRACKET, '[', '{' }, { AKEYCODE_RIGHT_BRACKET, ']', '}' }, { AKEYCODE_BACKSLASH, '\\', '|' },
        { AKEYCODE_SEMICOLON, ';', ':' }, { AKEYCODE_APOSTROPHE, '\'', '"' }, { AKEYCODE_COMMA, ',', '<' },
        { AKEYCODE_PERIOD, '.', '>' }, { AKEYCODE_SLASH, '/', '?' }, { AKEYCODE_AT, '@', '@' },
        { AKEYCODE_POUND, '#', '#' }, { AKEYCODE_STAR, '*', '*' }, { AKEYCODE_PLUS, '+', '+' },
        { AKEYCODE_SPACE, ' ', ' ' }, { AKEYCODE_DEL, 0x08, 0x08 }, { AKEYCODE_ENTER, 0x0D, 0x0D },
        { AKEYCODE_NUMPAD_ENTER, 0x0D, 0x0D }
    };
    int shift = (meta & AMETA_SHIFT_ON) != 0, capitals = shift != ((meta & AMETA_CAPS_LOCK_ON) != 0);
    size_t i;
    if (meta & (AMETA_CTRL_ON | AMETA_ALT_ON))
        return 0;
    if (k >= AKEYCODE_A && k <= AKEYCODE_Z)
        return (capitals ? 'A' : 'a') + (k - AKEYCODE_A);
    if (k >= AKEYCODE_0 && k <= AKEYCODE_9)
        return shift ? ")!@#$%^&*("[k - AKEYCODE_0] : '0' + (k - AKEYCODE_0);
    for (i = 0; i < sizeof signs / sizeof signs[0]; i++)
        if (signs[i].key == k)
            return shift ? signs[i].shifted : signs[i].plain;
    return 0;
}

static int32_t on_input(struct android_app *a, AInputEvent *e)
{
    int type = AInputEvent_getType(e), source = AInputEvent_getSource(e);
    (void)a;
    if (type == AINPUT_EVENT_TYPE_KEY) {
        int key = AKeyEvent_getKeyCode(e), down = AKeyEvent_getAction(e) == AKEY_EVENT_ACTION_DOWN, bit = pad_bit(key);
        if ((source & (AINPUT_SOURCE_GAMEPAD | AINPUT_SOURCE_JOYSTICK)) && bit >= 0) {
            int k;
            pthread_mutex_lock(&pad_lock);
            k = pad_slot(AInputEvent_getDeviceId(e));
            if (k >= 0) {
                if (down)
                    pads[k].buttons |= 1u << bit;
                else
                    pads[k].buttons &= ~(1u << bit);
            }
            pthread_mutex_unlock(&pad_lock);
            return 1;
        }
        {
            /* with no keyboard of the player's own, keys are the on-screen one's */
            int typed = down && !host_keyboard_attached() ? typed_of(key, AKeyEvent_getMetaState(e)) : 0;
            host_event h;
            memset(&h, 0, sizeof h);
            h.type = HOST_EV_KEY;
            h.vk = vk_of(key);
            h.down = down;
            if (h.vk)
                qpush(&h);
            if (typed) {
                h.type = HOST_EV_TYPED;
                h.vk = typed;
                qpush(&h);
            }
            return h.vk != 0;
        }
    }
    if (type == AINPUT_EVENT_TYPE_MOTION) {
        if (source & AINPUT_SOURCE_JOYSTICK) {
            int k;
            pthread_mutex_lock(&pad_lock);
            k = pad_slot(AInputEvent_getDeviceId(e));
            if (k >= 0) {
                pads[k].x = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_X, 0);
                pads[k].y = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_Y, 0);
                pads[k].hx = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_X, 0);
                pads[k].hy = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HAT_Y, 0);
                pads[k].rx = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_Z, 0);
                pads[k].ry = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RZ, 0);
                /* a controller reports its triggers on one pair of axes or the other */
                {
                    float l = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_LTRIGGER, 0);
                    float r = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_RTRIGGER, 0);
                    float b = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_BRAKE, 0);
                    float g = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_GAS, 0);
                    pads[k].lt = l > b ? l : b;
                    pads[k].rt = r > g ? r : g;
                }
            }
            pthread_mutex_unlock(&pad_lock);
            return 1;
        }
        if (source & AINPUT_SOURCE_MOUSE & ~AINPUT_SOURCE_CLASS_POINTER) {
            /* a mouse: the pointer, its buttons and its wheel, never a touch */
            static float lx, ly;
            static int have;
            host_event h;
            int kind = AMotionEvent_getAction(e) & AMOTION_EVENT_ACTION_MASK;
            int32_t st = AMotionEvent_getButtonState(e);
            memset(&h, 0, sizeof h);
            if (kind == AMOTION_EVENT_ACTION_SCROLL) {
                h.type = HOST_EV_WHEEL;
                h.dx = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_HSCROLL, 0);
                h.dy = AMotionEvent_getAxisValue(e, AMOTION_EVENT_AXIS_VSCROLL, 0);
                qpush(&h);
                return 1;
            }
            h.type = HOST_EV_MOUSE;
            h.x = AMotionEvent_getX(e, 0);
            h.y = AMotionEvent_getY(e, 0);
            if (have) {
                h.dx = h.x - lx;
                h.dy = h.y - ly;
            }
            have = 1;
            lx = h.x;
            ly = h.y;
            h.buttons = ((st & AMOTION_EVENT_BUTTON_PRIMARY) ? 1 : 0) | ((st & AMOTION_EVENT_BUTTON_SECONDARY) ? 2 : 0)
                        | ((st & AMOTION_EVENT_BUTTON_TERTIARY) ? 4 : 0);
            qpush(&h);
            return 1;
        }
        {
            int act = AMotionEvent_getAction(e), kind = act & AMOTION_EVENT_ACTION_MASK;
            int which = (act & AMOTION_EVENT_ACTION_POINTER_INDEX_MASK) >> AMOTION_EVENT_ACTION_POINTER_INDEX_SHIFT;
            size_t i, n = AMotionEvent_getPointerCount(e);
            for (i = 0; i < n; i++) {
                host_event h;
                int phase = 1;
                if ((int)i == which) {
                    if (kind == AMOTION_EVENT_ACTION_DOWN || kind == AMOTION_EVENT_ACTION_POINTER_DOWN)
                        phase = 0;
                    if (kind == AMOTION_EVENT_ACTION_UP || kind == AMOTION_EVENT_ACTION_POINTER_UP)
                        phase = 2;
                }
                if (kind == AMOTION_EVENT_ACTION_CANCEL)    /* the system takes every finger away at once */
                    phase = 2;
                memset(&h, 0, sizeof h);
                h.type = HOST_EV_TOUCH;
                h.id = AMotionEvent_getPointerId(e, i);
                h.phase = phase;
                h.x = AMotionEvent_getX(e, i);
                h.y = AMotionEvent_getY(e, i);
                qpush(&h);
            }
            return 1;
        }
    }
    return 0;
}

/* ---- what of the window the display's cutout and the system's bars cover ---- */
/* Read on the activity's thread when the window or its shape changes, and four times a second: a window that turns has its new
   size before its new insets, and one turned half round has the cutout at its other side with no change of size told. */
static _Atomic float s_safe[4];             /* left, top, right, bottom, in pixels */
static long long safe_at;

/* the on-screen keyboard: asked for (nshvc_text_input), and still there as far as was seen (one the player closed is not) */
static atomic_int text_on, text_up;
/* when it was last asked for or the window last changed, and whether the window has the focus: what is seen of the keyboard
   without the focus, or before it has settled, says nothing */
static atomic_llong text_since;
static int text_focus;
#define TEXT_SETTLES 1000
/* the system hides it as the focus comes back (the window turned, or the player was elsewhere), at times after it was asked for
   again: how many times more to ask */
static int text_again;
static void text_wake(void);

static jobject call_object(JNIEnv *env, jobject o, const char *name, const char *sig)
{
    jclass cls = (*env)->GetObjectClass(env, o);
    jmethodID m = (*env)->GetMethodID(env, cls, name, sig);
    jobject r = m ? (*env)->CallObjectMethod(env, o, m) : NULL;
    if ((*env)->ExceptionCheck(env)) {      /* an older Android has no such call */
        (*env)->ExceptionClear(env);
        r = NULL;
    }
    (*env)->DeleteLocalRef(env, cls);
    return r;
}

static int call_int(JNIEnv *env, jobject o, const char *name)
{
    jclass cls = (*env)->GetObjectClass(env, o);
    jmethodID m = (*env)->GetMethodID(env, cls, name, "()I");
    int r = m ? (*env)->CallIntMethod(env, o, m) : 0;
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        r = 0;
    }
    (*env)->DeleteLocalRef(env, cls);
    return r;
}

/* whether insets have the on-screen keyboard in them; 1 on an Android before 11, which cannot say */
static int keyboard_in(JNIEnv *env, jobject insets)
{
    jclass cls = (*env)->GetObjectClass(env, insets);
    jmethodID m = (*env)->GetMethodID(env, cls, "isVisible", "(I)Z");
    int r = m ? (*env)->CallBooleanMethod(env, insets, m, (jint)8) : 1;         /* WindowInsets.Type.ime() */
    if ((*env)->ExceptionCheck(env)) {
        (*env)->ExceptionClear(env);
        r = 1;
    }
    (*env)->DeleteLocalRef(env, cls);
    return r;
}

/* sees whether the keyboard is there, and asks for it again where the system took it away */
static void text_look(JNIEnv *env, jobject insets)
{
    const long long since = safe_at - atomic_load(&text_since);
    int up;
    if (!text_focus || !atomic_load(&text_on) || since < TEXT_SETTLES / 4)
        return;
    up = keyboard_in(env, insets);
    if (up && since >= TEXT_SETTLES / 2)
        text_again = 0;
    if (!up && text_again && atomic_load(&text_up)) {
        text_again--;
        atomic_store(&text_since, safe_at);
        text_wake();
    } else if (since >= TEXT_SETTLES)
        atomic_store(&text_up, up);
}

static void safe_read(void)
{
    static const char *const cut[4] = { "getSafeInsetLeft", "getSafeInsetTop", "getSafeInsetRight", "getSafeInsetBottom" };
    static const char *const bars[4] = { "getSystemWindowInsetLeft", "getSystemWindowInsetTop", "getSystemWindowInsetRight",
                                         "getSystemWindowInsetBottom" };
    static const char *const stable[4] = { "getStableInsetLeft", "getStableInsetTop", "getStableInsetRight", "getStableInsetBottom" };
    JavaVM *vm = app->activity->vm;
    JNIEnv *env;
    jobject win, view = NULL, insets = NULL, cutout;
    int i;
    safe_at = now_ms();
    if ((*vm)->GetEnv(vm, (void **)&env, JNI_VERSION_1_6) != JNI_OK &&
        (*vm)->AttachCurrentThread(vm, &env, NULL) != JNI_OK)
        return;
    win = call_object(env, app->activity->clazz, "getWindow", "()Landroid/view/Window;");
    if (win)
        view = call_object(env, win, "peekDecorView", "()Landroid/view/View;");
    if (view)
        insets = call_object(env, view, "getRootWindowInsets", "()Landroid/view/WindowInsets;");
    if (insets) {
        text_look(env, insets);
        cutout = call_object(env, insets, "getDisplayCutout", "()Landroid/view/DisplayCutout;");
        for (i = 0; i < 4; i++) {
            /* the smaller of the two is the bars that are shown, without the on-screen keyboard */
            int a = call_int(env, insets, bars[i]), b = call_int(env, insets, stable[i]);
            int c = cutout ? call_int(env, cutout, cut[i]) : 0;
            if (b < a)
                a = b;
            atomic_store(&s_safe[i], (float)(c > a ? c : a));
        }
        if (cutout)
            (*env)->DeleteLocalRef(env, cutout);
        (*env)->DeleteLocalRef(env, insets);
    }
    if (view)
        (*env)->DeleteLocalRef(env, view);
    if (win)
        (*env)->DeleteLocalRef(env, win);
}

void host_safe_area(float *l, float *t, float *r, float *b)
{
    *l = atomic_load(&s_safe[0]);
    *t = atomic_load(&s_safe[1]);
    *r = atomic_load(&s_safe[2]);
    *b = atomic_load(&s_safe[3]);
}

static void tell(int type, int down)
{
    host_event h;
    memset(&h, 0, sizeof h);
    h.type = type;
    h.down = down;
    qpush(&h);
}

static void on_cmd(struct android_app *a, int32_t cmd)
{
    switch (cmd) {
    case APP_CMD_CONFIG_CHANGED:
        atomic_store(&text_since, now_ms());
        scale_read();
        safe_read();
        break;
    case APP_CMD_CONTENT_RECT_CHANGED:
        safe_read();
        break;
    case APP_CMD_INIT_WINDOW:
        pthread_mutex_lock(&w_lock);
        window = a->window;
        pthread_mutex_unlock(&w_lock);
        refresh_ask();
        safe_read();
        surface_ready = 1;
        watch_tell();
        break;
    case APP_CMD_WINDOW_RESIZED:
        safe_read();
        watch_tell();
        break;
    case APP_CMD_TERM_WINDOW: {
        /* the window goes once this returns: first the renderer finishes the
           frame it is drawing with it and lets go of its surface; one between
           frames is woken to let go at once. A renderer stuck elsewhere is
           waited for 2 seconds, within the time Android allows before it
           calls the app hung. */
        ANativeWindow *old;
        struct timespec until;
        pthread_mutex_lock(&w_lock);
        old = window;
        window = NULL;
        pthread_mutex_unlock(&w_lock);
        watch_tell();
        pthread_mutex_lock(&w_lock);
        clock_gettime(CLOCK_REALTIME, &until);
        until.tv_sec += 2;
        while (w_taken || (old && w_kept == old))
            if (pthread_cond_timedwait(&w_cond, &w_lock, &until)) {
                __android_log_print(ANDROID_LOG_WARN, "nativeshvc", "the renderer did not let go of the window in time");
                if (old && w_kept == old)
                    w_gone = old;
                break;
            }
        pthread_mutex_unlock(&w_lock);
        break;
    }
    case APP_CMD_GAINED_FOCUS:
        atomic_store(&text_since, now_ms());
        text_focus = 1;
        safe_read();
        tell(HOST_EV_FOCUS, 1);
        if (atomic_load(&text_on) && atomic_load(&text_up)) {
            text_again = 3;
            text_wake();
        }
        break;
    case APP_CMD_LOST_FOCUS:
        text_focus = text_again = 0;
        tell(HOST_EV_FOCUS, 0);
        break;
    case APP_CMD_PAUSE:
        tell(HOST_EV_AWAY, 1);
        break;
    case APP_CMD_RESUME:
        tell(HOST_EV_AWAY, 0);
        break;
    }
}

/* the game has returned: the process ends once the activity has finished, by
   _exit, because exit's destructors would run under the system's own threads */
static atomic_int game_done;
static int game_code;

static void *game_thread(void *arg)
{
    static char name[] = "game";
    char *argv[] = { name, NULL };
    int code;
    (void)arg;
    code = nshvc_game_main(1, argv);
    fflush(NULL);
    game_code = code;
    atomic_store(&game_done, 1);
    ANativeActivity_finish(app->activity);
    return NULL;
}

/* An app's stderr goes nowhere, so here it is the system's log, a line at a time. Each is there before the call that wrote its end
   returns: many are the last thing said before exit. */
static int log_write(void *cookie, const char *s, int n)
{
    enum { MOST = 1000 };               /* of a line at once: __android_log_print cuts off what is past 1023 */
    int at = 0, k;
    (void)cookie;
    while (at < n) {
        for (k = 0; k < MOST && at + k < n && s[at + k] != '\n'; k++)
            ;
        if (k)
            __android_log_print(ANDROID_LOG_ERROR, "nativeshvc", "%.*s", k, s + at);
        at += k;
        if (at < n && s[at] == '\n')
            at++;
    }
    return n;
}

static void log_open(void)
{
    FILE *f = funopen(NULL, NULL, log_write, NULL, NULL);
    if (!f)
        return;
    setvbuf(f, NULL, _IOLBF, 1024);
    stderr = f;
}

void android_main(struct android_app *a)
{
    pthread_t t;
    int started = 0;
    log_open();
    app = a;
    scale_read();
    a->onAppCmd = on_cmd;
    a->onInputEvent = on_input;
    for (;;) {
        int events;
        struct android_poll_source *src;
        if (a->destroyRequested && atomic_load(&game_done))
            _exit(game_code);
        if (started && !a->destroyRequested && now_ms() - safe_at >= 250)
            safe_read();
        while (ALooper_pollOnce(started ? 16 : -1, NULL, &events, (void **)&src) >= 0) {
            if (src)
                src->process(a, src);
            if (a->destroyRequested) {
                host_event h;
                memset(&h, 0, sizeof h);
                h.type = HOST_EV_CLOSE;
                qpush(&h);
            }
            if (surface_ready && !started) {
                started = 1;
                pthread_create(&t, NULL, game_thread, NULL);
            }
        }
    }
}

/* ---- the rest of host.h ---- */
void host_set_app_name(const char *dir, const char *title) { (void)dir; (void)title; }

void host_init(int argc, char **argv)
{
    (void)argc;
    (void)argv;
    snprintf(save_dir, sizeof save_dir, "%s", app->activity->internalDataPath);
    host_mkdir(save_dir);
}

void host_shutdown(void) {}
const char *host_save_dir(void) { return save_dir; }
/* (6.12) the app's internal storage is the only place an Android app may write: nothing to choose */
void host_set_save_in_game_folder(int on) { (void)on; }
int host_save_in_game_folder(void) { return 0; }
const char *host_resource_dir(void) { return ""; }
int host_window_open(int width, int height, const char *title) { (void)width; (void)height; (void)title; return 1; }
void host_window_close(void) {}
int host_window_visible(void) { return host_window_handle() != NULL; }
void *host_window_handle(void)
{
    ANativeWindow *n;
    pthread_mutex_lock(&w_lock);
    n = window;
    pthread_mutex_unlock(&w_lock);
    return n;
}

/* the size of window n, asked of it in two calls (under w_lock, so it cannot
   go meanwhile): asked again until a width and height are read together
   with nothing changed between */
static void size_of(ANativeWindow *n, int *w, int *h)
{
    int a = 0, b = 0;
    if (n) {
        a = ANativeWindow_getWidth(n);
        for (;;) {
            b = ANativeWindow_getHeight(n);
            if (ANativeWindow_getWidth(n) == a)
                break;
            a = ANativeWindow_getWidth(n);
        }
    }
    *w = a;
    *h = b;
}

int host_windowed(void) { return 1; }

void *host_window_take(int *w, int *h)
{
    ANativeWindow *n;
    int a, b;
    pthread_mutex_lock(&w_lock);
    if (w_gone && w_kept != w_gone)
        w_gone = NULL;
    n = w_gone ? NULL : window;
    w_taken = 1;
    size_of(n, &a, &b);
    pthread_mutex_unlock(&w_lock);
    if (w)
        *w = a;
    if (h)
        *h = b;
    return n;
}

void host_window_watch(void (*changed)(void)) { atomic_store(&w_watch, changed); }

void host_window_give(void *kept)
{
    pthread_mutex_lock(&w_lock);
    w_taken = 0;
    w_kept = (ANativeWindow *)kept;
    pthread_cond_broadcast(&w_cond);
    pthread_mutex_unlock(&w_lock);
}

/* the window's size, read with the window under the lock */
void host_window_pixels(int *w, int *h)
{
    pthread_mutex_lock(&w_lock);
    size_of(window, w, h);
    pthread_mutex_unlock(&w_lock);
}

/* points are pixels here: both from one reading */
void host_window_sizes(int *pw, int *ph, float *tw, float *th)
{
    host_window_pixels(pw, ph);
    *tw = (float)*pw;
    *th = (float)*ph;
}

void host_window_points(float *w, float *h)
{
    int a, b;
    host_window_pixels(&a, &b);
    *w = (float)a;
    *h = (float)b;
}

void host_message_box(const char *text, const char *caption) { __android_log_print(ANDROID_LOG_ERROR, "nativeshvc", "%s: %s", caption ? caption : "", text ? text : ""); }

/* ---- the on-screen keyboard ---- */
/* The system shows it only for the view that has the focus. The activity asks for it on behalf of its content view, which cannot
   take the focus as it is made, so that view is made focusable first. Views are changed on the thread that made them alone:
   the system's own thread of the app, which loads this library and so runs text_begin. */
static int text_fd = -1;                    /* written to wake that thread */
static int knock_fd = -1;                   /* the same for host_knock */
static atomic_int knock_hard;               /* the next one is */

static void content_focus(JNIEnv *env)
{
    jobject act = app->activity->clazz, frame = NULL, view = NULL;
    jclass cls = (*env)->GetObjectClass(env, act);
    jmethodID m = (*env)->GetMethodID(env, cls, "findViewById", "(I)Landroid/view/View;");
    if (m)
        frame = (*env)->CallObjectMethod(env, act, m, (jint)0x01020002);        /* android.R.id.content */
    (*env)->DeleteLocalRef(env, cls);
    if (frame && !(*env)->ExceptionCheck(env)) {
        cls = (*env)->GetObjectClass(env, frame);
        m = (*env)->GetMethodID(env, cls, "getChildAt", "(I)Landroid/view/View;");
        if (m)
            view = (*env)->CallObjectMethod(env, frame, m, (jint)0);
        (*env)->DeleteLocalRef(env, cls);
    }
    if (view && !(*env)->ExceptionCheck(env)) {
        cls = (*env)->GetObjectClass(env, view);
        m = (*env)->GetMethodID(env, cls, "setFocusableInTouchMode", "(Z)V");
        if (m)
            (*env)->CallVoidMethod(env, view, m, (jboolean)JNI_TRUE);
        if (!(*env)->ExceptionCheck(env) && (m = (*env)->GetMethodID(env, cls, "requestFocus", "()Z")) != NULL)
            (*env)->CallBooleanMethod(env, view, m);
        (*env)->DeleteLocalRef(env, cls);
    }
    if ((*env)->ExceptionCheck(env))
        (*env)->ExceptionClear(env);
    if (view)
        (*env)->DeleteLocalRef(env, view);
    if (frame)
        (*env)->DeleteLocalRef(env, frame);
}

static int text_apply(int fd, int events, void *data)
{
    uint64_t n;
    (void)events;
    (void)data;
    if (read(fd, &n, sizeof n) != (ssize_t)sizeof n)
        return 1;
    if (atomic_load(&text_on)) {
        content_focus(app->activity->env);
        ANativeActivity_showSoftInput(app->activity, ANATIVEACTIVITY_SHOW_SOFT_INPUT_FORCED);
    } else
        ANativeActivity_hideSoftInput(app->activity, 0);
    return 1;
}

/* The view does it, by the phone's own setting for touch, without the permission that the vibrator itself needs. */
static int knock_apply(int fd, int events, void *data)
{
    enum { LONG_PRESS = 0, VIRTUAL_KEY = 1 };       /* android.view.HapticFeedbackConstants */
    JNIEnv *env = app->activity->env;
    jobject win, view = NULL;
    uint64_t n;
    (void)events;
    (void)data;
    if (read(fd, &n, sizeof n) != (ssize_t)sizeof n)
        return 1;
    win = call_object(env, app->activity->clazz, "getWindow", "()Landroid/view/Window;");
    if (win)
        view = call_object(env, win, "peekDecorView", "()Landroid/view/View;");
    if (view) {
        jclass cls = (*env)->GetObjectClass(env, view);
        jmethodID m = (*env)->GetMethodID(env, cls, "performHapticFeedback", "(I)Z");
        if (m)
            (*env)->CallBooleanMethod(env, view, m, (jint)(atomic_load(&knock_hard) ? LONG_PRESS : VIRTUAL_KEY));
        if ((*env)->ExceptionCheck(env))
            (*env)->ExceptionClear(env);
        (*env)->DeleteLocalRef(env, cls);
        (*env)->DeleteLocalRef(env, view);
    }
    if (win)
        (*env)->DeleteLocalRef(env, win);
    return 1;
}

void host_knock(float strength)
{
    const uint64_t one = 1;
    atomic_store(&knock_hard, strength >= 0.5f);
    if (knock_fd >= 0)
        (void)!write(knock_fd, &one, sizeof one);
}

__attribute__((constructor)) static void text_begin(void)
{
    ALooper *l = ALooper_forThread();
    if (l && (knock_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) >= 0)
        ALooper_addFd(l, knock_fd, ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, knock_apply, NULL);
    if (l && (text_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC)) >= 0)
        ALooper_addFd(l, text_fd, ALOOPER_POLL_CALLBACK, ALOOPER_EVENT_INPUT, text_apply, NULL);
}

/* has that thread show or hide it, as text_on says by then */
static void text_wake(void)
{
    const uint64_t one = 1;
    if (text_fd >= 0)
        (void)!write(text_fd, &one, sizeof one);
}

void host_text_input(int on)
{
    atomic_store(&text_on, on != 0);
    atomic_store(&text_since, now_ms());
    atomic_store(&text_up, on != 0);
    text_wake();
}

int host_keyboard_attached(void) { return (AConfiguration_getKeyboard(app->config) == ACONFIGURATION_KEYBOARD_QWERTY); }
/* the app's window is the system's to size: full screen, not switched */
int host_full_screen_switch(void) { return 0; }
int host_window_full_screen(void) { return 1; }
void host_window_set_full_screen(int on) { (void)on; }
void host_window_show(void) {}

/* ---- sound ---- */
static AAudioStream *stream;            /* under audio_lock, as all below but what the callback reads */
static pthread_mutex_t audio_lock = PTHREAD_MUTEX_INITIALIZER;
static int audio_wanted, audio_held;
static atomic_int audio_ended, audio_opening;  /* the stream is dead; a thread sees to it */
static int arate;
static host_audio_fn afn;
static void *auser;
static int32_t xruns;                   /* the audio thread's */

/* Each time the device ran dry its buffer grows by a burst, as far as it goes: as late as the phone needs, no later. */
static aaudio_data_callback_result_t audio_cb(AAudioStream *s, void *user, void *data, int32_t frames)
{
    int32_t n = AAudioStream_getXRunCount(s);
    (void)user;
    if (n > xruns)
        AAudioStream_setBufferSizeInFrames(s, AAudioStream_getBufferSizeInFrames(s) + AAudioStream_getFramesPerBurst(s));
    xruns = n;
    afn((float *)data, frames, auser);
    return AAUDIO_CALLBACK_RESULT_CONTINUE;
}

static int stream_open(void);

/* The stream has ended for good, as whenever headphones come or go: a new one, on the device there is now. Not in the error
   callback itself, which may not close its stream. */
static void *audio_again(void *arg)
{
    (void)arg;
    do {
        while (atomic_exchange(&audio_ended, 0)) {
            int done;
            pthread_mutex_lock(&audio_lock);
            if (stream) {
                AAudioStream_close(stream);
                stream = NULL;
            }
            done = !audio_wanted || stream_open();
            pthread_mutex_unlock(&audio_lock);
            if (!done) {
                atomic_store(&audio_ended, 1);
                host_sleep_ms(250);
            }
        }
        atomic_store(&audio_opening, 0);
    } while (atomic_load(&audio_ended) && !atomic_exchange(&audio_opening, 1));    /* the new one ended meanwhile */
    return NULL;
}

/* takes no lock: a close, which can hold it, waits for this */
static void audio_error(AAudioStream *s, void *user, aaudio_result_t error)
{
    pthread_t t;
    (void)s;
    (void)user;
    (void)error;
    atomic_store(&audio_ended, 1);
    if (atomic_exchange(&audio_opening, 1))
        return;
    if (pthread_create(&t, NULL, audio_again, NULL) == 0)
        pthread_detach(t);
    else
        atomic_store(&audio_opening, 0);
}

/* under audio_lock */
static int stream_open(void)
{
    AAudioStreamBuilder *b;
    if (AAudio_createStreamBuilder(&b) != AAUDIO_OK)
        return 0;
    xruns = 0;
    AAudioStreamBuilder_setFormat(b, AAUDIO_FORMAT_PCM_FLOAT);
    AAudioStreamBuilder_setChannelCount(b, 2);
    AAudioStreamBuilder_setSampleRate(b, arate);
    AAudioStreamBuilder_setPerformanceMode(b, AAUDIO_PERFORMANCE_MODE_LOW_LATENCY);
    AAudioStreamBuilder_setDataCallback(b, audio_cb, NULL);
    AAudioStreamBuilder_setErrorCallback(b, audio_error, NULL);
    if (AAudioStreamBuilder_openStream(b, &stream) != AAUDIO_OK) {
        AAudioStreamBuilder_delete(b);
        stream = NULL;
        return 0;
    }
    AAudioStreamBuilder_delete(b);
    if (audio_held || AAudioStream_requestStart(stream) == AAUDIO_OK)
        return 1;
    AAudioStream_close(stream);
    stream = NULL;
    return 0;
}

int host_audio_open(int rate, host_audio_fn fn, void *user)
{
    int open;
    pthread_mutex_lock(&audio_lock);
    afn = fn;
    auser = user;
    arate = rate;
    open = audio_wanted = stream_open();
    pthread_mutex_unlock(&audio_lock);
    return open;
}

void host_audio_close(void)
{
    AAudioStream *s;
    pthread_mutex_lock(&audio_lock);
    audio_wanted = 0;
    s = stream;
    stream = NULL;
    pthread_mutex_unlock(&audio_lock);
    if (s) {                            /* not under the lock: the close waits for the callbacks */
        AAudioStream_requestStop(s);
        AAudioStream_close(s);
    }
}

/* A stream that died meanwhile, as with headphones pulled out, tells when it is started again. */
void host_audio_hold(int on)
{
    int failed = 0;
    pthread_mutex_lock(&audio_lock);
    audio_held = on;
    if (stream && on)
        AAudioStream_requestPause(stream);
    else if (stream)
        failed = AAudioStream_requestStart(stream) != AAUDIO_OK;
    pthread_mutex_unlock(&audio_lock);
    if (failed)
        audio_error(NULL, NULL, AAUDIO_ERROR_DISCONNECTED);
}

void *host_vulkan_loader(void)
{
    void *h = dlopen("libvulkan.so", RTLD_NOW);
    return h ? dlsym(h, "vkGetInstanceProcAddr") : NULL;
}

/* ---- the package's assets ---- */
void *host_asset_open(const char *path) { return AAssetManager_open(app->activity->assetManager, path, AASSET_MODE_STREAMING); }
uint32_t host_asset_read(void *a, void *data, uint32_t size) { int n = AAsset_read((AAsset *)a, data, size); return n < 0 ? 0u : (uint32_t)n; }
void host_asset_close(void *a) { AAsset_close((AAsset *)a); }
