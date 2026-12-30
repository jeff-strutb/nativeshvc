/*
 * rr_d3d12.c: the renderer (rr.h) on Direct3D 12 (Windows). The frame's
 * textures are default-heap textures, made before the frame is recorded and
 * written through an upload buffer at its start; its words are a root shader
 * resource and each draw's uniforms a root constant buffer; its textures a
 * descriptor table. The multisampled targets are resolved with
 * ResolveSubresource; the window's straight into the swapchain's back buffer.
 * Pipelines are made when first used and kept (a failure too), found by
 * hashing. The programs are DXIL (rr_dxil.h). Two frames are in flight
 * (6.23): each has its own command allocator, upload buffers and
 * shader-visible heap (Slot), and the fence's value its end signals; a
 * texture let go is released once the GPU is past every frame that could use
 * it. A frame read back (rr_read) is run again: the backend keeps a reference to the last
 * frame it ran, and its passes but the textures' are recorded again, the
 * window's into a texture. d3d12.dll is loaded when the renderer opens, not
 * linked: a program with Direct3D 11 built in too (rr_pick.c) starts on a
 * system without it.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef RR_PICK
#define RR_PICK_AS d3d12
#include "rr_pick.h"
#endif
#include "rr.h"
#include "rr_window.h"
#include "rr_scan.h"
#include "rr_dxil.h"
#include "host.h"

typedef struct { const void *vs; size_t vs_size; const void *fs; size_t fs_size; } Program;
static const Program programs[RR_PROGRAMS] = { RR_PROGRAM_TABLE };

#define FRAMES 3
#define MAX_TEXTURES 16384
#define MAX_SHADERS 256
#define SCREENS (4 + RR_SIDES)          /* the screens by index: 0 the frame, 1 and 2 the extra targets, 3 the window's, 4 and on the side targets */
#define RTVS (5 + RR_SIDES + RR_LIGHTS)  /* the shared views: the screens' (the picture's after the window's), the side targets', the light targets' */
#define MAX_TABLES (1000000 / RR_TEX_SLOTS)    /* a shader-visible heap's most descriptors, every binding tier, in tables */
#define MIN_TABLES 1024
#define UNUSED_FRAMES 120               /* an extra target unused this many frames is let go */
#define INFLIGHT 2                      /* frames in flight (6.23), each with a Slot of its own */
#define COLOUR DXGI_FORMAT_B8G8R8A8_UNORM
#define LIGHT DXGI_FORMAT_R16G16B16A16_FLOAT    /* a light target's */
#define PACKED DXGI_FORMAT_R10G10B10A2_UNORM    /* or packed (rr_light_packs) */
#define DEPTH DXGI_FORMAT_D32_FLOAT_S8X24_UINT   /* the screens' depth: float, with its stencil (rr_depth_float; 6.21, 24 bits before) */
#define DEPTH_OWN DXGI_FORMAT_D32_FLOAT   /* a side target with a depth of its own (rr_pass.depth_own): float, reversed, no stencil */
#define SHADER_READ (D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE)

/* what a pass draws into: the multisampled screens (the window's too) with depth
   and stencil, an 8-bit or 32-bit integer texture, or a colour texture or the picture */
enum { KIND_SCREEN, KIND_INDEX, KIND_INDEX32, KIND_COLOUR, KIND_LIGHT, KINDS };   /* KIND_LIGHT: a light target */

typedef struct { ID3D12Resource *r; void *at; UINT64 size; } Buf;
/* a texture: its render-target views, layer by layer, each layer's levels
   together: a frame's texture's in its own heap (rh, rtvs of them), the
   picture's at rtv in the shared one; fresh: each layer
   not drawn into yet */
typedef struct {
    ID3D12Resource *r;
    ID3D12DescriptorHeap *rh;
    uint8_t *fresh;
    int w, h, format, rtv, rtvs, levels, layers, array, target;
    D3D12_RESOURCE_STATES state;
    uint64_t made_frame;        /* the frame it was last made in, and that frame's op that made it */
    size_t made_at;
} Tex;
typedef struct { void *code; size_t size; } Code;
/* what a frame in flight has of its own: its commands' memory, its uniforms, words and texture writes, its tables'
   heap, the fence's value its end signals, and what was let go while it was recorded, released once that value is
   reached again (the frame after it having finished before that) */
typedef struct {
    ID3D12CommandAllocator *alloc;
    Buf ubuf, dbuf, staging;
    ID3D12DescriptorHeap *heap;
    UINT tables;                        /* the heap's room, in tables */
    UINT64 done_at;
    IUnknown **gone;
    size_t ngone, cap_gone;
} Slot;

static ID3D12Device *dev;
static HMODULE d3d12_dll;               /* d3d12.dll, and the two calls of it the renderer makes */
static PFN_D3D12_CREATE_DEVICE create_device;
static PFN_D3D12_SERIALIZE_ROOT_SIGNATURE serialize_root;
static ID3D12CommandQueue *queue;       /* the swap chain's, ahead of any at the usual priority */
static ID3D12CommandQueue *work;        /* the frames': the same, or behind it while a pass is run at every refresh (below) */
static Slot slots[INFLIGHT];
static Slot *S = &slots[0];             /* the frame being recorded's, or read's: the last one run */
static ID3D12GraphicsCommandList *list;
static ID3D12Fence *fence;
static HANDLE fence_event;
static UINT64 fence_at;
static IDXGIFactory4 *factory;
static IDXGISwapChain3 *swapchain;
static UINT sc_latency;
static HANDLE sc_waitable;              /* the swap chain's frame latency object: set when it can take a picture */
#define SC_FLAGS DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT
#define SC_LATENCY 1                    /* pictures queued to be shown at most (DXGI's own is 3): a refresh or two sooner */

/* NSHVC_DEV_PRESENT_LOG=FILE, the developer's: a line a picture shown, as the display showed it (from DXGI's frame
   statistics, which name the newest present on screen and its refresh's time): the game update it was drawn after,
   its between, the time it was handed to DXGI and the time it was on screen, in nanoseconds of the performance
   counter. Pictures the statistics skip over are not written */
#define PRESENT_RING 64
static FILE *present_log;
static struct { UINT id; unsigned long long update; float between; uint64_t handed; } present_ring[PRESENT_RING];
static UINT present_logged;

static uint64_t qpc_ns(LARGE_INTEGER t)
{
    static LARGE_INTEGER f;

    if (!f.QuadPart)
        QueryPerformanceFrequency(&f);
    return (uint64_t)((double)t.QuadPart * 1e9 / (double)f.QuadPart);
}

static void present_watch(uint64_t update, float between)
{
    static int known;
    LARGE_INTEGER now;
    DXGI_FRAME_STATISTICS st;
    UINT id = 0;

    if (!known) {
        const char *v = getenv("NSHVC_DEV_PRESENT_LOG");

        known = 1;
        if (v && *v)
            present_log = fopen(v, "w");
    }
    if (!present_log)
        return;
    QueryPerformanceCounter(&now);
    IDXGISwapChain3_GetLastPresentCount(swapchain, &id);
    present_ring[id % PRESENT_RING].id = id;
    present_ring[id % PRESENT_RING].update = (unsigned long long)update;
    present_ring[id % PRESENT_RING].between = between;
    present_ring[id % PRESENT_RING].handed = qpc_ns(now);
    if (SUCCEEDED(IDXGISwapChain3_GetFrameStatistics(swapchain, &st)) && st.PresentCount != present_logged) {
        UINT k = st.PresentCount % PRESENT_RING;

        present_logged = st.PresentCount;
        if (present_ring[k].id == st.PresentCount) {
            fprintf(present_log, "%llu %.4f %llu %llu\n", present_ring[k].update, (double)present_ring[k].between,
                    (unsigned long long)present_ring[k].handed, (unsigned long long)qpc_ns(st.SyncQPCTime));
            fflush(present_log);
        }
    }
}
static ID3D12Resource *sc_img[FRAMES];
static D3D12_RESOURCE_STATES sc_state[FRAMES];
static int sc_w, sc_h;
static int sc_wide, sc_no_wide;         /* the swap chain's buffers are of floats, in scRGB; it cannot have them so */
static ID3D12RootSignature *root;
static ID3D12DescriptorHeap *rtv_heap, *dsv_heap;
static UINT rtv_step, dsv_step, srv_step;
static Tex tex[MAX_TEXTURES];
static Tex none_colour, none_index, none_array;
/* the screens: each resolved into screen_res (the window's into the back buffer, which has none); a side target at one
   sample is drawn into its screen_res and has no screen_ms */
static Tex screen_ms[SCREENS], screen_ds[SCREENS], screen_res[SCREENS], picture;
static int screen_w[SCREENS], screen_h[SCREENS], screen_samp[SCREENS], screen_own[SCREENS];
static int screen_sized[SCREENS];       /* a side target made at a size of its own (rr_pass.width), not the window's */
static int draw_all;                    /* RR_DRAW, read at rr_open: with no window, the window's pass is run too, into draw_tex (never read or shown) */
static Tex draw_tex;
static int pass_samples, samples_have;  /* the screens' samples a pixel; the counts the device has (a bit each) */
static Tex light[RR_LIGHTS];            /* the light targets */
static uint64_t screen_used[SCREENS], light_used[RR_LIGHTS], picture_used, frame_no;
static const rr_frame *last_frame;      /* the last frame run, for rr_read: its owner leaves it whole until a later one is run */
static float last_aspect;
static size_t mip_blocks, mip_at;       /* this frame's blocks for the levels its mips make, and the next */
static Buf readback;
static Code game_ps[MAX_SHADERS];
static int last_w, last_h, ever;

/* the shared RTV slots: 0-3 the screens, 4 the picture, 5 on the side targets (the screen's index plus one) */
static int rtv_slot(int sc) { return sc < 4 ? sc : sc + 1; }
static D3D12_CPU_DESCRIPTOR_HANDLE rtv(int i)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    rtv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(rtv_heap, &h);
    h.ptr += (SIZE_T)i * rtv_step;
    return h;
}

/* texture t's render-target view i (layer * levels + level) */
static D3D12_CPU_DESCRIPTOR_HANDLE tex_rtv(const Tex *t, int i)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    if (!t->rh)
        return rtv(t->rtv + i);
    t->rh->lpVtbl->GetCPUDescriptorHandleForHeapStart(t->rh, &h);
    h.ptr += (SIZE_T)i * rtv_step;
    return h;
}

static D3D12_CPU_DESCRIPTOR_HANDLE dsv(int i)
{
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    dsv_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(dsv_heap, &h);
    h.ptr += (SIZE_T)i * dsv_step;
    return h;
}

/* the GPU lost (removed or reset): said so by name, with Windows' reason for
   it, and the end, as Vulkan's renderer does; never a hang */
static void lost(const char *what, HRESULT hr)
{
    HRESULT why = dev ? ID3D12Device_GetDeviceRemovedReason(dev) : S_OK;
    fprintf(stderr, "rr: d3d12: %s failed (0x%08lx; the device's removal reason 0x%08lx)\n", what, (unsigned long)hr, (unsigned long)why);
    exit(70);
}

static void check(const char *what, HRESULT hr)
{
    if (FAILED(hr))
        lost(what, hr);
}

static int removed(HRESULT hr) { return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET; }

/* the work sent up to the fence's value `at` finished: waited for a second at a time; a device
   removed (its fence then reads as done) or nothing finished in 10 seconds
   said so, and the end */
static void wait_on(ID3D12Fence *of, UINT64 at, HANDLE event)
{
    int k;
    for (k = 0; k <= 10; k++) {
        /* checked once more after the tenth second's wait, so work done in it is not called lost */
        if (ID3D12Fence_GetCompletedValue(of) >= at) {
            HRESULT why = ID3D12Device_GetDeviceRemovedReason(dev);
            if (FAILED(why))
                lost("the GPU's work", why);
            return;
        }
        if (k == 10)
            break;
        check("ID3D12Fence_SetEventOnCompletion", ID3D12Fence_SetEventOnCompletion(of, at, event));
        WaitForSingleObject(event, 1000);
    }
    lost("the GPU's work (none finished in 10 seconds)", ID3D12Device_GetDeviceRemovedReason(dev));
}
static void wait_until(UINT64 at) { wait_on(fence, at, fence_event); }

/* what a slot let go, released: its frame (and so every frame before it) finished */
static void slot_gone(Slot *sl)
{
    size_t i;
    for (i = 0; i < sl->ngone; i++)
        IUnknown_Release(sl->gone[i]);
    sl->ngone = 0;
}

/* all the work sent so far finished, and everything let go released */
static void wait_gpu(void)
{
    int k;
    wait_until(fence_at);
    for (k = 0; k < INFLIGHT; k++)
        slot_gone(&slots[k]);
}

/* a resource or heap let go: released once no frame in flight can use it */
static void gone(IUnknown *u)
{
    if (!u)
        return;
    if (S->ngone == S->cap_gone) {
        IUnknown **n = (IUnknown **)realloc(S->gone, (S->cap_gone ? S->cap_gone * 2 : 64) * sizeof *n);
        if (!n)
            exit(70);
        S->gone = n;
        S->cap_gone = S->cap_gone ? S->cap_gone * 2 : 64;
    }
    S->gone[S->ngone++] = u;
}

static uint64_t mix64(uint64_t x)
{
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;
    return x;
}

static void buf_make(Buf *b, UINT64 size, D3D12_HEAP_TYPE heap, D3D12_RESOURCE_STATES state)
{
    D3D12_HEAP_PROPERTIES hp;
    D3D12_RESOURCE_DESC d;
    D3D12_RANGE none = { 0, 0 };
    memset(&hp, 0, sizeof hp);
    memset(&d, 0, sizeof d);
    hp.Type = heap;
    d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
    d.Width = size;
    d.Height = d.DepthOrArraySize = d.MipLevels = 1;
    d.SampleDesc.Count = 1;
    d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
    if (FAILED(ID3D12Device_CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_NONE, &d, state, NULL, &IID_ID3D12Resource, (void **)&b->r))) {
        fprintf(stderr, "rr: d3d12: a buffer of %llu bytes could not be made\n", (unsigned long long)size);
        exit(70);
    }
    ID3D12Resource_Map(b->r, 0, heap == D3D12_HEAP_TYPE_UPLOAD ? &none : NULL, &b->at);
    b->size = size;
}

