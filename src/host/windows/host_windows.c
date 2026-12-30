/* host_windows.c: the Windows host -- a window, the keyboard and game
 * controllers, sound out. The counterpart of host/macos/host_macos.m;
 * host/win32 under it supplies time and files.
 *
 * The engine's system thread is the main thread and keeps its own loop
 * (nshvc_run), so this host never runs a message loop of its own:
 * host_poll_event drains the real queue. Frames are drawn on the window by
 * the renderer (render/vulkan or render/d3d12, host_window_handle).
 *
 *   keys      a key message's virtual key; Alt+Enter and F11 switch the
 *             window between full screen and a window (the game never
 *             sees them), as the game's own switch does
 *             (host_window_set_full_screen)
 *   sound     WASAPI, shared mode, 32-bit float, on its own thread
 *   pads      XInput's controllers
 *
 * PORT_SAVEDIR names the save folder (default %APPDATA%\<app>). A GUI exe
 * has no console: what the game reports goes to log.txt in the save folder
 * (PORT_LOGFILE names another file; 0 keeps stderr).
 */
#define WIN32_LEAN_AND_MEAN
#define COBJMACROS
#define CINTERFACE
#include <windows.h>
#include <initguid.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <shlobj.h>
#include <dxgi1_6.h>
#include <xinput.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "host.h"

static char s_save[2 * MAX_PATH];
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
static void exe_dir(char *out, size_t n)
{
    char *s;
    GetModuleFileNameA(NULL, out, (DWORD)n);
    s = strrchr(out, '\\');
    if (s)
        *s = 0;
}

static void log_open(void)
{
    char path[2 * MAX_PATH + 16];
    const char *e = getenv("PORT_LOGFILE");
    if (e && e[0] == '0')
        return;
    if (e)
        snprintf(path, sizeof path, "%s", e);
    else
        snprintf(path, sizeof path, "%s\\log.txt", s_save);
    if (freopen(path, "w", stderr))
        setvbuf(stderr, NULL, _IONBF, 0);
}

void host_init(int argc, char **argv)
{
    const char *e;
    char here[MAX_PATH], note[2 * MAX_PATH + 256] = "";
    (void)argc;
    (void)argv;
    exe_dir(here, sizeof here);
    e = getenv("PORT_SAVEDIR");
    if (e) {
        snprintf(s_save, sizeof s_save, "%s", e);
    } else {
        char app[MAX_PATH], old[2 * MAX_PATH], want[2 * MAX_PATH];
        if (SHGetFolderPathA(NULL, CSIDL_APPDATA, NULL, 0, app) == S_OK)
            snprintf(old, sizeof old, "%s\\%s", app, s_app_dir);
        else
            snprintf(old, sizeof old, "%s\\save", here);
        /* (6.12) the program's own folder when the game asked and it can be written, else the system's */
        snprintf(want, sizeof want, "%s\\save", here);
        if (s_want_in_game && strcmp(want, old))
            s_in_game = host_save_place(want, old, s_save, sizeof s_save, note, sizeof note);
        else
            snprintf(s_save, sizeof s_save, "%s", old);
    }
    host_mkdir(s_save);
    log_open();
    if (note[0])
        fprintf(stderr, "%s\n", note);
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
}

void host_shutdown(void)
{
    host_audio_close();
    host_window_close();
}

const char *host_save_dir(void) { return s_save; }

const char *host_resource_dir(void)
{
    static char here[MAX_PATH];
    const char *e = getenv("PORT_RESDIR");
    if (e)
        return e;
    if (!here[0])
        exe_dir(here, sizeof here);
    return here;
}

/* ---- the event queue the window fills and host_poll_event drains ------------------- */
#define QMAX 256
static host_event s_q[QMAX];
static int s_qh, s_qt;
static uint8_t s_held[256];          /* by virtual key: held */

static void qpush(const host_event *e)
{
    int n = (s_qt + 1) % QMAX;
    if (n != s_qh) {
        s_q[s_qt] = *e;
        s_qt = n;
    }
}

static void key_event(WPARAM vk, int down)
{
    host_event e;
    if (vk >= 256 || s_held[vk] == down)
        return;                       /* auto-repeat */
    s_held[vk] = (uint8_t)down;
    memset(&e, 0, sizeof e);
    e.type = HOST_EV_KEY;
    e.vk = (int)vk;
    e.down = down;
    qpush(&e);
}

/* ---- the window ----------------------------------------------------------------- */
static HWND s_win;
/* The pointer over the game's window is hidden once it has been still (no move, no button) for POINTER_IDLE_NS, and shown at its
   next move: a game is played with keys and pads, and a pointer left over the picture is in the way; a menu the pointer can use
   gets it back as soon as the mouse moves. */
#define POINTER_IDLE_NS 2000000000ull
static uint64_t s_pointer_moved;      /* when the pointer last moved or a button changed */
static int s_pointer_hidden;
static uint64_t s_light_seen;           /* when the display's light was last looked at; 0: look again now */
static LPARAM s_pointer_at = -1;        /* where WM_MOUSEMOVE last put it: Windows sends one with no move too */
static void (*s_watch)(void);  /* told when the window changes size, minimised or back (the window's thread) */

