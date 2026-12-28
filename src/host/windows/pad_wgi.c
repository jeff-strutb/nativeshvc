/*
 * pad_wgi.c: game controllers that are not XInput devices, through Windows.Gaming.Input's
 * RawGameController (DualShock, DualSense, Switch Pro, 8BitDo in D or S mode, other HID pads).
 * XInput pads are read by host_windows.c and left out here: a device XInput reads has "IG_" in
 * its HID device path, as RawInput lists it, so a raw controller whose vendor and product are
 * such a device's is XInput's. Windows.Gaming.Input also offers other pads as Gamepads (a DualSense
 * on some Windows 11 systems), which XInput never reads: taking every Gamepad as XInput's left
 * them read by neither. A Microsoft pad offered as a Gamepad is
 * taken as XInput's too, as before; without RawInput's list, every Gamepad is. A raw controller is a controller only when SDL_GameControllerDB
 * (pad_db_windows.h) lists its vendor and product; its buttons, axes and switches are then read
 * through that entry's layout (pad pad_map.h).
 *
 * Sony's controllers are read from the HID device itself instead (6.36.1, pad_hid.c), and only through here where that
 * cannot open them. Both kinds share the slots. What is found, and what is left out and why, is said once each on
 * stderr (log.txt in the save folder), so that a player whose controller does nothing can say what Windows has.
 *
 * combase.dll is loaded when first needed, so the game still runs on a Windows without
 * Windows.Gaming.Input (the XInput pads then work as before). A controller keeps its slot (0-3 here,
 * indices 4-7 to the engine) while it is connected. Windows delivers a raw controller's input only to
 * the window that has the focus.
 */
#include <windows.h>
#include <initguid.h>
#include <roapi.h>
#include <winstring.h>
#include <windows.gaming.input.h>
#include <stdio.h>
#include <string.h>

#include "host.h"
#include "pad_hid.h"
#include "pad_map.h"
#include "pad_db_windows.h"

typedef __x_ABI_CWindows_CGaming_CInput_CIRawGameControllerStatics IStatics;
typedef __x_ABI_CWindows_CGaming_CInput_CIRawGameController IRaw;
typedef __x_ABI_CWindows_CGaming_CInput_CIRawGameController2 IRaw2;
typedef __x_ABI_CWindows_CGaming_CInput_CIGameController IGameCtl;
typedef __x_ABI_CWindows_CGaming_CInput_CIGamepadStatics2 IGamepadStatics2;
typedef __x_ABI_CWindows_CGaming_CInput_CIGamepad IGamepad;
typedef __FIVectorView_1_Windows__CGaming__CInput__CRawGameController IView;
typedef __FIEventHandler_1_Windows__CGaming__CInput__CRawGameController IHandler;
typedef __x_ABI_CWindows_CGaming_CInput_CGameControllerSwitchPosition SwitchPos;

enum { SLOTS = 4, MAX_BUTTONS = 64, MAX_AXES = 16, MAX_SWITCHES = 4, MAX_XINPUT = 32 };

static HRESULT (WINAPI *p_init)(RO_INIT_TYPE);
static HRESULT (WINAPI *p_factory)(HSTRING, REFIID, void **);
static HRESULT (WINAPI *p_ref)(PCWSTR, UINT32, HSTRING_HEADER *, HSTRING *);
static PCWSTR (WINAPI *p_raw)(HSTRING, UINT32 *);

static IStatics *statics;
static IGamepadStatics2 *gamepads;
static int state;                       /* 0 not tried, 1 ready, -1 not available */
static struct { UINT16 vid, pid; } xinput_dev[MAX_XINPUT];  /* the devices XInput reads (RawInput's "IG_" paths) */
static int nxinput = -1;                /* -1: RawInput's list not read */
static ULONGLONG next_list;