static void buf_free(Buf *b)
{
    if (b->r)
        ID3D12Resource_Release(b->r);
    memset(b, 0, sizeof *b);
}

static void buf_fit(Buf *b, UINT64 size)
{
    if (b->size >= size)
        return;
    buf_free(b);
    buf_make(b, size * 2, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
}

/* one subresource of a texture, from and back to the state the whole is in */
static void transition_level(ID3D12Resource *r, UINT sub, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER b;
    memset(&b, 0, sizeof b);
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = sub;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &b);
}

static void transition(ID3D12Resource *r, D3D12_RESOURCE_STATES *state, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER b;
    if (*state == to)
        return;
    memset(&b, 0, sizeof b);
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = *state;
    b.Transition.StateAfter = to;
    ID3D12GraphicsCommandList_ResourceBarrier(list, 1, &b);
    *state = to;
}

/* a texture let go, and its own render-target views: released once no frame in flight can use them */
static void tex_free(Tex *t)
{
    gone((IUnknown *)t->r);
    t->r = NULL;
    gone((IUnknown *)t->rh);
    t->rh = NULL;
    t->rtvs = 0;
    free(t->fresh);
    t->fresh = NULL;
}

static int levels_of(int w, int h)
{
    int n = 1;
    while ((w > 1 || h > 1) && n < 16) {
        w = w > 1 ? w / 2 : 1;
        h = h > 1 ? h / 2 : 1;
        n++;
    }
    return n;
}

/* a texture of `levels` levels; samples > 1 or flags make it a target: RT (colour), DS (depth) */
static void tex_make_layers(Tex *t, DXGI_FORMAT f, int w, int h, int samples, int levels, int layers, int array, D3D12_RESOURCE_FLAGS flags,
                            D3D12_RESOURCE_STATES state)
{
    D3D12_HEAP_PROPERTIES hp;
    D3D12_RESOURCE_DESC d;
    D3D12_CLEAR_VALUE cv, *pcv = NULL;
    tex_free(t);
    memset(&hp, 0, sizeof hp);
    memset(&d, 0, sizeof d);
    memset(&cv, 0, sizeof cv);
    hp.Type = D3D12_HEAP_TYPE_DEFAULT;
    d.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
    d.Width = (UINT64)w;
    d.Height = (UINT)h;
    d.DepthOrArraySize = (UINT16)layers;
    d.MipLevels = (UINT16)levels;
    d.Format = f;
    d.SampleDesc.Count = (UINT)samples;
    d.Flags = flags;
    if (flags & D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL) {
        cv.Format = f;
        cv.DepthStencil.Depth = 1.0f;
        pcv = &cv;
    }
    if (FAILED(ID3D12Device_CreateCommittedResource(dev, &hp, D3D12_HEAP_FLAG_NONE, &d, state, pcv, &IID_ID3D12Resource, (void **)&t->r))) {
        fprintf(stderr, "rr: d3d12: a texture of %d x %d could not be made\n", w, h);
        exit(70);
    }
    t->fresh = (uint8_t *)malloc((size_t)layers);
    if (!t->fresh)
        exit(70);
    memset(t->fresh, 1, (size_t)layers);
    t->w = w;
    t->h = h;
    t->levels = levels;
    t->layers = layers;
    t->array = array;
    t->state = state;
}

static void tex_make(Tex *t, DXGI_FORMAT f, int w, int h, int samples, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state)
{
    tex_make_layers(t, f, w, h, samples, 1, 1, 0, flags, state);
}

static DXGI_FORMAT format_of(int f) { return f == RR_R8U ? DXGI_FORMAT_R8_UINT : f == RR_R32U ? DXGI_FORMAT_R32_UINT : f == RR_RGBA16F ? LIGHT : f == RR_RGB10A2 ? PACKED : COLOUR; }
/* the window of the frame being drawn is of floats (rr_window.h rr_glow), as are the pipeline and the target of
   a picture shader's last program, the
   one program ever drawn into such a window */
static int win_wide;
static DXGI_FORMAT window_format(void) { return win_wide ? LIGHT : COLOUR; }
static int bytes_of(int f) { return f == RR_R8U ? 1 : 4; }

static void swapchain_buffers(void)
{
    UINT i;
    for (i = 0; i < FRAMES; i++) {
        sc_img[i] = NULL;
        IDXGISwapChain3_GetBuffer(swapchain, i, &IID_ID3D12Resource, (void **)&sc_img[i]);
        sc_state[i] = D3D12_RESOURCE_STATE_PRESENT;
    }
}

/* the swap chain's buffers made w x h, of floats taken as scRGB when `wide`, else as they ever were. One that cannot be so is not
   asked again: sc_no_wide, and plain */
static HRESULT swapchain_size(int w, int h, int wide)
{
    HRESULT hr = IDXGISwapChain3_ResizeBuffers(swapchain, FRAMES, (UINT)w, (UINT)h, wide == sc_wide ? DXGI_FORMAT_UNKNOWN : wide ? LIGHT : COLOUR, SC_FLAGS);
    if (SUCCEEDED(hr) && wide != sc_wide) {
        if (FAILED(IDXGISwapChain3_SetColorSpace1(swapchain, wide ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709)) && wide) {
            hr = IDXGISwapChain3_ResizeBuffers(swapchain, FRAMES, (UINT)w, (UINT)h, COLOUR, SC_FLAGS);
            sc_no_wide = 1;
            wide = 0;
        }
    } else if (FAILED(hr) && wide && !sc_wide && !removed(hr)) {
        hr = IDXGISwapChain3_ResizeBuffers(swapchain, FRAMES, (UINT)w, (UINT)h, DXGI_FORMAT_UNKNOWN, SC_FLAGS);
        sc_no_wide = 1;
        wide = 0;
    }
    if (SUCCEEDED(hr))
        sc_wide = wide;
    return hr;
}

/* this slot's shader-visible heap: room for exactly `tables` tables of RR_TEX_SLOTS
   views (at most MAX_TABLES), made again when that differs (the slot's last frame finished) */
static int srv_heap_make(UINT tables)
{
    D3D12_DESCRIPTOR_HEAP_DESC hd;
    ID3D12DescriptorHeap *h = NULL;
    if (S->heap && S->tables == tables)
        return 1;
    memset(&hd, 0, sizeof hd);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = tables * RR_TEX_SLOTS;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(ID3D12Device_CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&h))) {
        fprintf(stderr, "rr: d3d12: a descriptor heap of %u tables could not be made\n", tables);
        return 0;
    }
    if (S->heap)
        ID3D12DescriptorHeap_Release(S->heap);
    S->heap = h;
    S->tables = tables;
    return 1;
}

/* a step of opening failed: whatever was made, let go */
static int open_failed(void)
{
    rr_close();
    return 0;
}

static ID3D12PipelineState *pipe_of(const rr_cmd *c, int kind, int samples, int own);

/* whether this device runs the engine's programs (6.36.1). They are DXIL, shader model 6.0, which a device of feature level
   11_0 need not have: an older GPU's driver, or a Windows 10 from before it, opens Direct3D 12 and then makes none of the
   pipelines, so that every draw is left out and the window stays black. Asked, and then tried with the program that copies
   the picture, as a driver can say yes and still refuse. Before the swap chain is made: a window that has had one of
   Direct3D 12's is not sure to take Direct3D 11's */
static int runs_programs(void)
{
    D3D12_FEATURE_DATA_SHADER_MODEL m;
    HRESULT hr;
    rr_cmd c;
    memset(&m, 0, sizeof m);
    m.HighestShaderModel = D3D_SHADER_MODEL_6_0;    /* the highest asked about; the answer is that or lower */
    hr = ID3D12Device_CheckFeatureSupport(dev, D3D12_FEATURE_SHADER_MODEL, &m, sizeof m);
    if (FAILED(hr) || m.HighestShaderModel < D3D_SHADER_MODEL_6_0) {
        fprintf(stderr, "rr: d3d12: no shader model 6.0 here (0x%08lx, the highest %x)\n", (unsigned long)hr,
                FAILED(hr) ? 0u : (unsigned)m.HighestShaderModel);
        return 0;
    }
    memset(&c, 0, sizeof c);
    c.program = RR_SHOW;
    return pipe_of(&c, KIND_SCREEN, pass_samples, 0) != NULL;
}