/* Each monitor's own pixels: a process aware only of the system's DPI is drawn at
   the primary monitor's scale and stretched by Windows on the others. The calls
   looked up: Windows 10 1703's and 1607's, the system's scale before them. */
static void dpi_aware(void)
{
    typedef BOOL (WINAPI *SetContext)(HANDLE);
    HMODULE u = GetModuleHandleA("user32.dll");
    SetContext set = u ? (SetContext)(void *)GetProcAddress(u, "SetProcessDpiAwarenessContext") : NULL;
    if (!set || !set((HANDLE)(INT_PTR)-4))    /* DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2 */
        SetProcessDPIAware();
}

/* the dots per inch of the monitor window h is on */
static int window_dpi(HWND h)
{
    typedef UINT (WINAPI *GetDpi)(HWND);
    static GetDpi get;
    static int looked;
    int dpi = 0;
    HDC dc;
    if (!looked) {
        HMODULE u = GetModuleHandleA("user32.dll");
        get = u ? (GetDpi)(void *)GetProcAddress(u, "GetDpiForWindow") : NULL;
        looked = 1;
    }
    if (get)
        dpi = (int)get(h);
    if (dpi <= 0 && (dc = GetDC(h)) != NULL) {
        dpi = GetDeviceCaps(dc, LOGPIXELSX);
        ReleaseDC(h, dc);
    }
    return dpi > 0 ? dpi : 96;
}

/* full screen: the window, borderless, covering its monitor; the window's
   place before it, to go back to. s_full: which it is, for any thread */
static WINDOWPLACEMENT s_place;
static volatile LONG s_full;