static struct slot {
    IRaw    *raw;                       /* Windows.Gaming.Input's, or */
    int      hid;                       /* pad_hid.c's number and 1: a slot with neither is free */
    char     key[96];
    char     name[64];
    uint64_t id;
    int      style;
    pad_map  map;
    UINT32   nbuttons, naxes, nswitches;
} slots[SLOTS];

/* the events are only subscribed to: Windows lists a raw controller after a program has asked
   to hear of them. The program reads the list itself, so the handlers do nothing */
static HRESULT STDMETHODCALLTYPE h_query(IHandler *This, REFIID riid, void **out)
{
    if (IsEqualIID(riid, &IID_IUnknown) || IsEqualIID(riid, &IID_IAgileObject) ||
        IsEqualIID(riid, &IID___FIEventHandler_1_Windows__CGaming__CInput__CRawGameController)) {
        *out = This;
        return S_OK;
    }
    *out = NULL;
    return E_NOINTERFACE;
}
static ULONG STDMETHODCALLTYPE h_ref(IHandler *This) { (void)This; return 2; }
static HRESULT STDMETHODCALLTYPE h_invoke(IHandler *This, IInspectable *sender, IRaw *args)
{
    (void)This; (void)sender; (void)args;
    return S_OK;
}
static __FIEventHandler_1_Windows__CGaming__CInput__CRawGameControllerVtbl handler_vtbl = { h_query, h_ref, h_ref, h_invoke };
static IHandler handler = { &handler_vtbl };

/* whether this is the first time that `what` is to be said of a device: the same devices are listed every second */
static int first_time(UINT16 vid, UINT16 pid, const char *what)
{
    static uint64_t said[64];
    static int nsaid;
    char text[96];
    uint64_t h;
    int i;
    snprintf(text, sizeof text, "%04x:%04x:%s", vid, pid, what);
    h = pad_hash(text);
    for (i = 0; i < nsaid; i++)
        if (said[i] == h)
            return 0;
    if (nsaid == (int)(sizeof said / sizeof *said))
        return 0;
    said[nsaid++] = h;
    return 1;
}

static HSTRING make_string(const WCHAR *s, HSTRING_HEADER *h)
{
    HSTRING out = NULL;
    p_ref(s, (UINT32)wcslen(s), h, &out);
    return out;
}

static int start(void)
{
    HMODULE m = LoadLibraryA("combase.dll");
    HSTRING_HEADER h1, h2;
    HSTRING c1, c2;
    EventRegistrationToken tok;
    if (!m)
        return -1;
    p_init = (void *)GetProcAddress(m, "RoInitialize");
    p_factory = (void *)GetProcAddress(m, "RoGetActivationFactory");
    p_ref = (void *)GetProcAddress(m, "WindowsCreateStringReference");
    p_raw = (void *)GetProcAddress(m, "WindowsGetStringRawBuffer");
    if (!p_init || !p_factory || !p_ref || !p_raw)
        return -1;
    p_init(RO_INIT_MULTITHREADED);      /* already initialised on this thread is fine */
    c1 = make_string(RuntimeClass_Windows_Gaming_Input_RawGameController, &h1);
    c2 = make_string(RuntimeClass_Windows_Gaming_Input_Gamepad, &h2);
    if (!c1 || !c2 || FAILED(p_factory(c1, &IID___x_ABI_CWindows_CGaming_CInput_CIRawGameControllerStatics, (void **)&statics)) || !statics)
        return -1;
    p_factory(c2, &IID___x_ABI_CWindows_CGaming_CInput_CIGamepadStatics2, (void **)&gamepads);
    statics->lpVtbl->add_RawGameControllerAdded(statics, &handler, &tok);
    statics->lpVtbl->add_RawGameControllerRemoved(statics, &handler, &tok);
    return 1;
}

static void narrow(HSTRING s, char *out, size_t n)
{
    UINT32 len = 0;
    PCWSTR w = s ? p_raw(s, &len) : NULL;
    out[0] = 0;
    if (w && len)
        WideCharToMultiByte(CP_UTF8, 0, w, (int)len, out, (int)n - 1, NULL, NULL);
    out[n - 1] = 0;
}