int rr_open(void)
{
    D3D12_COMMAND_QUEUE_DESC qd;
    D3D12_DESCRIPTOR_HEAP_DESC hd;
    HWND hwnd;
    int i;
    {
        const char *e = getenv("RR_DRAW");
        draw_all = e && *e && strcmp(e, "0");
    }

    if (!d3d12_dll && !(d3d12_dll = LoadLibraryA("d3d12.dll")))
        return open_failed();           /* no Direct3D 12 on this system */
    create_device = (PFN_D3D12_CREATE_DEVICE)(void (*)(void))GetProcAddress(d3d12_dll, "D3D12CreateDevice");
    serialize_root = (PFN_D3D12_SERIALIZE_ROOT_SIGNATURE)(void (*)(void))GetProcAddress(d3d12_dll, "D3D12SerializeRootSignature");
    if (!create_device || !serialize_root)
        return open_failed();
    if (FAILED(CreateDXGIFactory1(&IID_IDXGIFactory4, (void **)&factory)))
        return open_failed();
    if (FAILED(create_device(NULL, D3D_FEATURE_LEVEL_11_0, &IID_ID3D12Device, (void **)&dev)))
        return open_failed();
    memset(&qd, 0, sizeof qd);
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_HIGH;
    if (FAILED(ID3D12Device_CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void **)&queue))) {
        qd.Priority = D3D12_COMMAND_QUEUE_PRIORITY_NORMAL;
        if (FAILED(ID3D12Device_CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void **)&queue)))
            return open_failed();
    }
    work = queue;
    for (i = 0; i < INFLIGHT; i++)
        if (FAILED(ID3D12Device_CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&slots[i].alloc)))
            return open_failed();
    if (FAILED(ID3D12Device_CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, slots[0].alloc, NULL, &IID_ID3D12GraphicsCommandList, (void **)&list)))
        return open_failed();
    if (FAILED(ID3D12GraphicsCommandList_Close(list)))
        return open_failed();
    if (FAILED(ID3D12Device_CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&fence)))
        return open_failed();
    if (!(fence_event = CreateEventA(NULL, FALSE, FALSE, NULL)))
        return open_failed();

    {
        /* the samples the screens have: the counts the device fills for the colour and depth-stencil formats, 4 if it has them (8 doubles the bandwidth of every window-sized target on a GPU that keeps its samples in memory), else fewer */
        int c;
        samples_have = 1;
        for (c = 2; c <= 16; c *= 2) {
            D3D12_FEATURE_DATA_MULTISAMPLE_QUALITY_LEVELS q;
            int ok;
            memset(&q, 0, sizeof q);
            q.Format = COLOUR;
            q.SampleCount = (UINT)c;
            ok = SUCCEEDED(ID3D12Device_CheckFeatureSupport(dev, D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &q, sizeof q)) && q.NumQualityLevels > 0;
            memset(&q, 0, sizeof q);
            q.Format = DEPTH;
            q.SampleCount = (UINT)c;
            ok = ok && SUCCEEDED(ID3D12Device_CheckFeatureSupport(dev, D3D12_FEATURE_MULTISAMPLE_QUALITY_LEVELS, &q, sizeof q)) && q.NumQualityLevels > 0;
            if (ok)
                samples_have |= c;
        }
        pass_samples = samples_have & 4 ? 4 : samples_have & 2 ? 2 : 1;
    }
    memset(&hd, 0, sizeof hd);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = RTVS;
    if (FAILED(ID3D12Device_CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&rtv_heap)))
        return open_failed();
    rtv_step = ID3D12Device_GetDescriptorHandleIncrementSize(dev, D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_DSV;
    hd.NumDescriptors = SCREENS;
    if (FAILED(ID3D12Device_CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&dsv_heap)))
        return open_failed();
    dsv_step = ID3D12Device_GetDescriptorHandleIncrementSize(dev, D3D12_DESCRIPTOR_HEAP_TYPE_DSV);
    srv_step = ID3D12Device_GetDescriptorHandleIncrementSize(dev, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    for (i = 0; i < INFLIGHT; i++) {
        S = &slots[i];
        if (!srv_heap_make(MIN_TABLES))
            return open_failed();
    }
    S = &slots[0];

    {
        /* b0 the draw's uniforms, t1 the frame's words, t2-t12 its textures, s2-s12 their samplers:
           s3, s4 and s8-s11 filtered and anisotropic, s3 and s8 repeating, s4 and s9-s11
           transparent outside the texture; the rest (s12 too) at texels */
        D3D12_ROOT_PARAMETER p[3];
        D3D12_DESCRIPTOR_RANGE r;
        D3D12_STATIC_SAMPLER_DESC s[RR_TEX_SLOTS];
        D3D12_ROOT_SIGNATURE_DESC rs;
        ID3DBlob *blob = NULL, *err = NULL;
        int k;
        memset(p, 0, sizeof p);
        memset(&r, 0, sizeof r);
        memset(s, 0, sizeof s);
        memset(&rs, 0, sizeof rs);
        p[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_CBV;
        p[0].Descriptor.ShaderRegister = 0;
        p[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_SRV;
        p[1].Descriptor.ShaderRegister = 1;
        r.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
        r.NumDescriptors = RR_TEX_SLOTS;
        r.BaseShaderRegister = 2;
        p[2].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
        p[2].DescriptorTable.NumDescriptorRanges = 1;
        p[2].DescriptorTable.pDescriptorRanges = &r;
        p[0].ShaderVisibility = p[1].ShaderVisibility = p[2].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        for (k = 0; k < RR_TEX_SLOTS; k++) {
            int f = k == 1 || k == 2 || (k >= 6 && k < 10);
            s[k].Filter = f ? D3D12_FILTER_ANISOTROPIC : D3D12_FILTER_MIN_MAG_MIP_POINT;
            s[k].MaxAnisotropy = f ? 16 : 1;
            s[k].AddressU = s[k].AddressV = s[k].AddressW = !f ? D3D12_TEXTURE_ADDRESS_MODE_CLAMP
                                                          : k == 1 || k == 6 ? D3D12_TEXTURE_ADDRESS_MODE_WRAP : D3D12_TEXTURE_ADDRESS_MODE_BORDER;
            s[k].BorderColor = D3D12_STATIC_BORDER_COLOR_TRANSPARENT_BLACK;
            s[k].MaxLOD = f ? D3D12_FLOAT32_MAX : 0.0f;    /* at texels: level 0 only, as Vulkan's and Metal's */
            s[k].ShaderRegister = (UINT)(2 + k);
            s[k].ShaderVisibility = D3D12_SHADER_VISIBILITY_ALL;
        }
        rs.NumParameters = 3;
        rs.pParameters = p;
        rs.NumStaticSamplers = RR_TEX_SLOTS;
        rs.pStaticSamplers = s;
        if (FAILED(serialize_root(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &blob, &err))) {
            if (err)
                ID3D10Blob_Release(err);
            return open_failed();
        }
        if (FAILED(ID3D12Device_CreateRootSignature(dev, 0, ID3D10Blob_GetBufferPointer(blob), ID3D10Blob_GetBufferSize(blob),
                                                    &IID_ID3D12RootSignature, (void **)&root))) {
            ID3D10Blob_Release(blob);
            return open_failed();
        }
        ID3D10Blob_Release(blob);
    }
    if (!runs_programs())
        return open_failed();
    tex_make(&none_colour, COLOUR, 1, 1, 1, D3D12_RESOURCE_FLAG_NONE, SHADER_READ);
    tex_make(&none_index, DXGI_FORMAT_R8_UINT, 1, 1, 1, D3D12_RESOURCE_FLAG_NONE, SHADER_READ);
    tex_make_layers(&none_array, COLOUR, 1, 1, 1, 1, 1, 1, D3D12_RESOURCE_FLAG_NONE, SHADER_READ);
    none_colour.format = RR_BGRA8;
    none_index.format = RR_R8U;
    none_array.format = RR_BGRA8;

    hwnd = (HWND)host_window_handle();
    if (hwnd) {
        DXGI_SWAP_CHAIN_DESC1 sd;
        IDXGISwapChain1 *s1 = NULL;
        int w = 0, h = 0;
        host_window_pixels(&w, &h);
        memset(&sd, 0, sizeof sd);
        sd.Width = (UINT)(w > 0 ? w : 256);
        sd.Height = (UINT)(h > 0 ? h : 224);
        sd.Format = COLOUR;
        sd.SampleDesc.Count = 1;
        sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        sd.BufferCount = FRAMES;
        sd.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        sd.Flags = SC_FLAGS;
        if (FAILED(IDXGIFactory4_CreateSwapChainForHwnd(factory, (IUnknown *)queue, hwnd, &sd, NULL, NULL, &s1)))
            return open_failed();
        IDXGISwapChain1_QueryInterface(s1, &IID_IDXGISwapChain3, (void **)&swapchain);
        IDXGISwapChain1_Release(s1);
        /* a picture is drawn once the swap chain can take it, and at most SC_LATENCY wait to be shown */
        {   /* NSHVC_DEV_FRAME_LATENCY=N, the developer's: N queued in place of SC_LATENCY (3 is DXGI's own), to compare */
            const char *v = getenv("NSHVC_DEV_FRAME_LATENCY");
            int n = v && *v ? atoi(v) : SC_LATENCY;

            sc_latency = (UINT)(n >= 1 && n <= 16 ? n : SC_LATENCY);
            IDXGISwapChain3_SetMaximumFrameLatency(swapchain, sc_latency);
        }
        sc_waitable = IDXGISwapChain3_GetFrameLatencyWaitableObject(swapchain);
        sc_w = (int)sd.Width;
        sc_h = (int)sd.Height;
        swapchain_buffers();
    }
    return 1;
}

const char *rr_name(void) { return "d3d12"; }
int rr_depth_own(void) { return 1; }      /* D32_FLOAT is a required depth-stencil format of every feature level this opens */
int rr_shifts(void) { return 1; }
int rr_depth_float(void) { return 1; }    /* D32_FLOAT_S8X24_UINT: required as well */
int rr_samples(void) { return pass_samples ? pass_samples : 4; }
int rr_samples_at_most(int n)
{
    int c;
    for (c = 16; c > 1; c /= 2)
        if (c <= n && (samples_have & c))
            return c;
    return 1;
}
const char *rr_shader_ext(void) { return "dxil"; }
const char *rr_shader_ext_source(void) { return NULL; }

/* ---- pipelines: made when first asked for, a failure kept too, found by hashing ---- */
static int integer_kind(int kind) { return kind == KIND_INDEX || kind == KIND_INDEX32; }

/* blending, where the target can blend: an integer target never does */
static void blend_of(D3D12_RENDER_TARGET_BLEND_DESC *a, int blend, int kind)
{
    memset(a, 0, sizeof *a);
    a->RenderTargetWriteMask = blend == RR_BLEND_NOCOLOUR ? 0 : D3D12_COLOR_WRITE_ENABLE_ALL;
    a->BlendEnable = blend == RR_BLEND_OVER && !integer_kind(kind);
    a->LogicOp = D3D12_LOGIC_OP_NOOP;
    a->BlendOp = a->BlendOpAlpha = D3D12_BLEND_OP_ADD;
    a->SrcBlend = a->SrcBlendAlpha = D3D12_BLEND_ONE;
    a->DestBlend = a->DestBlendAlpha = D3D12_BLEND_INV_SRC_ALPHA;
}

typedef struct { UINT64 key, key2; ID3D12PipelineState *p; int used; } PipeSlot;   /* key2: the rasteriser state and the depth bias */
static PipeSlot *pipes;
static size_t npipes, cap_pipes;

static PipeSlot *pipe_slot(UINT64 key, UINT64 key2)
{
    size_t i;
    if ((npipes + 1) * 2 > cap_pipes) {
        /* twice as many slots, every pipeline placed again */
        size_t c = cap_pipes ? cap_pipes * 2 : 256, k;
        PipeSlot *n = (PipeSlot *)calloc(c, sizeof *n);
        if (!n)
            exit(70);
        for (k = 0; k < cap_pipes; k++)
            if (pipes[k].used) {
                for (i = mix64(pipes[k].key ^ mix64(pipes[k].key2)) & (c - 1); n[i].used; i = (i + 1) & (c - 1))
                    ;
                n[i] = pipes[k];
            }
        free(pipes);
        pipes = n;
        cap_pipes = c;
    }
    for (i = mix64(key ^ mix64(key2)) & (cap_pipes - 1); pipes[i].used && (pipes[i].key != key || pipes[i].key2 != key2); i = (i + 1) & (cap_pipes - 1))
        ;
    return &pipes[i];
}

static DXGI_FORMAT kind_format(int kind) { return kind == KIND_INDEX ? DXGI_FORMAT_R8_UINT : kind == KIND_INDEX32 ? DXGI_FORMAT_R32_UINT : kind == KIND_LIGHT ? LIGHT : COLOUR; }

/* own: 0 the frame's depth; 1 a depth of its own (rr_pass.depth_own), nearer less; 2 the same, nearer greater; 3 the frame's
   depth, nearer greater (rr_pass.depth_greater in a screen's pass). The rasteriser's
   state is part of the pipeline: the cull (three bits), own, the bias as a whole number and the slope's bits: a pipeline for
   each different set a game uses */
static ID3D12PipelineState *pipe_of(const rr_cmd *c, int kind, int samples, int own)
{
    int depth = kind == KIND_SCREEN ? c->depth : 0, stencil = kind == KIND_SCREEN && (own == 0 || own == 3) ? c->stencil : 0;
    int up = own == 2 || own == 3;
    int cull = kind == KIND_SCREEN ? c->cull : 0, bias_i = 0;
    float slope = 0.0f;
    UINT64 key2;
    if (kind == KIND_SCREEN && (c->bias != 0.0f || c->slope != 0.0f)) {
        /* positive is nearer: added where nearer is greater (reversed), taken where less */
        float b = up ? c->bias : -c->bias;
        bias_i = (int)(b < -32767.0f ? -32767.0f : b > 32767.0f ? 32767.0f : b);
        slope = up ? c->slope : -c->slope;
    }
    {
        UINT32 sb;
        memcpy(&sb, &slope, sizeof sb);
        key2 = (UINT64)cull | (UINT64)(kind == KIND_SCREEN && c->front_ccw != 0) << 2 | (UINT64)own << 3 | (UINT64)(UINT16)(INT16)bias_i << 5 | (UINT64)sb << 21;
    }
    int glows = win_wide && kind == KIND_SCREEN && rr_picture_shader_last(c->program);
    UINT64 key = (UINT64)c->program | (UINT64)c->shader << 8 | (UINT64)c->blend << 24 | (UINT64)depth << 28 | (UINT64)stencil << 30 |
                 (UINT64)kind << 33 | (UINT64)(stencil ? c->read_mask : 0) << 40 | (UINT64)(stencil ? c->write_mask : 0) << 48 | (UINT64)glows << 63 | (UINT64)samples << 56;
    PipeSlot *slot = pipe_slot(key, key2);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC d;
    D3D12_DEPTH_STENCILOP_DESC so;
    ID3D12PipelineState *p = NULL;
    UINT k;
    if (slot->used)
        return slot->p;
    slot->used = 1;
    slot->key = key;
    slot->key2 = key2;
    slot->p = NULL;
    npipes++;
    if (c->shader && (c->shader >= MAX_SHADERS || !game_ps[c->shader].code)) {
        fprintf(stderr, "rr: d3d12: no game shader %u\n", c->shader);
        return NULL;
    }
    memset(&d, 0, sizeof d);
    d.pRootSignature = root;
    d.VS.pShaderBytecode = programs[c->program].vs;
    d.VS.BytecodeLength = programs[c->program].vs_size;
    d.PS.pShaderBytecode = c->shader ? game_ps[c->shader].code : programs[c->program].fs;
    d.PS.BytecodeLength = c->shader ? game_ps[c->shader].size : programs[c->program].fs_size;
    blend_of(&d.BlendState.RenderTarget[0], c->blend, kind);
    d.SampleMask = 0xFFFFFFFFu;
    d.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    /* Direct3D judges the front by the render target's winding as an image, which the engine's programs draw upright
       (clip y up, no turn or mirror here): the view's */
    d.RasterizerState.CullMode = cull == RR_CULL_BACK ? D3D12_CULL_MODE_BACK : cull == RR_CULL_FRONT ? D3D12_CULL_MODE_FRONT : D3D12_CULL_MODE_NONE;
    d.RasterizerState.FrontCounterClockwise = kind == KIND_SCREEN && c->front_ccw != 0;
    d.RasterizerState.DepthBias = bias_i;
    d.RasterizerState.SlopeScaledDepthBias = slope;
    d.RasterizerState.DepthClipEnable = TRUE;
    d.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    d.NumRenderTargets = kind == KIND_LIGHT ? (UINT)rr_picture_shader_fills(c->program) : 1;      /* their blending is the first's */
    for (k = 0; k < d.NumRenderTargets; k++)
        d.RTVFormats[k] = glows ? window_format() : kind == KIND_LIGHT && rr_picture_shader_packs(c->program) ? PACKED : kind_format(kind);
    d.SampleDesc.Count = kind == KIND_SCREEN ? (UINT)samples : 1;
    if (kind == KIND_SCREEN) {
        d.DSVFormat = own == 1 || own == 2 ? DEPTH_OWN : DEPTH;
        d.DepthStencilState.DepthEnable = depth != RR_DEPTH_OFF;
        d.DepthStencilState.DepthWriteMask = depth == RR_DEPTH_LEQUAL || depth == RR_DEPTH_SET ? D3D12_DEPTH_WRITE_MASK_ALL : D3D12_DEPTH_WRITE_MASK_ZERO;
        d.DepthStencilState.DepthFunc = depth == RR_DEPTH_SET ? D3D12_COMPARISON_FUNC_ALWAYS
                        : up ? D3D12_COMPARISON_FUNC_GREATER_EQUAL : D3D12_COMPARISON_FUNC_LESS_EQUAL;
        d.DepthStencilState.StencilEnable = stencil != RR_STENCIL_OFF;
        d.DepthStencilState.StencilReadMask = c->read_mask;
        d.DepthStencilState.StencilWriteMask = c->write_mask;
        so.StencilFailOp = so.StencilDepthFailOp = so.StencilPassOp = D3D12_STENCIL_OP_KEEP;
        so.StencilFunc = D3D12_COMPARISON_FUNC_EQUAL;
        if (stencil == RR_STENCIL_EQUAL_INC)
            so.StencilDepthFailOp = so.StencilPassOp = D3D12_STENCIL_OP_INCR_SAT;
        else if (stencil == RR_STENCIL_SET) {
            so.StencilFunc = D3D12_COMPARISON_FUNC_ALWAYS;
            so.StencilDepthFailOp = so.StencilPassOp = D3D12_STENCIL_OP_REPLACE;
        } else if (stencil == RR_STENCIL_MARK)
            so.StencilPassOp = D3D12_STENCIL_OP_REPLACE;
        d.DepthStencilState.FrontFace = d.DepthStencilState.BackFace = so;
    }
    {
        HRESULT hr = ID3D12Device_CreateGraphicsPipelineState(dev, &d, &IID_ID3D12PipelineState, (void **)&p);
        if (FAILED(hr)) {
            fprintf(stderr, "rr: d3d12: pipeline %u could not be made (0x%08lx): its draws are left out\n", c->program, (unsigned long)hr);
            p = NULL;
        }
    }
    slot->p = p;
    return p;
}

/* ---- descriptor tables: one for each different set of textures a frame binds, found by hashing;
   a slot is this frame's when its gen is, so nothing is cleared from one frame to the next ---- */
#define NO_TABLE 0xFFFFFFFFu
typedef struct { const Tex *t[RR_TEX_SLOTS]; UINT at; uint64_t gen; } Table;
static Table *tables;
static size_t cap_table_slots, ndistinct;
static UINT ntables;                    /* tables placed in the heap this frame */
static uint64_t tables_gen;
/* the most tables (and different sets) a frame has needed in this window of
   UNUSED_FRAMES frames and in the one before, and when this one began */
static UINT peak_tables, prev_tables;
static size_t peak_distinct, prev_distinct;
static uint64_t peak_frame;
static UINT failed_need;                /* the need a heap could not be grown to: not tried again until it changes */

/* the light targets drawn by the passes gone through so far, a bit each, while the tables are made (tables_prepare): one made
   this frame is empty to the passes before the one that draws it, and not to those after */
static uint64_t light_drawn;

/* the texture binding `slot` reads: one of another kind than the binding's
   (colour, integer, array of colour) reads as none, said once a frame */
static const Tex *slot_tex(int32_t t, int slot)
{
    static uint64_t said;
    const Tex *r = NULL;
    if (t == RR_TEX_FRAME)
        r = &screen_res[0];
    else if (t == RR_TEX_EXTRA0 || t == RR_TEX_EXTRA1)
        r = &screen_res[t == RR_TEX_EXTRA0 ? 1 : 2];
    else if (t == RR_TEX_PICTURE)
        r = &picture;
    else if (t <= RR_TEX_SIDE0 && t > RR_TEX_SIDE0 - RR_SIDES)
        r = &screen_res[4 + (RR_TEX_SIDE0 - t)];
    else if (t <= RR_TEX_LIGHT0 && t > RR_TEX_LIGHT0 - RR_LIGHTS)
        r = light[RR_TEX_LIGHT0 - t].r && light[RR_TEX_LIGHT0 - t].fresh[0] && !(light_drawn >> (RR_TEX_LIGHT0 - t) & 1) ? &none_colour : &light[RR_TEX_LIGHT0 - t];
    else if (t > 0 && t < MAX_TEXTURES)
        r = &tex[t];
    if (r && r->r) {
        int integer = r->format < RR_BGRA8;
        if (slot < 3 || slot >= 9 ? !r->array && !integer : slot < 6 ? !r->array && integer : r->array && !integer)
            return r;
        if (said != frame_no) {
            said = frame_no;
            fprintf(stderr, "rr: d3d12: texture %d is of another kind than binding %d reads: read as none\n", (int)t, slot + 2);
        }
    }
    return slot >= 9 || slot < 3 ? &none_colour : slot >= 6 ? &none_array : &none_index;
}

/* t's view at descriptor `at`: every level (and layer), or level `only` alone
   (>= 0), of layer `layer` alone if an array */
static void srv_put_layer(UINT at, const Tex *t, int only, int layer)
{
    D3D12_SHADER_RESOURCE_VIEW_DESC sv;
    D3D12_CPU_DESCRIPTOR_HANDLE h;
    memset(&sv, 0, sizeof sv);
    sv.Format = format_of(t->format);
    sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
    sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
    if (t->array) {
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
        sv.Texture2DArray.MostDetailedMip = only >= 0 ? (UINT)only : 0;
        sv.Texture2DArray.MipLevels = only >= 0 ? 1 : (UINT)(t->levels > 0 ? t->levels : 1);
        sv.Texture2DArray.FirstArraySlice = only >= 0 ? (UINT)layer : 0;
        sv.Texture2DArray.ArraySize = only >= 0 ? 1 : (UINT)(t->layers > 0 ? t->layers : 1);
    } else {
        sv.Texture2D.MostDetailedMip = only >= 0 ? (UINT)only : 0;
        sv.Texture2D.MipLevels = only >= 0 ? 1 : (UINT)(t->levels > 0 ? t->levels : 1);
    }
    S->heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(S->heap, &h);
    h.ptr += (SIZE_T)at * srv_step;
    ID3D12Device_CreateShaderResourceView(dev, t->r, &sv, h);
}

static void srv_put(UINT at, const Tex *t) { srv_put_layer(at, t, -1, 0); }

static uint64_t tables_hash(const Tex *const *t)
{
    uint64_t h = 0;
    int k;
    for (k = 0; k < RR_TEX_SLOTS; k++)
        h = mix64(h ^ (uint64_t)(uintptr_t)t[k] ^ (uint64_t)k << 56);
    return h;
}

/* the hash at c slots, this frame's tables placed again */
static void tables_rehash(size_t c)
{
    Table *n = (Table *)calloc(c, sizeof *n);
    size_t k, i;
    if (!n)
        exit(70);
    for (k = 0; k < cap_table_slots; k++)
        if (tables[k].gen == tables_gen) {
            for (i = tables_hash(tables[k].t) & (c - 1); n[i].gen == tables_gen; i = (i + 1) & (c - 1))
                ;
            n[i] = tables[k];
        }
    free(tables);
    tables = n;
    cap_table_slots = c;
}

/* this frame's slot for a set of textures, found or taken */
static Table *table_slot(const Tex *const *t)
{
    size_t i = 0;
    if (cap_table_slots)
        for (i = tables_hash(t) & (cap_table_slots - 1); tables[i].gen == tables_gen; i = (i + 1) & (cap_table_slots - 1))
            if (!memcmp(tables[i].t, t, sizeof tables[i].t))
                return &tables[i];
    /* a new set: the hash kept at most half full */
    if ((ndistinct + 1) * 2 > cap_table_slots) {
        tables_rehash(cap_table_slots ? cap_table_slots * 2 : 256);
        for (i = tables_hash(t) & (cap_table_slots - 1); tables[i].gen == tables_gen; i = (i + 1) & (cap_table_slots - 1))
            ;
    }
    memcpy(tables[i].t, t, sizeof tables[i].t);
    tables[i].gen = tables_gen;
    tables[i].at = NO_TABLE;
    ndistinct++;
    return &tables[i];
}

static void slot_texes(const int32_t *ids, const Tex **t)
{
    int k;
    for (k = 0; k < RR_TEX_SLOTS; k++)
        t[k] = slot_tex(ids ? ids[k] : 0, k);
}

static int pass_target(const rr_pass *ps, int ow, int oh, int wok, int *kind, int *tw, int *th, Tex **to);

/* how many light targets a pass fills */
static int lights_of(const rr_pass *ps) { return ps->layer + ps->more < RR_LIGHTS ? 1 + ps->more : 1; }

/* the frame's tables: each different set of textures its draws bind, once,
   and room for the levels its mips make; the heap made just large enough
   (within the device's most), and smaller again when it has long been far
   larger than frames need. This slot's last frame has finished. */
static void tables_prepare(const rr_frame *f, int ow, int oh, int wok)
{
    size_t p, i, k;
    UINT need, size;
    tables_gen++;
    ndistinct = 0;
    ntables = 0;
    for (p = 0; p < f->npasses; p++) {
        const rr_pass *ps = &f->passes[p];
        Tex *to;
        int kind, tw, th;
        if (!pass_target(ps, ow, oh, wok, &kind, &tw, &th, &to))
            continue;
        for (i = ps->first; i < ps->first + ps->count; i++) {
            const Tex *t[RR_TEX_SLOTS];
            slot_texes(f->cmds[i].tex, t);
            table_slot(t);
        }
        for (k = 0; ps->target == RR_TARGET_LIGHT && ps->layer < RR_LIGHTS && k < (size_t)lights_of(ps); k++)
            light_drawn |= (uint64_t)1 << (ps->layer + k);
    }
    light_drawn = 0;
    need = (UINT)(ndistinct + mip_blocks + 1 < MAX_TABLES ? ndistinct + mip_blocks + 1 : MAX_TABLES);
    if (ndistinct + mip_blocks + 1 > MAX_TABLES)
        fprintf(stderr, "rr: d3d12: %zu sets of textures in a frame, past the %u a heap holds: the rest left out\n", ndistinct + mip_blocks + 1,
                (unsigned)MAX_TABLES);
    /* the heap: grown to what this frame needs, by doubling; shrunk to twice the most a frame has needed
       in this window and the one before when it is four times that, so a heavy frame now and then keeps it */
    if (frame_no - peak_frame >= UNUSED_FRAMES) {
        prev_tables = peak_tables;
        prev_distinct = peak_distinct;
        peak_tables = 0;
        peak_distinct = 0;
        peak_frame = frame_no;
    }
    if (need > peak_tables)
        peak_tables = need;
    if (ndistinct > peak_distinct)
        peak_distinct = ndistinct;
    {
        UINT most = peak_tables > prev_tables ? peak_tables : prev_tables;
        size_t most_distinct = peak_distinct > prev_distinct ? peak_distinct : prev_distinct;
        size = S->tables;
        if (size < need) {
            while (size < need)
                size = size * 2 < MAX_TABLES ? size * 2 : MAX_TABLES;
        } else if (size > MIN_TABLES && size / 4 > most) {
            size = most * 2 > MIN_TABLES ? most * 2 : MIN_TABLES;
        }
        /* a heap that could not be made larger leaves the sets past its room out, said once: tried again
           only when the need changes */
        if (size > S->tables && need == failed_need)
            size = S->tables;
        if (!srv_heap_make(size) && size > S->tables)
            failed_need = need;
        else if (S->tables >= need)
            failed_need = 0;
        /* the hash, smaller again when it has long been far larger than frames need */
        if (cap_table_slots > 1024 && cap_table_slots / 8 > most_distinct + 1) {
            size_t c = 256;
            while (c < (most_distinct + 1) * 4)
                c *= 2;
            tables_rehash(c);
        }
    }
    /* each set's views, written once */
    for (k = 0; k < cap_table_slots; k++)
        if (tables[k].gen == tables_gen) {
            int j;
            if (ntables >= S->tables) {
                tables[k].at = NO_TABLE;
                continue;
            }
            tables[k].at = ntables++ * RR_TEX_SLOTS;
            for (j = 0; j < RR_TEX_SLOTS; j++)
                srv_put(tables[k].at + (UINT)j, tables[k].t[j]);
        }
}

static D3D12_GPU_DESCRIPTOR_HANDLE table_at(UINT at)
{
    D3D12_GPU_DESCRIPTOR_HANDLE g;
    S->heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(S->heap, &g);
    g.ptr += (UINT64)at * srv_step;
    return g;
}

/* a draw's table, made ready by tables_prepare: 0 when the heap had no room for it */
static int table_of(const int32_t *ids, D3D12_GPU_DESCRIPTOR_HANDLE *g)
{
    const Tex *t[RR_TEX_SLOTS];
    Table *e;
    slot_texes(ids, t);
    e = table_slot(t);
    if (e->at == NO_TABLE)
        return 0;
    *g = table_at(e->at);
    return 1;
}

/* a table whose first view is level `level` of t alone (of layer `layer` if an array), for making the next: 0 when no room */
static int table_level(const Tex *t, int level, int layer, D3D12_GPU_DESCRIPTOR_HANDLE *g)
{
    UINT at;
    int k;
    if (ntables >= S->tables)
        return 0;
    at = ntables++ * RR_TEX_SLOTS;
    srv_put_layer(at, t, level, layer);
    for (k = 1; k < RR_TEX_SLOTS; k++)
        srv_put(at + (UINT)k, k >= 9 || k < 3 ? &none_colour : k >= 6 ? &none_array : &none_index);
    *g = table_at(at);
    return 1;
}

/* ---- a frame ---- */
/* the screen (screen_ms's index) a pass target is: the frame, the extra targets, the window, a side target; -1 none */
static int screen_at(const rr_pass *ps)
{
    return ps->target <= RR_TARGET_EXTRA1 ? (int)ps->target : ps->target == RR_TARGET_WINDOW ? 3 : ps->target == RR_TARGET_SIDE ? 4 + (int)(ps->layer % RR_SIDES) : -1;
}

/* the samples a pixel of what a pass draws into has */
static int pass_n(const rr_pass *ps)
{
    int sc = screen_at(ps);
    return sc < 0 ? 1 : sc < 4 ? pass_samples : (int)ps->samples;
}

/* a side target with a size of its own: it feeds textures, and runs as a texture's pass does (rr.h) */
static int sized(const rr_pass *ps) { return ps->target == RR_TARGET_SIDE && ps->width && ps->height; }

/* whether a pass is left out: a texture's (and a light's, and a sized side target's) when the frame is run again for a read, the window's
   without `window`, the others' without `others` */
static int pass_out(const rr_pass *ps, int window, int others, int again)
{
    if (rr_not_now(ps, again && swapchain))
        return 1;
    if (ps->when == RR_READ)
        return 0;
    return ps->target == RR_TARGET_TEXTURE || ps->target == RR_TARGET_LIGHT || sized(ps) ? again : ps->target == RR_TARGET_WINDOW ? !window : !others;
}

static void screen_free(int k)
{
    tex_free(&screen_ms[k]);
    tex_free(&screen_ds[k]);
    tex_free(&screen_res[k]);
    screen_w[k] = screen_h[k] = screen_samp[k] = screen_own[k] = 0;
}

/* a screen target (0 the frame, 1 and 2 the extra ones, 3 the window's, 4 and on side targets) of w x h and `samples` */
static int screen_wide;                 /* the window's target as it was made: win_wide */
static void screen_fit(int k, int w, int h, int samples, int own)
{
    D3D12_DEPTH_STENCIL_VIEW_DESC dv;
    if (screen_w[k] == w && screen_h[k] == h && screen_samp[k] == samples && screen_own[k] == own && (k != 3 || screen_wide == win_wide))
        return;
    screen_free(k);
    memset(&dv, 0, sizeof dv);
    dv.Format = own ? DEPTH_OWN : DEPTH;
    dv.ViewDimension = samples > 1 ? D3D12_DSV_DIMENSION_TEXTURE2DMS : D3D12_DSV_DIMENSION_TEXTURE2D;
    if (samples > 1) {
        tex_make(&screen_ms[k], k == 3 ? window_format() : COLOUR, w, h, samples, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, D3D12_RESOURCE_STATE_RENDER_TARGET);
        ID3D12Device_CreateRenderTargetView(dev, screen_ms[k].r, NULL, rtv(rtv_slot(k)));
    }
    tex_make(&screen_ds[k], own ? DEPTH_OWN : DEPTH, w, h, samples, D3D12_RESOURCE_FLAG_ALLOW_DEPTH_STENCIL, D3D12_RESOURCE_STATE_DEPTH_WRITE);
    ID3D12Device_CreateDepthStencilView(dev, screen_ds[k].r, &dv, dsv(k));
    if (k != 3) {
        /* at one sample the readable texture is what is drawn into */
        tex_make(&screen_res[k], COLOUR, w, h, 1, samples > 1 ? D3D12_RESOURCE_FLAG_NONE : D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, SHADER_READ);
        screen_res[k].format = RR_BGRA8;
        if (samples == 1)
            ID3D12Device_CreateRenderTargetView(dev, screen_res[k].r, NULL, rtv(rtv_slot(k)));
    }
    screen_w[k] = w;
    screen_h[k] = h;
    screen_samp[k] = samples;
    screen_own[k] = own;
    if (k == 3)
        screen_wide = win_wide;
}

/* the window-sized targets the passes draw into, made at this size, and only
   while passes use them (`window`: the window's pass runs; `others`: the other
   screens', the side targets' and the picture's do); one not drawn into is let
   go when long unused, or no longer the window's size, and reads of it read
   nothing */
static void targets_fit(const rr_frame *f, int w, int h, int window, int others, int again)
{
    int k, pic = 0, used[SCREENS] = { 0 }, count[SCREENS] = { 0 }, own[SCREENS] = { 0 }, tw[SCREENS] = { 0 }, th[SCREENS] = { 0 };
    size_t p;
    for (p = 0; p < f->npasses; p++) {
        const rr_pass *ps = &f->passes[p];
        int t = ps->target, sc = screen_at(ps);
        /* a read's own light targets are there before it: its tables are made with the frame's */
        if (t == RR_TARGET_TEXTURE || (pass_out(ps, window, others, again) && !(t == RR_TARGET_LIGHT && ps->when == RR_READ)))
            continue;
        if (ps->target != RR_TARGET_LIGHT && sc >= 0) {
            used[sc] = 1;
            count[sc] = pass_n(ps);
            own[sc] = t == RR_TARGET_SIDE && ps->depth_own;
            tw[sc] = sized(ps) ? (int)ps->width : w;
            th[sc] = sized(ps) ? (int)ps->height : h;
        } else if (t == RR_TARGET_PICTURE) {
            pic = 1;
        } else if (t == RR_TARGET_LIGHT && ps->layer < RR_LIGHTS && ps->width && ps->height) {
            int j;
            for (j = (int)ps->layer; j < (int)ps->layer + lights_of(ps); j++) {
                Tex *l = &light[j];
                if (!l->r || l->w != (int)ps->width || l->h != (int)ps->height) {
                    tex_make(l, rr_light_packs(f, ps) ? PACKED : LIGHT, (int)ps->width, (int)ps->height, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, SHADER_READ);
                    l->format = rr_light_packs(f, ps) ? RR_RGB10A2 : RR_RGBA16F;
                    l->rtv = RTVS - RR_LIGHTS + j;
                    ID3D12Device_CreateRenderTargetView(dev, l->r, NULL, rtv(l->rtv));
                }
                light_used[j] = frame_no;
            }
        }
    }
    for (k = 0; k < RR_LIGHTS; k++)
        if (light[k].r && frame_no - light_used[k] > UNUSED_FRAMES)
            tex_free(&light[k]);
    for (k = 0; k < SCREENS; k++) {
        if (used[k]) {
            screen_fit(k, tw[k], th[k], count[k], own[k]);
            screen_sized[k] = tw[k] != w || th[k] != h;
            screen_used[k] = frame_no;
        } else if (screen_w[k] && (frame_no - screen_used[k] > UNUSED_FRAMES || (!screen_sized[k] && (screen_w[k] != w || screen_h[k] != h)))) {
            /* not drawn into this frame: let go when long unused, or when no longer the window's size (one of its own size
               is kept: a frame run again for a read leaves it out, and it is what it was) */
            screen_free(k);
        }
    }
    if (pic) {
        if (!picture.r || picture.w != w || picture.h != h) {
            tex_make(&picture, COLOUR, w, h, 1, D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET, SHADER_READ);
            picture.format = RR_BGRA8;
            picture.rtv = 4;
            ID3D12Device_CreateRenderTargetView(dev, picture.r, NULL, rtv(4));
        }
        picture_used = frame_no;
    } else if (picture.r && (frame_no - picture_used > UNUSED_FRAMES || picture.w != w || picture.h != h)) {
        tex_free(&picture);
        picture.w = picture.h = 0;
    }
}

/* the frame's textures made, before anything reads their sizes */
static void make_textures(const rr_frame *f)
{
    size_t i;
    for (i = 0; i < f->ntexops; i++) {
        const rr_tex_op *o = &f->texops[i];
        Tex *t;
        int levels, lv, ly, array, layers;
        if (o->op != RR_TEX_CREATE)
            continue;
        if (o->id >= MAX_TEXTURES) {
            fprintf(stderr, "rr: d3d12: texture %u past the most\n", o->id);
            continue;
        }
        t = &tex[o->id];
        levels = o->flags & RR_TEX_MIPS && o->format == RR_BGRA8 ? levels_of((int)o->w, (int)o->h) : 1;
        array = (o->flags & RR_TEX_ARRAY) != 0;
        layers = array && o->layers ? (int)o->layers : 1;
        tex_make_layers(t, format_of(o->format), (int)o->w, (int)o->h, 1, levels, layers, array,
                        o->flags & RR_TEX_TARGET ? D3D12_RESOURCE_FLAG_ALLOW_RENDER_TARGET : D3D12_RESOURCE_FLAG_NONE, SHADER_READ);
        t->format = o->format;
        t->target = (o->flags & RR_TEX_TARGET) != 0;
        t->made_frame = frame_no;
        t->made_at = i;
        if (t->target) {
            /* a render-target view for each layer's each level, in a heap of
               the texture's own (made with it, let go with it): as many as any
               texture needs, never short of room */
            D3D12_DESCRIPTOR_HEAP_DESC hd;
            memset(&hd, 0, sizeof hd);
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
            hd.NumDescriptors = (UINT)(levels * layers);
            if (FAILED(ID3D12Device_CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&t->rh))) {
                fprintf(stderr, "rr: d3d12: no room for texture %u's %d views\n", o->id, levels * layers);
                exit(70);
            }
            t->rtvs = levels * layers;
            for (ly = 0; ly < layers; ly++)
                for (lv = 0; lv < levels; lv++) {
                    D3D12_RENDER_TARGET_VIEW_DESC rv;
                    memset(&rv, 0, sizeof rv);
                    rv.Format = format_of(o->format);
                    if (array) {
                        rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2DARRAY;
                        rv.Texture2DArray.MipSlice = (UINT)lv;
                        rv.Texture2DArray.FirstArraySlice = (UINT)ly;
                        rv.Texture2DArray.ArraySize = 1;
                    } else {
                        rv.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
                        rv.Texture2D.MipSlice = (UINT)lv;
                    }
                    ID3D12Device_CreateRenderTargetView(dev, t->r, &rv, tex_rtv(t, ly * levels + lv));
                }
        }
    }
}

/* the frame's texture writes, into the command list */
static void record_texops(const rr_frame *f)
{
    size_t i;
    UINT64 need = 0, at = 0;
    /* the upload buffer: each write's rows at a pitch of 256 bytes, from 512-byte places */
    for (i = 0; i < f->ntexops; i++) {
        const rr_tex_op *o = &f->texops[i];
        if (o->op == RR_TEX_WRITE && o->id < MAX_TEXTURES)
            need += 512 + ((UINT64)o->w * 4 + 255) / 256 * 256 * o->h;
    }
    if (need)
        buf_fit(&S->staging, need);
    /* a texture made reads 0 until written (rr.h): a committed one is made
       zeroed, but one drawn into must be cleared before its first use */
    for (i = 0; i < f->ntexops; i++) {
        const rr_tex_op *o = &f->texops[i];
        static const FLOAT zero[4] = { 0, 0, 0, 0 };
        Tex *t;
        int k;
        if (o->op != RR_TEX_CREATE || o->id >= MAX_TEXTURES || !tex[o->id].r || !tex[o->id].target)
            continue;
        t = &tex[o->id];
        if (t->made_frame != frame_no || t->made_at != i)
            continue;                   /* made again later this frame: that one is cleared */
        transition(t->r, &t->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
        for (k = 0; k < t->rtvs; k++)
            ID3D12GraphicsCommandList_ClearRenderTargetView(list, tex_rtv(t, k), zero, 0, NULL);
        transition(t->r, &t->state, SHADER_READ);
    }
    for (i = 0; i < f->ntexops; i++) {
        const rr_tex_op *o = &f->texops[i];
        Tex *t;
        D3D12_TEXTURE_COPY_LOCATION to, from;
        UINT row, pitch, y;
        if (o->op != RR_TEX_WRITE || o->id >= MAX_TEXTURES || !tex[o->id].r)
            continue;
        /* a write before the texture's last making went to the texture it replaced */
        if (tex[o->id].made_frame == frame_no && i < tex[o->id].made_at)
            continue;
        if ((uint64_t)o->x + o->w > (uint64_t)tex[o->id].w || (uint64_t)o->y + o->h > (uint64_t)tex[o->id].h || !o->w || !o->h) {
            fprintf(stderr, "rr: d3d12: a write past texture %u's edge left out\n", o->id);
            continue;
        }
        t = &tex[o->id];
        row = o->w * (UINT)bytes_of(t->format);
        pitch = (row + 255) / 256 * 256;
        at = (at + 511) / 512 * 512;
        for (y = 0; y < o->h; y++)
            memcpy((char *)S->staging.at + at + (UINT64)y * pitch, f->upload + o->at + (size_t)y * row, row);
        memset(&to, 0, sizeof to);
        memset(&from, 0, sizeof from);
        from.pResource = S->staging.r;
        from.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        from.PlacedFootprint.Offset = at;
        from.PlacedFootprint.Footprint.Format = format_of(t->format);
        from.PlacedFootprint.Footprint.Width = o->w;
        from.PlacedFootprint.Footprint.Height = o->h;
        from.PlacedFootprint.Footprint.Depth = 1;
        from.PlacedFootprint.Footprint.RowPitch = pitch;
        to.pResource = t->r;
        to.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        transition(t->r, &t->state, D3D12_RESOURCE_STATE_COPY_DEST);
        ID3D12GraphicsCommandList_CopyTextureRegion(list, &to, o->x, o->y, 0, &from, NULL);
        t->fresh[0] = 0;                /* written: a pass that keeps what it held keeps this */
        transition(t->r, &t->state, SHADER_READ);
        at += (UINT64)pitch * o->h;
    }
}

/* a pass's target: its kind, size, and whether it can be drawn into (the window's: `wok`, a place to resolve it) */
static int pass_target(const rr_pass *ps, int ow, int oh, int wok, int *kind, int *tw, int *th, Tex **to)
{
    int sc = screen_at(ps);
    *to = NULL;
    *tw = ow;
    *th = oh;
    if (sc >= 0) {
        *kind = KIND_SCREEN;
        if (sized(ps)) {
            *tw = (int)ps->width;
            *th = (int)ps->height;
        }
        return screen_w[sc] > 0 && (sc != 3 || wok);
    }
    if (ps->target == RR_TARGET_TEXTURE) {
        Tex *t;
        if (ps->texture >= MAX_TEXTURES)
            return 0;
        t = &tex[ps->texture];
        /* a texture not made to be drawn into, or an array's layer it has not, is no target */
        if (!t->r || !t->target || (t->array && ps->layer >= (uint32_t)t->layers))
            return 0;
        *to = t;
        *kind = t->format == RR_R8U ? KIND_INDEX : t->format == RR_R32U ? KIND_INDEX32 : KIND_COLOUR;
    } else if (ps->target == RR_TARGET_LIGHT) {
        *tw = (int)ps->width;           /* its own, made or not, or still of another size */
        *th = (int)ps->height;
        *to = ps->layer < RR_LIGHTS ? &light[ps->layer] : NULL;
        *kind = KIND_LIGHT;
        if (!*to || !(*to)->r) {
            *to = NULL;
            return 0;
        }
        return 1;
    } else {
        *to = &picture;
        *kind = KIND_COLOUR;
        if (!picture.r)
            return 0;
    }
    *tw = (*to)->w;
    *th = (*to)->h;
    return 1;
}

/* the window lasts as long as the renderer: nothing kept on one that went */
void rr_window(void) {}

/* whether the frame has a pass into the picture target: an interlaced picture */
static int has_picture(const rr_frame *f)
{
    size_t p;
    for (p = 0; p < f->npasses; p++)
        if (f->passes[p].target == RR_TARGET_PICTURE)
            return 1;
    return 0;
}

/* whether the frame has a pass into the window */
static int has_window(const rr_frame *f)
{
    size_t p;
    for (p = 0; p < f->npasses; p++)
        if (f->passes[p].target == RR_TARGET_WINDOW)
            return 1;
    return 0;
}

/* the frame's passes recorded: the textures' (not when `again`, a frame being
   run again for reading: they are what they were), the window's when
   `window` (resolved into wres, in state *wstate, left in wfinal) and the
   other screens' and the picture's when `others` */
static void record_passes(const rr_frame *f, int ow, int oh, float aspect, int window, int others, int again, ID3D12Resource *wres,
                          D3D12_RESOURCE_STATES *wstate, D3D12_RESOURCE_STATES wfinal)
{
    size_t i, p;
    for (p = 0; p < f->npasses; p++) {
        const rr_pass *ps = &f->passes[p];
        D3D12_CPU_DESCRIPTOR_HANDLE rt;
        int kind, tw, th, layer = 0, vx, vy, vw, vh, sc = screen_at(ps), own = ps->target == RR_TARGET_SIDE && ps->depth_own ? (ps->depth_greater ? 2 : 1) : ps->depth_greater ? 3 : 0;
        Tex *to;
        if (pass_out(ps, window, others, again))
            continue;
        if (!pass_target(ps, ow, oh, wres != NULL, &kind, &tw, &th, &to)) {
            if (ps->count)
                fprintf(stderr, "rr: d3d12: a pass into no target (%u, texture %u, layer %u) left out\n", ps->target, ps->texture, ps->layer);
            continue;
        }
        /* the view: the frame's units shown at their aspect, centred in this target; a
           window-sized target with no window and no RR_SIZE is the units themselves, filled */
        rr_view(ps->target == RR_TARGET_TEXTURE ? f->aspect : aspect, tw, th, &vx, &vy, &vw, &vh);
        if (kind == KIND_SCREEN) {
            D3D12_CPU_DESCRIPTOR_HANDLE ds = dsv(sc);
            if (screen_samp[sc] <= 1)
                transition(screen_res[sc].r, &screen_res[sc].state, D3D12_RESOURCE_STATE_RENDER_TARGET);     /* drawn straight into */
            rt = rtv(rtv_slot(sc));
            ID3D12GraphicsCommandList_OMSetRenderTargets(list, 1, &rt, FALSE, &ds);
            ID3D12GraphicsCommandList_ClearRenderTargetView(list, rt, ps->clear, 0, NULL);
            if (own == 1 || own == 2)
                ID3D12GraphicsCommandList_ClearDepthStencilView(list, ds, D3D12_CLEAR_FLAG_DEPTH, ps->depth_clear, 0, 0, NULL);
            else
                ID3D12GraphicsCommandList_ClearDepthStencilView(list, ds, D3D12_CLEAR_FLAG_DEPTH | D3D12_CLEAR_FLAG_STENCIL, own == 3 ? 0.0f : 1.0f, 0, 0, NULL);
        } else {
            layer = to->array ? (int)ps->layer : 0;
            transition(to->r, &to->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            rt = tex_rtv(to, layer * to->levels);
            {
                D3D12_CPU_DESCRIPTOR_HANDLE rts[RR_LIGHTS_AT_ONCE] = { rt };
                UINT n = 1;
                for (; kind == KIND_LIGHT && n < (UINT)lights_of(ps); n++) {
                    transition(to[n].r, &to[n].state, D3D12_RESOURCE_STATE_RENDER_TARGET);
                    rts[n] = tex_rtv(&to[n], 0);
                    to[n].fresh[0] = 0;         /* wholly drawn */
                }
                ID3D12GraphicsCommandList_OMSetRenderTargets(list, n, rts, FALSE, NULL);
            }
            /* kept, unless just made: then cleared */
            if (!ps->load || to->fresh[layer]) {
                FLOAT clear[4];
                memcpy(clear, ps->clear, sizeof clear);
                if (integer_kind(kind))
                    clear[1] = clear[2] = clear[3] = 0;
                ID3D12GraphicsCommandList_ClearRenderTargetView(list, rt, clear, 0, NULL);
            }
            to->fresh[layer] = 0;
        }
        /* what is seen only round the picture, where the picture fills the window: cleared and no more */
        for (i = ps->first; i < ps->first + ps->count && !(ps->round && vx <= 0 && vy <= 0 && vx + vw >= tw && vy + vh >= th); i++) {
            const rr_cmd *c = &f->cmds[i];
            ID3D12PipelineState *pl = pipe_of(c, kind, kind == KIND_SCREEN ? pass_n(ps) : 1, own);
            D3D12_VIEWPORT vp;
            D3D12_RECT sr;
            D3D12_GPU_DESCRIPTOR_HANDLE table;
            int view = c->space == RR_SPACE_VIEW;
            if (!pl || !c->vertices || !c->instances || !table_of(c->tex, &table))
                continue;
            vp.TopLeftX = view ? (FLOAT)vx : (FLOAT)c->aside;
            vp.TopLeftY = view ? (FLOAT)vy : (FLOAT)c->down;
            vp.Width = view ? (FLOAT)vw : (FLOAT)tw;
            vp.Height = view ? (FLOAT)vh : ps->tall ? (FLOAT)ps->tall : (FLOAT)th;
            vp.MinDepth = 0;
            vp.MaxDepth = c->depth_max > 0.0f ? c->depth_max : 1.0f;
            sr.left = sr.top = 0;
            sr.right = tw;
            sr.bottom = th;
            if (c->scissor) {
                /* the rectangle in the draw's own units: the frame's in view space, target pixels else */
                int x0, y0, x1, y1;
                rr_scissor(f->uniforms[c->uniform].f[2], view ? f->width : tw, view ? f->height : th, (int)vp.TopLeftX, (int)vp.TopLeftY,
                           (int)vp.Width, (int)vp.Height, &x0, &y0, &x1, &y1);
                if (x1 <= x0 || y1 <= y0)
                    continue;
                sr.left = x0;
                sr.top = y0;
                sr.right = x1;
                sr.bottom = y1;
            }
            if (rr_twice(ps, c)) {
                vp.Width *= 2;
                vp.Height *= 2;
            }
            if (c->only[2]) {
                int x0 = (int)sr.left, y0 = (int)sr.top, x1 = (int)sr.right, y1 = (int)sr.bottom;
                if (!rr_only(c, &x0, &y0, &x1, &y1))
                    continue;
                sr.left = x0;
                sr.top = y0;
                sr.right = x1;
                sr.bottom = y1;
            }
            ID3D12GraphicsCommandList_SetPipelineState(list, pl);
            ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(list, 0, ID3D12Resource_GetGPUVirtualAddress(S->ubuf.r) +
                                                                            (UINT64)c->uniform * 256);
            ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list, 2, table);
            ID3D12GraphicsCommandList_RSSetViewports(list, 1, &vp);
            ID3D12GraphicsCommandList_RSSetScissorRects(list, 1, &sr);
            ID3D12GraphicsCommandList_OMSetStencilRef(list, c->ref);
            ID3D12GraphicsCommandList_IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ID3D12GraphicsCommandList_DrawInstanced(list, c->vertices, c->instances, 0, 0);
        }
        if (kind == KIND_SCREEN) {
            /* resolved into its texture, or the window's into the back buffer (or the texture read back); at one sample it was drawn into its texture */
            ID3D12Resource *dres = sc == 3 ? wres : screen_res[sc].r;
            D3D12_RESOURCE_STATES *dstate = sc == 3 ? wstate : &screen_res[sc].state;
            Tex *src = &screen_ms[sc];
            if (screen_samp[sc] <= 1) {
                transition(screen_res[sc].r, &screen_res[sc].state, SHADER_READ);
                continue;
            }
            transition(src->r, &src->state, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
            transition(dres, dstate, D3D12_RESOURCE_STATE_RESOLVE_DEST);
            ID3D12GraphicsCommandList_ResolveSubresource(list, dres, 0, src->r, 0, sc == 3 ? window_format() : COLOUR);
            transition(src->r, &src->state, D3D12_RESOURCE_STATE_RENDER_TARGET);
            transition(dres, dstate, sc == 3 ? wfinal : SHADER_READ);
            continue;
        }
        transition(to->r, &to->state, SHADER_READ);
        if (ps->target == RR_TARGET_TEXTURE && ps->mips && to->levels > 1 && !integer_kind(kind)) {
            /* its smaller levels (that layer's), each the mean of the one before (the renderer's own program) */
            rr_cmd mc;
            ID3D12PipelineState *pl;
            int lv, w = to->w, h = to->h;
            memset(&mc, 0, sizeof mc);
            mc.program = to->array ? RR_MIPS_LAYER : RR_MIPS;
            pl = pipe_of(&mc, KIND_COLOUR, 1, 0);
            for (lv = 1; pl && lv < to->levels && mip_at < mip_blocks; lv++) {
                D3D12_CPU_DESCRIPTOR_HANDLE lr = tex_rtv(to, layer * to->levels + lv);
                UINT sub = (UINT)(lv + layer * to->levels);
                D3D12_VIEWPORT vp;
                D3D12_RECT sr;
                D3D12_GPU_DESCRIPTOR_HANDLE table;
                rr_uniform u;
                if (!table_level(to, lv - 1, layer, &table))
                    break;              /* no room in the heap: the smaller levels left as they were */
                w = w > 1 ? w / 2 : 1;
                h = h > 1 ? h / 2 : 1;
                memset(&u, 0, sizeof u);
                u.f[0][0] = (float)w;
                u.f[0][1] = (float)h;
                u.f[0][2] = 1.0f;
                u.f[0][3] = 0.0f;       /* the orientation code (rr.h): clip y up, not turned */
                memcpy((char *)S->ubuf.at + (f->nuniforms + mip_at) * 256, &u, sizeof u);
                vp.TopLeftX = vp.TopLeftY = 0;
                vp.Width = (FLOAT)w;
                vp.Height = (FLOAT)h;
                vp.MinDepth = 0;
                vp.MaxDepth = 1;
                sr.left = sr.top = 0;
                sr.right = w;
                sr.bottom = h;
                transition_level(to->r, sub, SHADER_READ, D3D12_RESOURCE_STATE_RENDER_TARGET);
                ID3D12GraphicsCommandList_OMSetRenderTargets(list, 1, &lr, FALSE, NULL);
                ID3D12GraphicsCommandList_SetPipelineState(list, pl);
                ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(list, 0, ID3D12Resource_GetGPUVirtualAddress(S->ubuf.r) +
                                                                                (UINT64)(f->nuniforms + mip_at) * 256);
                ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(list, 2, table);
                ID3D12GraphicsCommandList_RSSetViewports(list, 1, &vp);
                ID3D12GraphicsCommandList_RSSetScissorRects(list, 1, &sr);
                ID3D12GraphicsCommandList_IASetPrimitiveTopology(list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
                ID3D12GraphicsCommandList_DrawInstanced(list, 6, 1, 0, 0);
                transition_level(to->r, sub, D3D12_RESOURCE_STATE_RENDER_TARGET, SHADER_READ);
                mip_at++;
            }
        }
    }
}

/* the swap chain's buffers of the window's size, and of floats or not: 1 if they are now. No work of any frame's may be left with
   them (wait) */
static int swapchain_fit(int w, int h, int wide, void (*wait)(void))
{
    UINT j;
    HRESULT hr;
    if (w == sc_w && h == sc_h && wide == sc_wide)
        return 1;
    wait();
    for (j = 0; j < FRAMES; j++)
        if (sc_img[j])
            ID3D12Resource_Release(sc_img[j]);
    hr = swapchain_size(w, h, wide);
    if (removed(hr))
        lost("IDXGISwapChain3_ResizeBuffers", hr);
    /* the buffers again, made at the new size or kept at the old */
    swapchain_buffers();
    if (FAILED(hr)) {
        fprintf(stderr, "rr: d3d12: the window's buffers could not be made %d x %d (0x%08lx)\n", w, h, (unsigned long)hr);
        return 0;
    }
    sc_w = w;
    sc_h = h;
    return 1;
}

/* ---- the pass that every refresh has (rr_scan.h) ----
   The beam draws on the swap chain's queue, and the frames meanwhile on one of the usual priority. A GPU gives what is in the queue
   ahead the next of its time, in the middle of what the other sent it, however much that is (a Radeon RX 6950 XT with twice as much
   to draw as it has time for: done within 7 ms of being sent, always; at one priority, or in one queue, 40). While the beam is there
   a refresh waits behind the one on screen, so that one that comes late is still in time. */
#define SCAN_LATENCY 2
static ID3D12CommandQueue *low;
static struct {                         /* what a picture's pass reads (round it, and its halves), held for as long as it may, and its pipelines, for a plain window and one of floats */
    ID3D12Resource *tex[1 + RR_SCAN_CMDS];
    ID3D12PipelineState *pipe[2];
} scan_kept[RR_KEEPS];
static ID3D12CommandAllocator *scan_alloc[FRAMES];
static UINT64 scan_done[FRAMES], scan_at;       /* the refresh (rr_scan_shown) each was last for; the last sent */
static ID3D12GraphicsCommandList *scan_list;
static ID3D12Fence *scan_fence;
static HANDLE scan_event, scan_room_event;      /* the beam's thread's, the render thread's */
static ID3D12DescriptorHeap *scan_heap, *scan_rtvs;
static Buf scan_ubuf;
static volatile LONG scan_covered;              /* no display paces it: the window is covered, or gone */

static int scan_finished(uint64_t mark) { return ID3D12Fence_GetCompletedValue(fence) >= mark; }
static void scan_wait(void) { wait_on(scan_fence, scan_at, scan_event); }

static int scan_open(void)
{
    D3D12_COMMAND_QUEUE_DESC qd;
    D3D12_DESCRIPTOR_HEAP_DESC hd;
    int k;
    if (scan_list)
        return 1;
    memset(&qd, 0, sizeof qd);
    qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
    memset(&hd, 0, sizeof hd);
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    hd.NumDescriptors = FRAMES * RR_SCAN_CMDS * RR_TEX_SLOTS;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (!low && FAILED(ID3D12Device_CreateCommandQueue(dev, &qd, &IID_ID3D12CommandQueue, (void **)&low)))
        return 0;
    if (!scan_heap && FAILED(ID3D12Device_CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&scan_heap)))
        return 0;
    hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    hd.NumDescriptors = FRAMES;
    hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_NONE;
    if (!scan_rtvs && FAILED(ID3D12Device_CreateDescriptorHeap(dev, &hd, &IID_ID3D12DescriptorHeap, (void **)&scan_rtvs)))
        return 0;
    for (k = 0; k < FRAMES; k++)
        if (!scan_alloc[k] && FAILED(ID3D12Device_CreateCommandAllocator(dev, D3D12_COMMAND_LIST_TYPE_DIRECT, &IID_ID3D12CommandAllocator, (void **)&scan_alloc[k])))
            return 0;
    if (!scan_fence && FAILED(ID3D12Device_CreateFence(dev, 0, D3D12_FENCE_FLAG_NONE, &IID_ID3D12Fence, (void **)&scan_fence)))
        return 0;
    if ((!scan_event && !(scan_event = CreateEventA(NULL, FALSE, FALSE, NULL))) || (!scan_room_event && !(scan_room_event = CreateEventA(NULL, FALSE, FALSE, NULL))))
        return 0;
    if (!scan_ubuf.r)
        buf_make(&scan_ubuf, FRAMES * RR_SCAN_CMDS * 256, D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_STATE_GENERIC_READ);
    if (FAILED(ID3D12Device_CreateCommandList(dev, 0, D3D12_COMMAND_LIST_TYPE_DIRECT, scan_alloc[0], NULL, &IID_ID3D12GraphicsCommandList, (void **)&scan_list)))
        return 0;
    ID3D12GraphicsCommandList_Close(scan_list);
    return 1;
}

static void scan_barrier(ID3D12Resource *r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to)
{
    D3D12_RESOURCE_BARRIER b;
    memset(&b, 0, sizeof b);
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    ID3D12GraphicsCommandList_ResourceBarrier(scan_list, 1, &b);
}

/* one refresh drawn and handed on: 0 if there is nowhere to show it */
static int scan_refresh(rr_scan_picture *now, rr_scan_picture *was, float from, float till)
{
    static const rr_glow plain = { 0, 0, 1.0f, 1.0f, 0 };
    const int k = (int)(now - rr_scan.keep), before = (int)(was - rr_scan.keep);
    static UINT turn;
    int w = 0, h = 0, back, d, i, slot;
    D3D12_CPU_DESCRIPTOR_HANDLE rt, sh;
    D3D12_GPU_DESCRIPTOR_HANDLE sg;
    D3D12_VIEWPORT vp;
    D3D12_RECT sr;
    ID3D12CommandList *lists[1];
    HRESULT hr;
    host_window_pixels(&w, &h);
    if (w < 1 || h < 1 || !swapchain_fit(w, h, now->glow.wide && !sc_no_wide, scan_wait))
        return 0;
    if (!sc_wide)
        now->glow = plain;              /* the window could not be made so */
    if (sc_waitable)
        WaitForSingleObjectEx(sc_waitable, 1000, TRUE);
    back = (int)IDXGISwapChain3_GetCurrentBackBufferIndex(swapchain);
    if (!sc_img[back] || !scan_kept[k].pipe[sc_wide])
        return 0;
    slot = (int)(turn++ % FRAMES);
    wait_on(scan_fence, scan_done[slot], scan_event);
    ID3D12CommandAllocator_Reset(scan_alloc[slot]);
    ID3D12GraphicsCommandList_Reset(scan_list, scan_alloc[slot], NULL);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(scan_list, 1, &scan_heap);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(scan_list, root);
    scan_barrier(sc_img[back], D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET);
    scan_rtvs->lpVtbl->GetCPUDescriptorHandleForHeapStart(scan_rtvs, &rt);
    rt.ptr += (SIZE_T)back * rtv_step;
    ID3D12Device_CreateRenderTargetView(dev, sc_img[back], NULL, rt);
    ID3D12GraphicsCommandList_OMSetRenderTargets(scan_list, 1, &rt, FALSE, NULL);
    ID3D12GraphicsCommandList_ClearRenderTargetView(scan_list, rt, now->clear, 0, NULL);
    vp.TopLeftX = vp.TopLeftY = 0;
    vp.Width = (FLOAT)w;
    vp.Height = (FLOAT)h;
    vp.MinDepth = 0;
    vp.MaxDepth = 1;
    sr.left = sr.top = 0;
    sr.right = w;
    sr.bottom = h;
    ID3D12GraphicsCommandList_RSSetViewports(scan_list, 1, &vp);
    ID3D12GraphicsCommandList_RSSetScissorRects(scan_list, 1, &sr);
    ID3D12GraphicsCommandList_IASetPrimitiveTopology(scan_list, D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D12GraphicsCommandList_SetPipelineState(scan_list, scan_kept[k].pipe[sc_wide]);
    for (d = 0; d < now->count; d++) {
        const int at = slot * RR_SCAN_CMDS + d;
        rr_uniform u = rr_scan_uniform(now, d, w, h, 0, from, till);
        memcpy((char *)scan_ubuf.at + at * 256, &u, sizeof u);
        scan_heap->lpVtbl->GetCPUDescriptorHandleForHeapStart(scan_heap, &sh);
        scan_heap->lpVtbl->GetGPUDescriptorHandleForHeapStart(scan_heap, &sg);
        sh.ptr += (SIZE_T)(at * RR_TEX_SLOTS) * srv_step;
        sg.ptr += (UINT64)(at * RR_TEX_SLOTS) * srv_step;
        for (i = 0; i < RR_TEX_SLOTS; i++, sh.ptr += srv_step) {
            ID3D12Resource *r = i == 0 ? scan_kept[k].tex[0] : i == 9 ? scan_kept[before].tex[1 + d] : i == 10 ? scan_kept[k].tex[1 + d] : NULL;
            const Tex *none = i >= 9 || i < 3 ? &none_colour : i >= 6 ? &none_array : &none_index;
            D3D12_SHADER_RESOURCE_VIEW_DESC sv;
            memset(&sv, 0, sizeof sv);
            sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            sv.Format = r ? (i == 0 ? COLOUR : PACKED) : format_of(none->format);
            if (!r && none->array) {
                sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2DARRAY;
                sv.Texture2DArray.MipLevels = sv.Texture2DArray.ArraySize = 1;
            } else {
                sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
                sv.Texture2D.MipLevels = 1;
            }
            ID3D12Device_CreateShaderResourceView(dev, r ? r : none->r, &sv, sh);
        }
        ID3D12GraphicsCommandList_SetGraphicsRootConstantBufferView(scan_list, 0, ID3D12Resource_GetGPUVirtualAddress(scan_ubuf.r) + (UINT64)at * 256);
        ID3D12GraphicsCommandList_SetGraphicsRootShaderResourceView(scan_list, 1, ID3D12Resource_GetGPUVirtualAddress(scan_ubuf.r));     /* the frame's words: it reads none */
        ID3D12GraphicsCommandList_SetGraphicsRootDescriptorTable(scan_list, 2, sg);
        ID3D12GraphicsCommandList_DrawInstanced(scan_list, now->cmds[d].vertices, 1, 0, 0);
    }
    scan_barrier(sc_img[back], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT);
    check("ID3D12GraphicsCommandList_Close", ID3D12GraphicsCommandList_Close(scan_list));
    lists[0] = (ID3D12CommandList *)scan_list;
    ID3D12CommandQueue_ExecuteCommandLists(queue, 1, lists);
    hr = IDXGISwapChain3_Present(swapchain, 1, 0);
    if (removed(hr))
        lost("IDXGISwapChain3_Present", hr);
    scan_at = scan_done[slot] = rr_scan_shown(now, was);
    check("ID3D12CommandQueue_Signal", ID3D12CommandQueue_Signal(queue, scan_fence, scan_at));
    if (FAILED(hr) || hr == DXGI_STATUS_OCCLUDED)
        return 0;
    present_watch(now->update, now->between);
    return 1;
}

static void scan_thread(void *arg)
{
    (void)arg;
    host_thread_interactive();
    for (;;) {
        rr_scan_picture *now = NULL, *was = NULL;
        float from, till;
        const int is = rr_scan_next(scan_finished, &now, &was, &from, &till);
        if (!is)
            return;
        if (is < 0) {
            host_sleep_ms(1);                   /* the first is being drawn */
            continue;
        }
        InterlockedExchange(&scan_covered, !scan_refresh(now, was, from, till));
        if (scan_covered)
            host_sleep_ms(rr_scan_rest_ms());   /* no display paces it */
    }
}

/* the targets of a pass free to be drawn into: neither shown, nor read by a refresh the GPU is still at */
static void scan_room(int keep)
{
    const uint64_t last = rr_scan_room(keep);
    if (last)
        wait_on(scan_fence, last, scan_room_event);
}

/* the swap chain is the render thread's again, and the frames in its queue */
static void scan_stop(void)
{
    if (work == queue)
        return;
    rr_scan_stop();
    scan_wait();
    wait_gpu();
    work = queue;
    if (sc_waitable) {                  /* both have been shown: one waits again */
        UINT n;
        for (n = sc_latency; n < SCAN_LATENCY; n++)
            WaitForSingleObjectEx(sc_waitable, 100, TRUE);
        IDXGISwapChain3_SetMaximumFrameLatency(swapchain, sc_latency);
    }
}

/* a pass is to be run at every refresh: its frames in the queue behind. 0: it cannot be */
static int scan_start(void)
{
    if (work == low && low)
        return 1;
    if (!scan_open())
        return 0;
    wait_gpu();
    work = low;
    if (sc_latency < SCAN_LATENCY)
        IDXGISwapChain3_SetMaximumFrameLatency(swapchain, SCAN_LATENCY);
    return 1;
}

static void scan_hold(ID3D12Resource **at, ID3D12Resource *r)
{
    if (r)
        ID3D12Resource_AddRef(r);
    if (*at)
        ID3D12Resource_Release(*at);
    *at = r;
}

/* a picture's pass for the beam's thread, its drawing in the frame just sent */
static void scan_give(const rr_frame *f, const rr_pass *ps, float aspect, rr_glow glow)
{
    const rr_cmd *c = &f->cmds[ps->first];
    size_t i;
    scan_hold(&scan_kept[ps->keep].tex[0], c->tex[0] ? slot_tex(c->tex[0], 0)->r : NULL);
    for (i = 0; i < ps->count; i++)
        scan_hold(&scan_kept[ps->keep].tex[1 + i], slot_tex(c[i].tex[10], 10)->r);
    scan_kept[ps->keep].pipe[0] = pipe_of(c, KIND_COLOUR, 1, 0);
    scan_kept[ps->keep].pipe[1] = pipe_of(c, KIND_LIGHT, 1, 0);
    rr_scan_give(f, ps, aspect, glow, fence_at, scan_thread);
}

int rr_draw(rr_frame *f)
{
    size_t i, p;
    uint64_t from;
    const rr_pass *beam = swapchain && !f->try_w ? rr_scan_pass(f) : NULL;
    const int shown = swapchain && !f->try_w;       /* for the window; else with none, or only tried */
    int ow = f->width, oh = f->height, paced = 0, back = 0, show = 0, others, sink, window;
    float aspect = f->aspect;
    ID3D12CommandList *lists[1];
    rr_glow glow = rr_glow_of(f, shown, 1), plain = glow;

    if (beam) {
        int ww = 0, wh = 0;
        host_window_pixels(&ww, &wh);
        if (ww < 1 || wh < 1 || !scan_start())
            beam = NULL;                /* minimised */
    }
    if (beam)
        scan_room(beam->keep);
    else
        scan_stop();
    /* the next slot, free once the frame that had it (two before) has finished: what it let go released then */
    S = &slots[(S - slots + 1) % INFLIGHT];
    wait_until(S->done_at);
    slot_gone(S);
    frame_no++;
    for (i = 0; i < f->nshaders; i++) {
        /* kept, for its pipelines to be made as they are needed; let go at the end */
        uint32_t id = f->shaders[i].id;
        if (id && id < MAX_SHADERS) {
            free(game_ps[id].code);
            game_ps[id].code = (void *)f->shaders[i].code;
            game_ps[id].size = f->shaders[i].size;
        } else {
            fprintf(stderr, "rr: d3d12: shader %u past the most\n", id);
            free((void *)f->shaders[i].code);
        }
        f->shaders[i].code = NULL;
    }
    f->nshaders = 0;
    if (shown) {
        int ww = 0, wh = 0;
        host_window_pixels(&ww, &wh);
        if (ww >= 1 && wh >= 1) {
            ow = ww;
            oh = wh;
            if (sc_no_wide)
                glow.wide = 0;
            if (!beam) {                /* else the window is its thread's */
                show = swapchain_fit(ww, wh, glow.wide, wait_gpu);
                if (sc_waitable)
                    WaitForSingleObjectEx(sc_waitable, 1000, TRUE);     /* until the swap chain can take the picture */
                back = (int)IDXGISwapChain3_GetCurrentBackBufferIndex(swapchain);
                if (!sc_img[back])
                    show = 0;
            }
        } else if (last_w) {
            /* minimised: drawn as before, not shown */
            ow = last_w;
            oh = last_h;
        }
    } else {
        rr_unshown(f, &ow, &oh, &aspect);
    }
    if (ow < 1 || oh < 1)
        ow = oh = 1;

    if (shown) {
        const rr_glow none = { 0, 0, 1.0f, 1.0f, 0 };
        plain = none;                       /* read, the picture is what a plain window has */
        if (beam ? !glow.wide : !sc_wide)
            glow = none;
    }
    win_wide = beam ? glow.wide : shown && sc_wide;

    /* everything this frame makes, made before anything reads a size */
    show = show && has_window(f);           /* a frame with no window pass shows nothing */
    /* with no window at all and RR_DRAW, or in a frame that is tried, the window's pass runs into a texture kept for it, never read or
       shown */
    sink = ((draw_all && !swapchain) || f->try_w) && has_window(f);
    if (sink && (!draw_tex.r || draw_tex.w != ow || draw_tex.h != oh))
        tex_make(&draw_tex, COLOUR, ow, oh, 1, D3D12_RESOURCE_FLAG_NONE, SHADER_READ);
    else if (!sink && draw_tex.r)
        tex_free(&draw_tex);
    window = show || sink;
    others = window || beam || has_picture(f);      /* an interlaced picture builds up: its passes but the window's always run */
    rr_lights_fit(f, aspect, ow, oh);
    targets_fit(f, ow, oh, window, others, 0);
    make_textures(f);

    /* the words and the uniforms, each block given its target's size and samples */
    buf_fit(&S->dbuf, (f->data_words + 1) * 4);
    memcpy(S->dbuf.at, f->data, f->data_words * 4);
    /* past the frame's blocks, one for each level the mips make */
    mip_blocks = mip_at = 0;
    for (p = 0; p < f->npasses; p++) {
        const rr_pass *ps = &f->passes[p];
        Tex *to;
        int kind, tw, th;
        if (ps->target == RR_TARGET_TEXTURE && ps->mips && pass_target(ps, ow, oh, 0, &kind, &tw, &th, &to) && to->levels > 1)
            mip_blocks += (size_t)(to->levels - 1);
    }
    buf_fit(&S->ubuf, (f->nuniforms + mip_blocks + 1) * 256);
    for (p = 0; p < f->npasses; p++) {
        const rr_pass *ps = &f->passes[p];
        Tex *to;
        int kind, tw, th, samples = pass_n(ps);
        pass_target(ps, ow, oh, 1, &kind, &tw, &th, &to);
        for (i = ps->first; i < ps->first + ps->count; i++) {
            rr_uniform u = f->uniforms[f->cmds[i].uniform];
            u.f[0][0] = (float)tw;
            u.f[0][1] = (float)th;
            u.f[0][2] = (float)samples;
            u.f[0][3] = rr_twice(ps, &f->cmds[i]) ? 16.0f : 0.0f;   /* the orientation code (rr.h): clip y up, not turned */
            rr_place(&u, &f->cmds[i], aspect, ow, oh, 0, ps->when == RR_READ ? plain : glow);
            if (swapchain)
                rr_scan_still(&u, ps);
            memcpy((char *)S->ubuf.at + (size_t)f->cmds[i].uniform * 256, &u, sizeof u);
        }
    }
    /* a table for each different set of textures, and for each level made */
    tables_prepare(f, ow, oh, window);

    ID3D12CommandAllocator_Reset(S->alloc);
    ID3D12GraphicsCommandList_Reset(list, S->alloc, NULL);
    ID3D12GraphicsCommandList_SetDescriptorHeaps(list, 1, &S->heap);
    ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, root);
    ID3D12GraphicsCommandList_SetGraphicsRootShaderResourceView(list, 1, ID3D12Resource_GetGPUVirtualAddress(S->dbuf.r));
    record_texops(f);
    record_passes(f, ow, oh, aspect, window, others, 0, show ? sc_img[back] : sink ? draw_tex.r : NULL, show ? &sc_state[back] : sink ? &draw_tex.state : NULL,
                  show ? D3D12_RESOURCE_STATE_PRESENT : SHADER_READ);
    check("ID3D12GraphicsCommandList_Close", ID3D12GraphicsCommandList_Close(list));
    lists[0] = (ID3D12CommandList *)list;
    from = host_ticks_ns();
    ID3D12CommandQueue_ExecuteCommandLists(work, 1, lists);
    if (show) {
        HRESULT hr = IDXGISwapChain3_Present(swapchain, 1, 0);
        if (removed(hr))
            lost("IDXGISwapChain3_Present", hr);
        if (FAILED(hr))
            fprintf(stderr, "rr: d3d12: the picture could not be shown (0x%08lx)\n", (unsigned long)hr);
        else {
            paced = hr != DXGI_STATUS_OCCLUDED;     /* a covered window paces nothing: the loop asks once an update */
            present_watch(f->update, f->between);
        }
    }
    check("ID3D12CommandQueue_Signal", ID3D12CommandQueue_Signal(work, fence, ++fence_at));
    S->done_at = fence_at;
    if (f->try_w) {
        wait_gpu();
        f->try_ms = (double)(host_ticks_ns() - from) / 1e6;     /* the frame before it was waited for as well */
    }
    if (beam)
        scan_give(f, beam, aspect, glow);
    ever = 1;
    last_w = ow;
    last_h = oh;
    last_aspect = aspect;
    last_frame = f;
    if (beam)
        paced = rr_scan_wait(beam->refreshes) * !InterlockedCompareExchange(&scan_covered, 0, 0);
    return paced;
}

int rr_read(uint32_t *argb, int *w, int *h)
{
    *w = last_w;
    *h = last_h;
    if (!ever || !last_frame || !has_window(last_frame))
        return 0;
    if (argb) {
        D3D12_TEXTURE_COPY_LOCATION to, from;
        ID3D12CommandList *lists[1];
        UINT pitch = ((UINT)last_w * 4 + 255) / 256 * 256;
        UINT64 need = (UINT64)pitch * (UINT64)last_h;
        Tex img;
        int y, pic = has_picture(last_frame);
        wait_gpu();                     /* every frame finished: the last frame's slot (S) is this read's */
        if (readback.size < need) {
            buf_free(&readback);
            buf_make(&readback, need, D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_STATE_COPY_DEST);
        }
        /* the last frame's passes again (its buffers are as it left them), the window's into a texture
           of the window's size; of an interlaced picture only the window's, the picture being that frame's */
        win_wide = 0;
        targets_fit(last_frame, last_w, last_h, 1, !pic, 1);
        memset(&img, 0, sizeof img);
        tex_make(&img, COLOUR, last_w, last_h, 1, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_SOURCE);
        mip_blocks = mip_at = 0;
        tables_prepare(last_frame, last_w, last_h, 1);
        ID3D12CommandAllocator_Reset(S->alloc);
        ID3D12GraphicsCommandList_Reset(list, S->alloc, NULL);
        ID3D12GraphicsCommandList_SetDescriptorHeaps(list, 1, &S->heap);
        ID3D12GraphicsCommandList_SetGraphicsRootSignature(list, root);
        ID3D12GraphicsCommandList_SetGraphicsRootShaderResourceView(list, 1, ID3D12Resource_GetGPUVirtualAddress(S->dbuf.r));
        record_passes(last_frame, last_w, last_h, last_aspect, 1, !pic, 1, img.r, &img.state, D3D12_RESOURCE_STATE_COPY_SOURCE);
        memset(&to, 0, sizeof to);
        memset(&from, 0, sizeof from);
        to.pResource = readback.r;
        to.Type = D3D12_TEXTURE_COPY_TYPE_PLACED_FOOTPRINT;
        to.PlacedFootprint.Footprint.Format = COLOUR;
        to.PlacedFootprint.Footprint.Width = (UINT)last_w;
        to.PlacedFootprint.Footprint.Height = (UINT)last_h;
        to.PlacedFootprint.Footprint.Depth = 1;
        to.PlacedFootprint.Footprint.RowPitch = pitch;
        from.pResource = img.r;
        from.Type = D3D12_TEXTURE_COPY_TYPE_SUBRESOURCE_INDEX;
        ID3D12GraphicsCommandList_CopyTextureRegion(list, &to, 0, 0, 0, &from, NULL);
        check("ID3D12GraphicsCommandList_Close", ID3D12GraphicsCommandList_Close(list));
        lists[0] = (ID3D12CommandList *)list;
        ID3D12CommandQueue_ExecuteCommandLists(work, 1, lists);
        check("ID3D12CommandQueue_Signal", ID3D12CommandQueue_Signal(work, fence, ++fence_at));
        S->done_at = fence_at;
        tex_free(&img);
        wait_gpu();
        /* BGRA bytes are 0xAARRGGBB words */
        for (y = 0; y < last_h; y++)
            memcpy(argb + (size_t)y * last_w, (const char *)readback.at + (size_t)y * pitch, (size_t)last_w * 4);
    }
    return 1;
}

void rr_close(void)
{
    size_t i;
    int k;
    rr_scan_close();
    if (queue && fence && SUCCEEDED(ID3D12Device_GetDeviceRemovedReason(dev))) {
        if (scan_fence)
            scan_wait();
        /* the GPU's work finished first; a device already lost has none to wait for */
        check("ID3D12CommandQueue_Signal", ID3D12CommandQueue_Signal(work, fence, ++fence_at));
        wait_gpu();
    }
    for (k = 0; k < RR_KEEPS; k++)
        for (i = 0; i < 1 + RR_SCAN_CMDS; i++)
            scan_hold(&scan_kept[k].tex[i], NULL);
    memset(scan_kept, 0, sizeof scan_kept);
    for (k = 0; k < FRAMES; k++) {
        if (scan_alloc[k])
            ID3D12CommandAllocator_Release(scan_alloc[k]);
        scan_alloc[k] = NULL;
        scan_done[k] = 0;
    }
    buf_free(&scan_ubuf);
    if (scan_list)
        ID3D12GraphicsCommandList_Release(scan_list);
    if (scan_fence)
        ID3D12Fence_Release(scan_fence);
    if (scan_event)
        CloseHandle(scan_event);
    if (scan_room_event)
        CloseHandle(scan_room_event);
    if (scan_heap)
        ID3D12DescriptorHeap_Release(scan_heap);
    if (scan_rtvs)
        ID3D12DescriptorHeap_Release(scan_rtvs);
    if (low)
        ID3D12CommandQueue_Release(low);
    scan_list = NULL;
    scan_fence = NULL;
    scan_event = scan_room_event = NULL;
    scan_heap = scan_rtvs = NULL;
    low = work = NULL;
    scan_at = 0;
    for (i = 0; i < cap_pipes; i++)
        if (pipes[i].used && pipes[i].p)
            ID3D12PipelineState_Release(pipes[i].p);
    free(pipes);
    pipes = NULL;
    cap_pipes = npipes = 0;
    free(tables);
    tables = NULL;
    cap_table_slots = 0;
    for (k = 0; k < MAX_TEXTURES; k++)
        tex_free(&tex[k]);
    for (k = 0; k < SCREENS; k++)
        screen_free(k);
    for (k = 0; k < RR_LIGHTS; k++)
        tex_free(&light[k]);
    tex_free(&picture);
    tex_free(&draw_tex);
    tex_free(&none_colour);
    tex_free(&none_index);
    tex_free(&none_array);
    for (k = 0; k < MAX_SHADERS; k++) {
        free(game_ps[k].code);
        game_ps[k].code = NULL;
    }
    for (k = 0; k < INFLIGHT; k++) {
        Slot *sl = &slots[k];
        slot_gone(sl);
        free(sl->gone);
        buf_free(&sl->ubuf);
        buf_free(&sl->dbuf);
        buf_free(&sl->staging);
        if (sl->heap)
            ID3D12DescriptorHeap_Release(sl->heap);
        if (sl->alloc)
            ID3D12CommandAllocator_Release(sl->alloc);
    }
    memset(slots, 0, sizeof slots);
    S = &slots[0];
    buf_free(&readback);
    for (k = 0; k < FRAMES; k++)
        if (sc_img[k]) {
            ID3D12Resource_Release(sc_img[k]);
            sc_img[k] = NULL;
        }
    if (sc_waitable)
        CloseHandle(sc_waitable);
    sc_waitable = NULL;
    if (swapchain)
        IDXGISwapChain3_Release(swapchain);
    swapchain = NULL;
    if (rtv_heap)
        ID3D12DescriptorHeap_Release(rtv_heap);
    if (dsv_heap)
        ID3D12DescriptorHeap_Release(dsv_heap);
    if (root)
        ID3D12RootSignature_Release(root);
    if (list)
        ID3D12GraphicsCommandList_Release(list);
    if (fence)
        ID3D12Fence_Release(fence);
    if (fence_event)
        CloseHandle(fence_event);
    if (queue)
        ID3D12CommandQueue_Release(queue);
    if (dev)
        ID3D12Device_Release(dev);
    if (factory)
        IDXGIFactory4_Release(factory);
    rtv_heap = dsv_heap = NULL;
    root = NULL;
    list = NULL;
    fence = NULL;
    fence_event = NULL;
    queue = NULL;
    dev = NULL;
    factory = NULL;
    /* everything as before the first rr_open, so another opens soundly */
    memset(tex, 0, sizeof tex);
    memset(screen_ms, 0, sizeof screen_ms);
    memset(screen_ds, 0, sizeof screen_ds);
    memset(screen_res, 0, sizeof screen_res);
    memset(&picture, 0, sizeof picture);
    memset(&none_colour, 0, sizeof none_colour);
    memset(&none_index, 0, sizeof none_index);
    memset(&none_array, 0, sizeof none_array);
    memset(screen_used, 0, sizeof screen_used);
    memset(light, 0, sizeof light);
    memset(light_used, 0, sizeof light_used);
    memset(screen_w, 0, sizeof screen_w);
    memset(screen_h, 0, sizeof screen_h);
    memset(screen_samp, 0, sizeof screen_samp);
    pass_samples = samples_have = draw_all = 0;
    memset(&draw_tex, 0, sizeof draw_tex);
    memset(sc_img, 0, sizeof sc_img);
    sc_w = sc_h = 0;
    sc_wide = sc_no_wide = win_wide = screen_wide = 0;
    last_w = last_h = ever = 0;
    picture_used = 0;
    last_frame = NULL;
    last_aspect = 0;
    mip_blocks = mip_at = 0;
    fence_at = 0;
    frame_no = 0;
    ntables = 0;
    ndistinct = 0;
    tables_gen = 0;
    peak_tables = prev_tables = 0;
    peak_distinct = prev_distinct = 0;
    peak_frame = 0;
    failed_need = 0;
}