static void toggle_full_screen(void)
{
    DWORD style = (DWORD)GetWindowLongA(s_win, GWL_STYLE);
    MONITORINFO mi;
    if (style & WS_OVERLAPPEDWINDOW) {
        s_place.length = sizeof s_place;
        mi.cbSize = sizeof mi;
        if (!GetWindowPlacement(s_win, &s_place) ||
            !GetMonitorInfoA(MonitorFromWindow(s_win, MONITOR_DEFAULTTOPRIMARY), &mi))
            return;
        /* back as it was, maximised or not; never hidden, as a window not yet shown reads */
        if (s_place.showCmd != SW_SHOWMAXIMIZED)
            s_place.showCmd = SW_SHOWNORMAL;
        InterlockedExchange(&s_full, 1);
        SetWindowLongA(s_win, GWL_STYLE, (LONG)(style & ~WS_OVERLAPPEDWINDOW));
        SetWindowPos(s_win, HWND_TOP, mi.rcMonitor.left, mi.rcMonitor.top, mi.rcMonitor.right - mi.rcMonitor.left,
                     mi.rcMonitor.bottom - mi.rcMonitor.top, SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    } else {
        InterlockedExchange(&s_full, 0);
        SetWindowLongA(s_win, GWL_STYLE, (LONG)(style | WS_OVERLAPPEDWINDOW));
        SetWindowPlacement(s_win, &s_place);
        SetWindowPos(s_win, NULL, 0, 0, 0, 0,
                     SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_NOOWNERZORDER | SWP_FRAMECHANGED);
    }
}

/* while there is a window (none headless) */
int host_full_screen_switch(void) { return s_win != NULL; }
int host_window_full_screen(void) { return (int)InterlockedCompareExchange(&s_full, 0, 0); }
/* on the window's thread: its style says which it is now. Before the
   window is shown, the switch neither shows it nor is seen: it opens as set */
void host_window_set_full_screen(int on)
{
    if (s_win && !((DWORD)GetWindowLongA(s_win, GWL_STYLE) & WS_OVERLAPPEDWINDOW) != !!on)
        toggle_full_screen();
}

/* the mouse: where the pointer is (points, from the client area's top
   left), how far it moved since the last, the buttons held */
static void pointer_event(HWND h, WPARAM wp, LPARAM lp)
{
    static int have;
    static float lx, ly;
    host_event e;
    float s = 96.0f / (float)window_dpi(h);
    memset(&e, 0, sizeof e);
    e.type = HOST_EV_MOUSE;
    e.x = (float)(short)LOWORD(lp) * s;
    e.y = (float)(short)HIWORD(lp) * s;
    if (have) {
        e.dx = e.x - lx;
        e.dy = e.y - ly;
    }
    have = 1;
    lx = e.x;
    ly = e.y;
    e.buttons = ((wp & MK_LBUTTON) ? 1 : 0) | ((wp & MK_RBUTTON) ? 2 : 0) | ((wp & MK_MBUTTON) ? 4 : 0);
    qpush(&e);
}

static volatile LONG s_rate_hz;        /* host_display_rate */
static volatile LONG s_across, s_down; /* host_display_pixels */
static int s_rate_changed;              /* the displays did, since it was looked at */

static LRESULT CALLBACK wnd_proc(HWND h, UINT m, WPARAM wp, LPARAM lp)
{
    host_event e;
    memset(&e, 0, sizeof e);
    switch (m) {
    case WM_KEYDOWN:
    case WM_SYSKEYDOWN:
        /* Alt+Enter (bit 29: Alt held) and F11; bit 30: a repeat */
        if (wp == VK_F11 || (wp == VK_RETURN && m == WM_SYSKEYDOWN && (lp & (1 << 29)))) {
            if (!(lp & (1 << 30)))
                toggle_full_screen();
            return 0;
        }
        key_event(wp, 1);
        if (m == WM_SYSKEYDOWN && wp != VK_F4)
            return 0;                 /* Alt alone must not open the window menu */
        break;
    case WM_KEYUP:
    case WM_SYSKEYUP:
        key_event(wp, 0);
        return 0;
    case WM_SYSCHAR:
        return 0;                     /* Alt+key: no beep for a missing menu */
    case WM_SETFOCUS:
    case WM_KILLFOCUS: {
        int i;
        if (m == WM_KILLFOCUS)        /* keys held when focus leaves go up */
            for (i = 0; i < 256; i++)
                if (s_held[i])
                    key_event((WPARAM)i, 0);
        e.type = HOST_EV_FOCUS;
        e.down = m == WM_SETFOCUS;
        qpush(&e);
        return 0;
    }
    case WM_SIZE:                     /* a new size, minimised or back: the renderer told */
        if (s_watch)
            s_watch();
        break;
    case WM_CLOSE:
        e.type = HOST_EV_CLOSE;
        qpush(&e);
        return 0;                     /* the game decides */
    case WM_DISPLAYCHANGE:
        s_rate_changed = 1;
        s_light_seen = 0;
        break;
    case WM_ERASEBKGND:
        return 1;
    case WM_DPICHANGED: {             /* on a monitor of another scale: a window at the size Windows suggests, full screen its monitor */
        const RECT *to = (const RECT *)lp;
        MONITORINFO mi;
        mi.cbSize = sizeof mi;
        if (!((DWORD)GetWindowLongA(h, GWL_STYLE) & WS_OVERLAPPEDWINDOW) &&
            GetMonitorInfoA(MonitorFromRect(to, MONITOR_DEFAULTTONEAREST), &mi))
            to = &mi.rcMonitor;
        SetWindowPos(h, NULL, to->left, to->top, to->right - to->left, to->bottom - to->top, SWP_NOZORDER | SWP_NOACTIVATE);
        return 0;
    }
    case WM_MOUSEMOVE:
    case WM_LBUTTONDOWN: case WM_LBUTTONUP:
    case WM_RBUTTONDOWN: case WM_RBUTTONUP:
    case WM_MBUTTONDOWN: case WM_MBUTTONUP:
        if (m != WM_MOUSEMOVE || lp != s_pointer_at) {
            s_pointer_moved = host_ticks_ns();
            if (s_pointer_hidden) {
                s_pointer_hidden = 0;
                SetCursor(LoadCursor(NULL, IDC_ARROW));
            }
        }
        if (m == WM_MOUSEMOVE)
            s_pointer_at = lp;
        pointer_event(h, wp, lp);
        return 0;
    case WM_SETCURSOR:                /* over the picture while hidden: none */
        if (s_pointer_hidden && LOWORD(lp) == HTCLIENT) {
            SetCursor(NULL);
            return TRUE;
        }
        break;
    case WM_MOUSEWHEEL:               /* in lines (WHEEL_DELTA a notch), positive up and right */
    case 0x020E:                      /* WM_MOUSEHWHEEL */
        e.type = HOST_EV_WHEEL;
        if (m == WM_MOUSEWHEEL)
            e.dy = (float)GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA;
        else
            e.dx = (float)GET_WHEEL_DELTA_WPARAM(wp) / (float)WHEEL_DELTA;
        qpush(&e);
        return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}

int host_window_open(int width, int height, const char *title)
{
    WNDCLASSA wc;
    RECT r;
    DWORD style = WS_OVERLAPPEDWINDOW;
    if (s_win)
        return 1;
    memset(&wc, 0, sizeof wc);
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = GetModuleHandleA(NULL);
    wc.hCursor = LoadCursor(NULL, IDC_ARROW);
    wc.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
    wc.hIcon = LoadIconA(wc.hInstance, MAKEINTRESOURCEA(1));
    wc.lpszClassName = "PortGameWindow";
    RegisterClassA(&wc);
    dpi_aware();
    r.left = r.top = 0;
    r.right = width * 3;
    r.bottom = height * 3;
    AdjustWindowRect(&r, style, FALSE);
    s_win = CreateWindowA("PortGameWindow", title ? title : s_app_title, style, CW_USEDEFAULT, CW_USEDEFAULT,
                          r.right - r.left, r.bottom - r.top, NULL, NULL, wc.hInstance, NULL);
    if (!s_win)
        return 0;
    return 1;
}

static void rate_look(void);
void host_window_show(void)
{
    if (!s_win)
        return;
    ShowWindow(s_win, SW_SHOW);
    SetForegroundWindow(s_win);
    rate_look();                /* known before the first picture */
}

void host_window_close(void)
{
    if (s_win) {
        DestroyWindow(s_win);
        s_win = NULL;
    }
}

/* vkGetInstanceProcAddr, the Vulkan library being loaded here (render/vulkan): NULL
   on a computer without it */
void *host_vulkan_loader(void)
{
    HMODULE v = LoadLibraryA("vulkan-1.dll");
    return v ? (void *)GetProcAddress(v, "vkGetInstanceProcAddr") : NULL;
}

int host_window_visible(void)
{
    return s_win && IsWindowVisible(s_win) && !IsIconic(s_win);
}

/* the window for a renderer that draws on it (render/vulkan, render/d3d12):
   its HWND, its client area in pixels, the module */
void *host_window_handle(void) { return (void *)s_win; }
void host_window_pixels(int *w, int *h);
int host_windowed(void) { return s_win != NULL; }
/* the window lasts until it is closed, after the renderer: nothing to wait for */
void *host_window_take(int *w, int *h)
{
    int a, b;
    host_window_pixels(&a, &b);
    if (w)
        *w = a;
    if (h)
        *h = b;
    return (void *)s_win;
}
void host_window_give(void *kept) { (void)kept; }
void host_window_watch(void (*changed)(void)) { s_watch = changed; }
void *host_win32_instance(void) { return (void *)GetModuleHandleA(NULL); }

/* both from one reading of the window: points are pixels at its dots per inch over 96 */
void host_window_sizes(int *pw, int *ph, float *tw, float *th)
{
    int dpi = s_win ? window_dpi(s_win) : 96;
    host_window_pixels(pw, ph);
    *tw = (float)*pw * 96.0f / (float)dpi;
    *th = (float)*ph * 96.0f / (float)dpi;
}

double host_display_hz(void) { return 0; }
double host_display_rate(void) { return (double)InterlockedCompareExchange(&s_rate_hz, 0, 0); }
void host_display_pixels(int *w, int *h)
{
    *w = (int)InterlockedCompareExchange(&s_across, 0, 0);
    *h = (int)InterlockedCompareExchange(&s_down, 0, 0);
}
int host_phone(void) { return 0; }

/* (6.9) the dots per inch of the monitor the window is on, over 96 */
float host_display_scale(void)
{
    return s_win ? (float)window_dpi(s_win) / 96.0f : 1.0f;
}

/* points: pixels at the display's dots per inch over 96 */
void host_window_points(float *w, float *h)
{
    int pw, ph, dpi = s_win ? window_dpi(s_win) : 96;
    host_window_pixels(&pw, &ph);
    *w = (float)pw * 96.0f / (float)dpi;
    *h = (float)ph * 96.0f / (float)dpi;
}

void host_window_pixels(int *w, int *h)
{
    RECT r;
    *w = *h = 0;
    if (s_win && GetClientRect(s_win, &r)) {
        *w = r.right - r.left;
        *h = r.bottom - r.top;
    }
}

/* still long enough and over the window's picture: hidden (WM_SETCURSOR keeps it so until it moves) */
static void pointer_idle(void);

/* ---- the display's light ------------------------------------------------------------ */
static SRWLOCK s_light_lock = SRWLOCK_INIT;
static host_light s_light = { 0, 1, 1 };
static HMONITOR s_light_on;             /* the monitor these are of, while s_dxgi is current */
static IDXGIFactory1 *s_dxgi;
static float s_light_most;              /* its brightest, in nits; 0: it shows nothing above white (HDR off, or none) */

/* the white Windows gives everything that is not HDR on this monitor, in scRGB (80 nits), as the player set it; 0 unknown */
static float white_of(HMONITOR on)
{
    DISPLAYCONFIG_PATH_INFO *paths;
    DISPLAYCONFIG_MODE_INFO *modes;
    UINT32 np = 0, nm = 0, i;
    MONITORINFOEXW mi;
    float white = 0;
    mi.cbSize = sizeof mi;
    if (!GetMonitorInfoW(on, (MONITORINFO *)&mi) || GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &np, &nm) != ERROR_SUCCESS)
        return 0;
    paths = (DISPLAYCONFIG_PATH_INFO *)calloc(np + 1, sizeof *paths);
    modes = (DISPLAYCONFIG_MODE_INFO *)calloc(nm + 1, sizeof *modes);
    if (paths && modes && QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &np, paths, &nm, modes, NULL) == ERROR_SUCCESS)
        for (i = 0; i < np && !(white > 0); i++) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME name;
            DISPLAYCONFIG_SDR_WHITE_LEVEL level;
            memset(&name, 0, sizeof name);
            name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            name.header.size = sizeof name;
            name.header.adapterId = paths[i].sourceInfo.adapterId;
            name.header.id = paths[i].sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&name.header) != ERROR_SUCCESS || wcscmp(name.viewGdiDeviceName, mi.szDevice))
                continue;
            memset(&level, 0, sizeof level);
            level.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SDR_WHITE_LEVEL;
            level.header.size = sizeof level;
            level.header.adapterId = paths[i].targetInfo.adapterId;
            level.header.id = paths[i].targetInfo.id;
            if (DisplayConfigGetDeviceInfo(&level.header) == ERROR_SUCCESS)
                white = (float)level.SDRWhiteLevel / 1000.0f;
        }
    free(paths);
    free(modes);
    return white;
}