static void slot_free(struct slot *s)
{
    if (s->raw)
        s->raw->lpVtbl->Release(s->raw);
    memset(s, 0, sizeof *s);
}

/* the hex number after `tag` in a device path, -1 when none */
static int path_hex(const char *path, const char *tag)
{
    const char *at = strstr(path, tag);
    unsigned v = 0;
    int i;
    if (!at)
        return -1;
    at += strlen(tag);
    for (i = 0; i < 4; i++) {
        char c = at[i];
        int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
        if (d < 0)
            return -1;
        v = v << 4 | (unsigned)d;
    }
    return (int)v;
}

/* the vendors and products of the HID devices XInput reads: RawInput's whose path has "IG_" */
static void xinput_list(void)
{
    static RAWINPUTDEVICELIST list[256];
    UINT n = 0, i;
    nxinput = -1;
    if (GetRawInputDeviceList(NULL, &n, sizeof *list) != 0)
        return;
    if (n > sizeof list / sizeof *list)
        n = sizeof list / sizeof *list;
    n = GetRawInputDeviceList(list, &n, sizeof *list);
    if (n == (UINT)-1)
        return;
    nxinput = 0;
    for (i = 0; i < n && nxinput < MAX_XINPUT; i++) {
        char path[512];
        UINT len = sizeof path;
        int vid, pid;
        if (list[i].dwType != RIM_TYPEHID)
            continue;
        if (GetRawInputDeviceInfoA(list[i].hDevice, RIDI_DEVICENAME, path, &len) == (UINT)-1)
            continue;
        path[sizeof path - 1] = 0;
        if (!strstr(path, "IG_") && !strstr(path, "ig_"))
            continue;
        vid = path_hex(path, "VID_");
        pid = path_hex(path, "PID_");
        if (vid < 0)
            vid = path_hex(path, "vid_");
        if (pid < 0)
            pid = path_hex(path, "pid_");
        if (vid < 0 || pid < 0)
            continue;
        xinput_dev[nxinput].vid = (UINT16)vid;
        xinput_dev[nxinput].pid = (UINT16)pid;
        nxinput++;
    }
}

/* whether a raw controller is one XInput reads (host_windows.c has it) */
static int is_xinput(IRaw *raw, UINT16 vid, UINT16 pid)
{
    IGameCtl *gc = NULL;
    int gamepad = 0, i;
    if (SUCCEEDED(raw->lpVtbl->QueryInterface(raw, &IID___x_ABI_CWindows_CGaming_CInput_CIGameController, (void **)&gc)) && gc && gamepads) {
        IGamepad *gp = NULL;
        gamepads->lpVtbl->FromGameController(gamepads, gc, &gp);
        if (gp) {
            gamepad = 1;
            gp->lpVtbl->Release(gp);
        }
    }
    if (gc)
        gc->lpVtbl->Release(gc);
    if (nxinput < 0)                    /* no RawInput list: every Gamepad, as before */
        return gamepad;
    for (i = 0; i < nxinput; i++)
        if (xinput_dev[i].vid == vid && xinput_dev[i].pid == pid)
            return 1;
    return gamepad && vid == 0x045E;
}

/* the controller's key (the system's id, or its vendor and product when it gives none), 0 if it
   is an XInput pad or not in the table */