/* the monitor's brightest as DXGI has it, 0 unless Windows drives it in HDR now */
static float most_of(HMONITOR on)
{
    IDXGIAdapter1 *a;
    float most = 0;
    UINT i, k;
    for (i = 0; SUCCEEDED(IDXGIFactory1_EnumAdapters1(s_dxgi, i, &a)); i++) {
        IDXGIOutput *o;
        for (k = 0; SUCCEEDED(IDXGIAdapter1_EnumOutputs(a, k, &o)); k++) {
            IDXGIOutput6 *o6 = NULL;
            DXGI_OUTPUT_DESC1 d;
            if (SUCCEEDED(IDXGIOutput_QueryInterface(o, &IID_IDXGIOutput6, (void **)&o6))) {
                if (SUCCEEDED(IDXGIOutput6_GetDesc1(o6, &d)) && d.Monitor == on && d.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020)
                    most = d.MaxLuminance;
                IDXGIOutput6_Release(o6);
            }
            IDXGIOutput_Release(o);
        }
        IDXGIAdapter1_Release(a);
    }
    return most;
}

/* The monitor's refreshes a second by its settings; 0 where Windows moves between two rates by itself (Windows 11's dynamic refresh
   rate). One that follows the game's pictures (G-Sync, FreeSync) is not told from any other. */
#ifndef DISPLAYCONFIG_PATH_BOOST_REFRESH_RATE
#define DISPLAYCONFIG_PATH_BOOST_REFRESH_RATE 0x00000010
#endif
#ifndef QDC_VIRTUAL_REFRESH_RATE_AWARE
#define QDC_VIRTUAL_REFRESH_RATE_AWARE 0x00000040
#endif
static LONG rate_of(HMONITOR on)
{
    const UINT32 which = QDC_ONLY_ACTIVE_PATHS | QDC_VIRTUAL_REFRESH_RATE_AWARE;      /* refused before Windows 11, which has none */
    DISPLAYCONFIG_PATH_INFO *paths;
    DISPLAYCONFIG_MODE_INFO *modes;
    UINT32 np = 0, nm = 0, i;
    MONITORINFOEXW mi;
    DEVMODEW now;
    LONG hz = 0;
    mi.cbSize = sizeof mi;
    memset(&now, 0, sizeof now);
    now.dmSize = sizeof now;
    if (!GetMonitorInfoW(on, (MONITORINFO *)&mi) || !EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &now))
        return 0;
    if (now.dmDisplayFrequency > 1)     /* 0 and 1: the hardware's own, not known */
        hz = (LONG)now.dmDisplayFrequency;
    if (GetDisplayConfigBufferSizes(which, &np, &nm) != ERROR_SUCCESS)
        return hz;
    paths = (DISPLAYCONFIG_PATH_INFO *)calloc(np + 1, sizeof *paths);
    modes = (DISPLAYCONFIG_MODE_INFO *)calloc(nm + 1, sizeof *modes);
    if (paths && modes && QueryDisplayConfig(which, &np, paths, &nm, modes, NULL) == ERROR_SUCCESS)
        for (i = 0; i < np; i++) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME name;
            memset(&name, 0, sizeof name);
            name.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            name.header.size = sizeof name;
            name.header.adapterId = paths[i].sourceInfo.adapterId;
            name.header.id = paths[i].sourceInfo.id;
            if ((paths[i].flags & DISPLAYCONFIG_PATH_BOOST_REFRESH_RATE) && DisplayConfigGetDeviceInfo(&name.header) == ERROR_SUCCESS &&
                !wcscmp(name.viewGdiDeviceName, mi.szDevice))
                hz = 0;
        }
    free(paths);
    free(modes);
    return hz;
}

/* on the window's thread: asked when the window is on another monitor, or the displays changed, and at no other time */
static void rate_look(void)
{
    static HMONITOR of;
    HMONITOR on = s_win ? MonitorFromWindow(s_win, MONITOR_DEFAULTTONEAREST) : NULL;
    MONITORINFO mi;
    if (!on || (on == of && !s_rate_changed))
        return;
    of = on;
    s_rate_changed = 0;
    mi.cbSize = sizeof mi;
    if (GetMonitorInfoW(on, &mi)) {
        InterlockedExchange(&s_across, mi.rcMonitor.right - mi.rcMonitor.left);
        InterlockedExchange(&s_down, mi.rcMonitor.bottom - mi.rcMonitor.top);
    }
    InterlockedExchange(&s_rate_hz, rate_of(on));
}