static int acceptable(IRaw *raw, int ordinal, struct slot *s)
{
    IRaw2 *raw2 = NULL;
    UINT16 vid = 0, pid = 0;
    INT32 n;
    char id[80] = "", name[64] = "";
    int ok = 0;
    raw->lpVtbl->get_HardwareVendorId(raw, &vid);
    raw->lpVtbl->get_HardwareProductId(raw, &pid);
    if (pad_hid_has(vid, pid))          /* read directly: pad_hid.c has it */
        return 0;
    if (is_xinput(raw, vid, pid)) {     /* an XInput pad: host_windows.c has it */
        if (first_time(vid, pid, "xinput"))
            fprintf(stderr, "pad: %04x:%04x is XInput's\n", vid, pid);
        return 0;
    }
    if (!pad_map_find(pad_db_windows, sizeof pad_db_windows / sizeof *pad_db_windows, vid, pid, -1, &s->map)) {
        if (first_time(vid, pid, "unlisted"))
            fprintf(stderr, "pad: %04x:%04x left out: its layout is not known (no entry in SDL_GameControllerDB)\n", vid, pid);
        return 0;
    }
    if (SUCCEEDED(raw->lpVtbl->QueryInterface(raw, &IID___x_ABI_CWindows_CGaming_CInput_CIRawGameController2, (void **)&raw2)) && raw2) {
        HSTRING hs = NULL;
        if (SUCCEEDED(raw2->lpVtbl->get_NonRoamableId(raw2, &hs)))
            narrow(hs, id, sizeof id);
        hs = NULL;
        if (SUCCEEDED(raw2->lpVtbl->get_DisplayName(raw2, &hs)))
            narrow(hs, name, sizeof name);
        raw2->lpVtbl->Release(raw2);
    }
    if (id[0])
        snprintf(s->key, sizeof s->key, "%04x:%04x:%s", vid, pid, id);
    else
        snprintf(s->key, sizeof s->key, "%04x:%04x:#%d", vid, pid, ordinal);
    snprintf(s->name, sizeof s->name, "%s", name[0] ? name : s->map.name);
    s->style = pad_style_of_vendor(vid);
    s->id = pad_hash(s->key);
    n = 0; raw->lpVtbl->get_ButtonCount(raw, &n); s->nbuttons = n < 0 ? 0 : n > MAX_BUTTONS ? MAX_BUTTONS : (UINT32)n;
    n = 0; raw->lpVtbl->get_AxisCount(raw, &n); s->naxes = n < 0 ? 0 : n > MAX_AXES ? MAX_AXES : (UINT32)n;
    n = 0; raw->lpVtbl->get_SwitchCount(raw, &n); s->nswitches = n < 0 ? 0 : n > MAX_SWITCHES ? MAX_SWITCHES : (UINT32)n;
    if (first_time(vid, pid, "taken"))
        fprintf(stderr, "pad: %04x:%04x, %s, through Windows.Gaming.Input: %u buttons, %u axes, %u switches\n", vid, pid, s->name,
                (unsigned)s->nbuttons, (unsigned)s->naxes, (unsigned)s->nswitches);
    ok = 1;
    return ok;
}

/* pad_hid.c's controllers as slots. Before Windows.Gaming.Input's, whose own reading of the same device gives way */
static void refresh_hid(void)
{
    int n, k;
    pad_hid_look();
    for (n = 0; n < PAD_HID_MOST; n++) {
        int have = 0, spare = -1;
        if (!pad_hid_path(n))
            continue;
        for (k = 0; k < SLOTS; k++) {
            if (slots[k].hid == n + 1)
                have = 1;
            else if (!slots[k].raw && !slots[k].hid && spare < 0)
                spare = k;
        }
        if (!have && spare >= 0)
            slots[spare].hid = n + 1;
    }
}

/* the system's controllers as slots: a connected one keeps its slot, a new one takes a free slot,
   one gone is freed */