/* once a second, and when the displays change, on the window's thread: a factory goes stale when a display does (HDR switched on
   or off among it), and only then is what it said asked again; the player's white can move at any time */
static void light_look(void)
{
    static HRESULT (WINAPI *make)(REFIID, void **);
    static int looked;
    host_light l = { 0, 1, 1 };
    HMONITOR on;
    float white;
    if (!s_win || (s_light_seen && host_ticks_ns() - s_light_seen < 1000000000ull))
        return;
    s_light_seen = host_ticks_ns();
    if (!looked) {
        HMODULE m = LoadLibraryA("dxgi.dll");
        looked = 1;
        if (m)
            make = (HRESULT (WINAPI *)(REFIID, void **))(void *)GetProcAddress(m, "CreateDXGIFactory1");
    }
    if (!make)
        return;
    on = MonitorFromWindow(s_win, MONITOR_DEFAULTTONEAREST);
    if (!s_dxgi || on != s_light_on || !IDXGIFactory1_IsCurrent(s_dxgi)) {
        if (s_dxgi)
            IDXGIFactory1_Release(s_dxgi);
        s_dxgi = NULL;
        s_light_most = 0;
        if (SUCCEEDED(make(&IID_IDXGIFactory1, (void **)&s_dxgi)))
            s_light_most = most_of(on);
        s_light_on = on;
    }
    if (s_light_most > 0 && (white = white_of(on)) > 0) {
        l.hdr = 1;
        l.white = white;
        l.headroom = s_light_most / (white * 80.0f);
        if (l.headroom < 1)
            l.headroom = 1;
    }
    AcquireSRWLockExclusive(&s_light_lock);
    s_light = l;
    ReleaseSRWLockExclusive(&s_light_lock);
}

void host_display_light(host_light *l)
{
    AcquireSRWLockShared(&s_light_lock);
    *l = s_light;
    ReleaseSRWLockShared(&s_light_lock);
}

static void pointer_idle(void)
{
    POINT p;
    RECT r;
    if (!s_win || s_pointer_hidden || host_ticks_ns() - s_pointer_moved <= POINTER_IDLE_NS)
        return;
    if (!GetCursorPos(&p) || WindowFromPoint(p) != s_win || !ScreenToClient(s_win, &p) || !GetClientRect(s_win, &r) || !PtInRect(&r, p))
        return;
    s_pointer_hidden = 1;
    SetCursor(NULL);
}

int host_poll_event(host_event *ev, uint32_t wait_ms)
{
    MSG m;
    pointer_idle();
    light_look();
    rate_look();
    while (s_qh == s_qt) {
        if (PeekMessageA(&m, NULL, 0, 0, PM_REMOVE)) {
            TranslateMessage(&m);
            DispatchMessageA(&m);
            continue;
        }
        if (wait_ms == 0)
            return 0;
        if (MsgWaitForMultipleObjects(0, NULL, FALSE, wait_ms == 0xFFFFFFFFu ? INFINITE : wait_ms, QS_ALLINPUT) == WAIT_TIMEOUT)
            return 0;
        wait_ms = 0;
    }
    *ev = s_q[s_qh];
    s_qh = (s_qh + 1) % QMAX;
    return 1;
}

void host_message_box(const char *text, const char *caption)
{
    MessageBoxA(s_win, text ? text : "", caption ? caption : s_app_title, MB_OK);
}

/* ---- audio out: WASAPI ------------------------------------------------------------ */
/* KSDATAFORMAT_SUBTYPE_IEEE_FLOAT (ksmedia.h), spelled here */
static const GUID k_subtype_float = { 0x00000003, 0x0000, 0x0010, { 0x80, 0x00, 0x00, 0xAA, 0x00, 0x38, 0x9B, 0x71 } };
static IAudioClient        *s_ac;
static IAudioRenderClient  *s_rc;
static HANDLE               s_aev, s_athread;
static volatile LONG        s_astop;
static host_audio_fn        s_afn;
static void                *s_auser;
static UINT32               s_abuf;
static int                  s_ach;

static int                  s_arate;

static void device_close(void)
{
    if (s_ac)
        IAudioClient_Stop(s_ac);
    if (s_rc)
        IAudioRenderClient_Release(s_rc);
    if (s_ac)
        IAudioClient_Release(s_ac);
    s_ac = NULL;
    s_rc = NULL;
}

/* the default device, started; 0 when there is none that can be */
static int device_open(void)
{
    IMMDeviceEnumerator *en = NULL;
    IMMDevice *dev = NULL;
    WAVEFORMATEXTENSIBLE wf;
    WAVEFORMATEX *mix = NULL;
    HRESULT r;
    if (FAILED(CoCreateInstance(&CLSID_MMDeviceEnumerator, NULL, CLSCTX_ALL, &IID_IMMDeviceEnumerator, (void **)&en)))
        return 0;
    r = IMMDeviceEnumerator_GetDefaultAudioEndpoint(en, eRender, eConsole, &dev);
    IMMDeviceEnumerator_Release(en);
    if (FAILED(r))
        return 0;
    r = IMMDevice_Activate(dev, &IID_IAudioClient, CLSCTX_ALL, NULL, (void **)&s_ac);
    IMMDevice_Release(dev);
    if (FAILED(r)) {
        s_ac = NULL;
        return 0;
    }
    if (FAILED(IAudioClient_GetMixFormat(s_ac, &mix)))
        mix = NULL;
    /* float at the mixer's rate; the shared-mode engine converts */
    memset(&wf, 0, sizeof wf);
    wf.Format.wFormatTag = WAVE_FORMAT_EXTENSIBLE;
    wf.Format.nChannels = (WORD)(mix && mix->nChannels ? mix->nChannels : 2);
    wf.Format.nSamplesPerSec = (DWORD)s_arate;
    wf.Format.wBitsPerSample = 32;
    wf.Format.nBlockAlign = (WORD)(wf.Format.nChannels * 4);
    wf.Format.nAvgBytesPerSec = wf.Format.nSamplesPerSec * wf.Format.nBlockAlign;
    wf.Format.cbSize = 22;
    wf.Samples.wValidBitsPerSample = 32;
    wf.dwChannelMask = wf.Format.nChannels == 2 ? (SPEAKER_FRONT_LEFT | SPEAKER_FRONT_RIGHT)
                       : mix && mix->wFormatTag == WAVE_FORMAT_EXTENSIBLE ? ((WAVEFORMATEXTENSIBLE *)mix)->dwChannelMask : 0;
    wf.SubFormat = k_subtype_float;
    if (mix)
        CoTaskMemFree(mix);
    s_ach = wf.Format.nChannels;
    if (FAILED(IAudioClient_Initialize(s_ac, AUDCLNT_SHAREMODE_SHARED,
                                       AUDCLNT_STREAMFLAGS_EVENTCALLBACK | AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM |
                                       AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
                                       500000, 0, (WAVEFORMATEX *)&wf, NULL)) ||
        FAILED(IAudioClient_GetBufferSize(s_ac, &s_abuf)) ||
        FAILED(IAudioClient_GetService(s_ac, &IID_IAudioRenderClient, (void **)&s_rc)) ||
        FAILED(IAudioClient_SetEventHandle(s_ac, s_aev)) ||
        FAILED(IAudioClient_Start(s_ac))) {
        device_close();
        return 0;
    }
    return 1;
}

/* what the device has room for; 0 when it takes no more, as one that was unplugged or changed */
static int device_fill(void)
{
    static float tmp[2 * 4096];
    UINT32 pad = 0, n, k;
    BYTE *buf;
    if (FAILED(IAudioClient_GetCurrentPadding(s_ac, &pad)))
        return 0;
    n = s_abuf - pad;
    while (n > 0) {
        UINT32 m = n > 4096 ? 4096 : n;
        if (FAILED(IAudioRenderClient_GetBuffer(s_rc, m, &buf)))
            return 0;
        s_afn(tmp, (int)m, s_auser);
        /* the mixer is stereo; the device may have more channels */
        for (k = 0; k < m; k++) {
            float *o = (float *)buf + (size_t)k * (size_t)s_ach;
            int c;
            o[0] = tmp[2 * k];
            if (s_ach > 1)
                o[1] = tmp[2 * k + 1];
            for (c = 2; c < s_ach; c++)
                o[c] = 0;
        }
        if (FAILED(IAudioRenderClient_ReleaseBuffer(s_rc, m, 0)))
            return 0;
        n -= m;
    }
    return 1;
}

/* With no device the music goes on at its own rate, unheard, until there is one again; tried twice a second. */
static void device_wait(void)
{
    static float tmp[2 * 4096];
    ULONGLONG t0 = GetTickCount64(), done = 0;
    while (!s_astop) {
        ULONGLONG ms = GetTickCount64() - t0, due = ms * (ULONGLONG)s_arate / 1000;
        if (ms >= 500 && device_open())
            return;
        if (ms >= 500) {
            t0 = GetTickCount64();
            done = 0;
            continue;
        }
        while (done < due) {
            int m = due - done > 4096 ? 4096 : (int)(due - done);
            s_afn(tmp, m, s_auser);
            done += (ULONGLONG)m;
        }
        Sleep(10);
    }
}

/* the system's own priority for sound (MMCSS), before the threads of the game and of others; avrt.dll loaded as it is asked for */
static void audio_first(void)
{
    typedef HANDLE (WINAPI *Set)(LPCSTR, LPDWORD);
    HMODULE avrt = LoadLibraryA("avrt.dll");
    Set set = avrt ? (Set)(void *)GetProcAddress(avrt, "AvSetMmThreadCharacteristicsA") : NULL;
    DWORD task = 0;
    if (!set || !set("Pro Audio", &task))
        SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_TIME_CRITICAL);
}

static DWORD WINAPI audio_main(LPVOID p)
{
    (void)p;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    audio_first();
    while (!s_astop) {
        WaitForSingleObject(s_aev, 100);
        if (!s_astop && !device_fill()) {
            device_close();
            device_wait();
        }
    }
    return 0;
}