static void refresh(void)
{
    IView *view = NULL;
    UINT32 count = 0, i;
    int seen[SLOTS] = { 0 };
    int ordinals_vid_pid[16][3];
    int nord = 0;
    if (FAILED(statics->lpVtbl->get_RawGameControllers(statics, &view)) || !view)
        return;
    xinput_list();
    view->lpVtbl->get_Size(view, &count);
    for (i = 0; i < count; i++) {
        IRaw *raw = NULL;
        struct slot cand;
        UINT16 vid = 0, pid = 0;
        int k, ord = 0, found = -1, free_k = -1;
        if (FAILED(view->lpVtbl->GetAt(view, i, &raw)) || !raw)
            continue;
        raw->lpVtbl->get_HardwareVendorId(raw, &vid);
        raw->lpVtbl->get_HardwareProductId(raw, &pid);
        for (k = 0; k < nord; k++)
            if (ordinals_vid_pid[k][0] == vid && ordinals_vid_pid[k][1] == pid)
                ord = ++ordinals_vid_pid[k][2];
        if (!ord && nord < 16) {
            ordinals_vid_pid[nord][0] = vid;
            ordinals_vid_pid[nord][1] = pid;
            ordinals_vid_pid[nord++][2] = 0;
        }
        memset(&cand, 0, sizeof cand);
        if (!acceptable(raw, ord, &cand)) {
            raw->lpVtbl->Release(raw);
            continue;
        }
        for (k = 0; k < SLOTS; k++) {
            if (slots[k].raw && !strcmp(slots[k].key, cand.key))
                found = k;
            else if (!slots[k].raw && !slots[k].hid && free_k < 0)
                free_k = k;
        }
        if (found >= 0) {
            seen[found] = 1;
            raw->lpVtbl->Release(raw);
        } else if (free_k >= 0) {
            cand.raw = raw;
            slots[free_k] = cand;
            seen[free_k] = 1;
        } else
            raw->lpVtbl->Release(raw);
    }
    view->lpVtbl->Release(view);
    for (i = 0; i < SLOTS; i++)
        if (slots[i].raw && !seen[i])
            slot_free(&slots[i]);
}

/* index 0-3: the nth raw controller slot */
int pad_wgi_read(int index, host_pad *o)
{
    struct slot *s;
    boolean buttons[MAX_BUTTONS];
    SwitchPos switches[MAX_SWITCHES];
    DOUBLE axes_d[MAX_AXES];
    float axes[MAX_AXES];
    unsigned char b[MAX_BUTTONS], hats[MAX_SWITCHES];
    UINT64 stamp;
    pad_raw r;
    UINT32 i;
    if (index < 0 || index >= SLOTS)
        return 0;
    if (state == 0) {
        state = start();
        if (state < 0)
            fprintf(stderr, "pad: no Windows.Gaming.Input here: XInput's controllers and Sony's alone\n");
    }
    if (index == 0 || next_list == 0) {
        ULONGLONG now = GetTickCount64();
        if (now >= next_list) {
            refresh_hid();
            if (state > 0)
                refresh();
            next_list = now + 1000;
        }
    }
    s = &slots[index];
    if (s->hid) {
        if (pad_hid_read(s->hid - 1, o))
            return 1;
        slot_free(s);                   /* it has gone */
        return 0;
    }
    if (!s->raw)
        return 0;
    memset(buttons, 0, sizeof buttons);
    memset(switches, 0, sizeof switches);
    memset(axes_d, 0, sizeof axes_d);
    if (FAILED(s->raw->lpVtbl->GetCurrentReading(s->raw, s->nbuttons, buttons, s->nswitches, switches, s->naxes, axes_d, &stamp)))
        return 0;
    for (i = 0; i < s->nbuttons; i++)
        b[i] = buttons[i] ? 1 : 0;
    for (i = 0; i < s->naxes; i++)
        axes[i] = (float)(axes_d[i] * 2.0 - 1.0);
    for (i = 0; i < s->nswitches; i++) {
        static const unsigned char mask[9] = { 0, 1, 3, 2, 6, 4, 12, 8, 9 };
        hats[i] = (unsigned)switches[i] <= 8 ? mask[switches[i]] : 0;
    }
    r.buttons = b;
    r.nbuttons = (int)s->nbuttons;
    r.axes = axes;
    r.naxes = (int)s->naxes;
    r.hats = hats;
    r.nhats = (int)s->nswitches;
    memset(o, 0, sizeof *o);
    pad_map_apply(&s->map, &r, o);
    o->style = s->style;
    o->id = s->id;
    snprintf(o->name, sizeof o->name, "%s", s->name);
    return 1;
}