int host_audio_open(int rate, host_audio_fn fn, void *user)
{
    if (s_athread)
        return 1;
    s_afn = fn;
    s_auser = user;
    s_arate = rate;
    s_astop = 0;
    s_aev = CreateEventA(NULL, FALSE, FALSE, NULL);
    if (!s_aev || !device_open()) {
        if (s_aev)
            CloseHandle(s_aev);
        s_aev = NULL;
        return 0;
    }
    s_athread = CreateThread(NULL, 0, audio_main, NULL, 0, NULL);
    if (!s_athread) {
        device_close();
        CloseHandle(s_aev);
        s_aev = NULL;
        return 0;
    }
    return 1;
}

void host_audio_close(void)
{
    if (!s_athread)
        return;
    InterlockedExchange(&s_astop, 1);
    SetEvent(s_aev);
    WaitForSingleObject(s_athread, INFINITE);
    CloseHandle(s_athread);
    s_athread = NULL;
    device_close();
    CloseHandle(s_aev);
    s_aev = NULL;
}
void host_audio_hold(int on) { (void)on; }

/* ---- game controllers: XInput, and the others through pad_wgi.c ------------------- */
int pad_wgi_read(int index, host_pad *o);

static float pad_axis(int v)
{
    float f = v / 32767.0f;
    return f < -1 ? -1 : f > 1 ? 1 : f;
}

/* engine controller `index` is XInput slot `index` (0-3), so a pad keeps its
   index while others come and go; 4-7 are the other controllers (pad_wgi.c). A slot is polled once per call; one with no
   pad is looked at again about once a second, as XInputGetState on an empty
   slot is slow */
int host_pad_read(int index, host_pad *o)
{
    static int slot_on[XUSER_MAX_COUNT];
    static ULONGLONG slot_probe[XUSER_MAX_COUNT];
    XINPUT_STATE st;
    const XINPUT_GAMEPAD *g;
    unsigned b = 0;
    memset(o, 0, sizeof *o);
    if (index >= XUSER_MAX_COUNT)       /* the controllers that are not XInput's follow its slots */
        return pad_wgi_read(index - XUSER_MAX_COUNT, o);
    if (index < 0)
        return 0;
    if (!slot_on[index]) {
        ULONGLONG now = GetTickCount64();
        if (slot_probe[index] && now - slot_probe[index] < 1000)
            return 0;
        slot_probe[index] = now;
    }
    slot_on[index] = XInputGetState((DWORD)index, &st) == ERROR_SUCCESS;
    if (!slot_on[index])
        return 0;
    g = &st.Gamepad;
    /* XInput's controllers are Xbox controllers (their names: the front
       end's, by the style) */
    o->style = HOST_PAD_XBOX;
    snprintf(o->name, sizeof o->name, "Xbox Controller");
    o->x = pad_axis(g->sThumbLX);
    o->y = -pad_axis(g->sThumbLY);
    o->rx = pad_axis(g->sThumbRX);
    o->ry = -pad_axis(g->sThumbRY);
    o->lt = g->bLeftTrigger / 255.0f;
    o->rt = g->bRightTrigger / 255.0f;
    if (g->wButtons & XINPUT_GAMEPAD_A) b |= 1u << 0;
    if (g->wButtons & XINPUT_GAMEPAD_B) b |= 1u << 1;
    if (g->wButtons & XINPUT_GAMEPAD_X) b |= 1u << 2;
    if (g->wButtons & XINPUT_GAMEPAD_Y) b |= 1u << 3;
    if (g->wButtons & XINPUT_GAMEPAD_LEFT_SHOULDER) b |= 1u << 4;
    if (g->wButtons & XINPUT_GAMEPAD_RIGHT_SHOULDER) b |= 1u << 5;
    if (g->wButtons & XINPUT_GAMEPAD_BACK) b |= 1u << 6;
    if (g->wButtons & XINPUT_GAMEPAD_START) b |= 1u << 7;
    if (g->wButtons & XINPUT_GAMEPAD_LEFT_THUMB) b |= 1u << 8;
    if (g->wButtons & XINPUT_GAMEPAD_RIGHT_THUMB) b |= 1u << 9;
    if (g->bLeftTrigger > 127) b |= 1u << 10;
    if (g->bRightTrigger > 127) b |= 1u << 11;
    if (g->wButtons & XINPUT_GAMEPAD_DPAD_UP) b |= 1u << 12;
    if (g->wButtons & XINPUT_GAMEPAD_DPAD_RIGHT) b |= 1u << 13;
    if (g->wButtons & XINPUT_GAMEPAD_DPAD_DOWN) b |= 1u << 14;
    if (g->wButtons & XINPUT_GAMEPAD_DPAD_LEFT) b |= 1u << 15;
    o->buttons = b;
    return 1;
}

void host_safe_area(float *l, float *t, float *r, float *b) { *l = *t = *r = *b = 0; }

void host_text_input(int on) { (void)on; }
void host_knock(float strength) { (void)strength; }

int host_keyboard_attached(void) { return 1; }
