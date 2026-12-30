/*
 * rr_d3d11.c: the renderer (rr.h) on Direct3D 11 (Windows), for a GPU or a
 * system with no Direct3D 12: built in beside it (rr_pick.c), it opens where
 * Direct3D 12 cannot. It needs a device of feature level 11_0 (shader model
 * 5.0). The frame's textures are default-usage textures, made with every texel
 * 0 and written with UpdateSubresource; its words are a raw buffer (binding 1),
 * each draw's uniforms a 256-byte window of one constant buffer (or, where the
 * device cannot bind a window of one, a block of its own written for each
 * draw), and its textures are bound to bindings 2-12 a draw. The multisampled
 * targets are resolved with ResolveSubresource; the window's straight into the
 * swap chain's back buffer. A draw's states are made when first used and kept
 * (a failure too), found by hashing, as Direct3D 12's pipelines are.
 *
 * The programs are HLSL for shader model 5.0 (rr_hlsl.h, from shaders/build.sh:
 * dxc makes no DXBC), compiled when the renderer opens with D3DCompile from
 * d3dcompiler_47.dll, a part of Windows, and a game's shaders (NAME.hlsl50,
 * tools/nshvc-shaders) as they arrive. What is compiled is kept in
 * %LOCALAPPDATA%\nativeshvc\d3d11, by its source's hash: a later run compiles
 * nothing. A frame read back (rr_read) is run again, as Direct3D 12's is: the
 * backend keeps a reference to the last frame it ran, and its passes but the
 * textures' are run again, the window's into a texture.
 */
#define COBJMACROS
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <initguid.h>
#include <d3d11_1.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef RR_PICK
#define RR_PICK_AS d3d11
#include "rr_pick.h"
#endif
#include "rr.h"
#include "rr_window.h"
#include "rr_scan.h"
#include "rr_hlsl.h"
#include "host.h"

typedef struct { const char *vs; size_t vs_size; const char *fs; size_t fs_size; } Program;
static const Program programs[RR_PROGRAMS] = { RR_PROGRAM_TABLE };

#define FRAMES 3                        /* the swap chain's buffers */
#define MAX_TEXTURES 16384
#define MAX_SHADERS 256
#define SCREENS (4 + RR_SIDES)          /* the screens by index: 0 the frame, 1 and 2 the extra targets, 3 the window's, 4 and on the side targets */
#define UNUSED_FRAMES 120               /* a target unused this many frames is let go */
#define SLOTS RR_TEX_SLOTS              /* bindings 2 to 12 */
#define COLOUR DXGI_FORMAT_B8G8R8A8_UNORM
#define LIGHT DXGI_FORMAT_R16G16B16A16_FLOAT    /* a light target's */
#define PACKED DXGI_FORMAT_R10G10B10A2_UNORM    /* or packed (rr_light_packs) */
#define DEPTH DXGI_FORMAT_D32_FLOAT_S8X24_UINT   /* the screens' depth: float, with its stencil (rr_depth_float; 6.21, 24 bits before) */
#define DEPTH_OWN DXGI_FORMAT_D32_FLOAT   /* a side target with a depth of its own (rr_pass.depth_own): float, no stencil */
#define SC_LATENCY 1                    /* pictures queued to be shown at most (DXGI's own is 3): a refresh or two sooner */

/* what a pass draws into: the multisampled screens (the window's too) with depth
   and stencil, an 8-bit or 32-bit integer texture, or a colour texture or the picture */
enum { KIND_SCREEN, KIND_INDEX, KIND_INDEX32, KIND_COLOUR, KIND_LIGHT, KINDS };   /* KIND_LIGHT: a light target */

/* a texture: its view of every level and layer; of each level alone, layer by layer, made when a pass makes the levels
   (lsrv); its render-target views, layer by layer, each layer's levels together (a target's); a depth's view. fresh:
   each layer not drawn into yet */
typedef struct {
    ID3D11Texture2D *r;
    ID3D11ShaderResourceView *srv;
    ID3D11ShaderResourceView **lsrv;
    ID3D11RenderTargetView **rtv;
    ID3D11DepthStencilView *dsv;
    uint8_t *fresh;
    int w, h, format, rtvs, levels, layers, array, target, samples;
    uint64_t made_frame;        /* the frame it was last made in, and that frame's op that made it */
    size_t made_at;
} Tex;

typedef struct { void *code; size_t size; } Code;

static ID3D11Device *dev;
static ID3D11DeviceContext *ctx;
static ID3D11DeviceContext1 *ctx1;      /* Direct3D 11.1's, for a window of the uniforms' buffer (offsets) */
static D3D_FEATURE_LEVEL level;
static IDXGIFactory2 *factory;
static IDXGISwapChain1 *swapchain;
static ID3D11Texture2D *sc_img;         /* the back buffer: with a flip model, buffer 0 is always the one drawn */
static HANDLE sc_waitable;              /* the swap chain's frame latency object: set when it can take a picture */
static UINT sc_flags;
static int sc_w, sc_h;
static int sc_wide, sc_no_wide;         /* the swap chain's buffers are of floats, in scRGB; it cannot have them so */

/* NSHVC_DEV_PRESENT_LOG=FILE, the developer's: a line a picture shown, as Direct3D 12's renderer writes it */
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
    IDXGISwapChain1_GetLastPresentCount(swapchain, &id);
    present_ring[id % PRESENT_RING].id = id;
    present_ring[id % PRESENT_RING].update = (unsigned long long)update;
    present_ring[id % PRESENT_RING].between = between;
    present_ring[id % PRESENT_RING].handed = qpc_ns(now);
    if (SUCCEEDED(IDXGISwapChain1_GetFrameStatistics(swapchain, &st)) && st.PresentCount != present_logged) {
        UINT k = st.PresentCount % PRESENT_RING;

        present_logged = st.PresentCount;
        if (present_ring[k].id == st.PresentCount) {
            fprintf(present_log, "%llu %.4f %llu %llu\n", present_ring[k].update, (double)present_ring[k].between,
                    (unsigned long long)present_ring[k].handed, (unsigned long long)qpc_ns(st.SyncQPCTime));
            fflush(present_log);
        }
    }
}

static ID3D11VertexShader *prog_vs[RR_PROGRAMS];
static ID3D11PixelShader *prog_ps[RR_PROGRAMS];
static ID3D11PixelShader *game_ps[MAX_SHADERS];
static ID3D11SamplerState *samplers[SLOTS];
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
static size_t mip_at;                   /* the next of this frame's blocks for the levels its mips make */
static int last_w, last_h, ever;
#define INFLIGHT 2                      /* frames in flight with no window to pace them (6.23; one before) */
static ID3D11Query *done[INFLIGHT];     /* each set when the work of the frame that last ended it is finished */
static int done_ended[INFLIGHT];        /* ended since the renderer opened, so a wait for it ends */
static unsigned done_at;                /* the next frame's */

/* the words (binding 1): a raw buffer, written each frame (dynamic where the device allows it, else updated) */
static ID3D11Buffer *dbuf;
static ID3D11ShaderResourceView *dbuf_srv;
static size_t dbuf_size;
static int dbuf_dynamic;
/* the uniforms: each draw's block, here first (ublocks); then, with offsets, all in one constant buffer a draw binds
   a 256-byte window of, else copied into a block of their own (ucb) for each draw */
static uint8_t *ublocks;
static size_t ublocks_cap, ubuf_size;
static ID3D11Buffer *ubuf, *ucb;
static int offsets;
/* zeros, for a texture's first texels */
static void *zeros;
static size_t zeros_size;

/* the GPU lost (removed or reset): said so by name, with Windows' reason for
   it, and the end, as the other renderers do; never a hang */
static void lost(const char *what, HRESULT hr)
{
    HRESULT why = dev ? ID3D11Device_GetDeviceRemovedReason(dev) : S_OK;
    fprintf(stderr, "rr: d3d11: %s failed (0x%08lx; the device's removal reason 0x%08lx)\n", what, (unsigned long)hr, (unsigned long)why);
    exit(70);
}

static int removed(HRESULT hr) { return hr == DXGI_ERROR_DEVICE_REMOVED || hr == DXGI_ERROR_DEVICE_RESET; }

static uint64_t mix64(uint64_t x)
{
    x ^= x >> 33;
    x *= 0xff51afd7ed558ccdull;
    x ^= x >> 33;
    x *= 0xc4ceb9fe1a85ec53ull;
    x ^= x >> 33;
    return x;
}

/* with no window to pace it, the work of the frame two before finished first, two frames in flight as Direct3D 12's
   renderer has (6.23): a device removed, or nothing finished in 10 seconds, said so, and the end */
static void wait_gpu(ID3D11Query *q)
{
    uint64_t until = host_ticks_ns() + 10000000000ull;
    HRESULT hr;
    while ((hr = ID3D11DeviceContext_GetData(ctx, (ID3D11Asynchronous *)q, NULL, 0, 0)) == S_FALSE) {
        if (host_ticks_ns() > until)
            lost("the GPU's work (none finished in 10 seconds)", ID3D11Device_GetDeviceRemovedReason(dev));
        SwitchToThread();
    }
    if (FAILED(hr) || FAILED(ID3D11Device_GetDeviceRemovedReason(dev)))
        lost("the GPU's work", ID3D11Device_GetDeviceRemovedReason(dev));
}

/* ---- the shaders: compiled with D3DCompile, kept on disk by their source's hash ---- */
static HMODULE compiler_dll;
static pD3DCompile compile_fn;
static char cache_dir[MAX_PATH];
#define CACHE_STAMP "nativeshvc d3d11 1"   /* in every hash, with the flags: a change to what is kept, or how it is compiled, makes them anew */
#define COMPILE_FLAGS D3DCOMPILE_OPTIMIZATION_LEVEL3

/* two hashes of a source, its profile and the stamp: the file's name, and a check in the file */
static void source_hash(const char *src, size_t n, const char *profile, uint64_t *h1, uint64_t *h2)
{
    uint64_t a = 0xcbf29ce484222325ull, b = 0x84222325cbf29ce4ull;
    size_t i;
    const char *parts[2] = { profile, CACHE_STAMP };
    int k;
    for (i = 0; i < n; i++) {
        a = (a ^ (uint8_t)src[i]) * 0x100000001b3ull;
        b = mix64(b ^ (uint8_t)src[i] ^ (uint64_t)i << 8);
    }
    for (k = 0; k < 2; k++)
        for (i = 0; parts[k][i]; i++) {
            a = (a ^ (uint8_t)parts[k][i]) * 0x100000001b3ull;
            b = mix64(b ^ (uint8_t)parts[k][i]);
        }
    *h1 = mix64(a ^ (uint64_t)n ^ (uint64_t)COMPILE_FLAGS << 40);
    *h2 = mix64(b ^ (uint64_t)n << 1 ^ (uint64_t)COMPILE_FLAGS);
}

/* the folder kept in: %LOCALAPPDATA%\nativeshvc\d3d11, made; none (nothing kept) where it cannot be */
static void cache_open(void)
{
    const char *base = getenv("LOCALAPPDATA");
    char p[MAX_PATH];
    cache_dir[0] = 0;
    if (!base || !*base || strlen(base) + 32 > MAX_PATH)
        return;
    snprintf(p, sizeof p, "%s\\nativeshvc", base);
    CreateDirectoryA(p, NULL);
    snprintf(p, sizeof p, "%s\\nativeshvc\\d3d11", base);
    CreateDirectoryA(p, NULL);
    {
        DWORD a = GetFileAttributesA(p);
        if (a != INVALID_FILE_ATTRIBUTES && (a & FILE_ATTRIBUTE_DIRECTORY))
            snprintf(cache_dir, sizeof cache_dir, "%s", p);
    }
}

/* a file kept: 8 bytes of the check, then the compiled shader */
static int cache_read(uint64_t h1, uint64_t h2, Code *out)
{
    char p[MAX_PATH + 32];
    FILE *f;
    long n;
    uint64_t check = 0;
    if (!cache_dir[0])
        return 0;
    snprintf(p, sizeof p, "%s\\%016llx.dxbc", cache_dir, (unsigned long long)h1);
    if (!(f = fopen(p, "rb")))
        return 0;
    if (fseek(f, 0, SEEK_END) || (n = ftell(f)) <= 8 || fseek(f, 0, SEEK_SET) || fread(&check, 8, 1, f) != 1 || check != h2) {
        fclose(f);
        return 0;
    }
    out->size = (size_t)n - 8;
    if (!(out->code = malloc(out->size)))
        exit(70);
    if (fread(out->code, 1, out->size, f) != out->size) {
        free(out->code);
        out->code = NULL;
        fclose(f);
        return 0;
    }
    fclose(f);
    return 1;
}

/* written beside its name and then put in its place, so a run that ends half way leaves no half a file */
static void cache_write(uint64_t h1, uint64_t h2, const void *code, size_t size)
{
    char p[MAX_PATH + 32], t[MAX_PATH + 48];
    FILE *f;
    int ok;
    if (!cache_dir[0])
        return;
    snprintf(p, sizeof p, "%s\\%016llx.dxbc", cache_dir, (unsigned long long)h1);
    snprintf(t, sizeof t, "%s.%lu.new", p, (unsigned long)GetCurrentThreadId());
    if (!(f = fopen(t, "wb")))
        return;
    ok = fwrite(&h2, 8, 1, f) == 1 && fwrite(code, 1, size, f) == size;
    ok = !fclose(f) && ok;
    if (!ok || !MoveFileExA(t, p, MOVEFILE_REPLACE_EXISTING))
        DeleteFileA(t);
}

/* a source compiled (or found kept): 0 when it cannot be, said with the compiler's errors */
static int compile(const char *src, size_t n, const char *profile, const char *what, Code *out)
{
    uint64_t h1, h2;
    ID3DBlob *blob = NULL, *err = NULL;
    HRESULT hr;
    out->code = NULL;
    out->size = 0;
    source_hash(src, n, profile, &h1, &h2);
    if (cache_read(h1, h2, out))
        return 1;
    if (!compile_fn) {
        fprintf(stderr, "rr: d3d11: %s: not compiled before, and no d3dcompiler_47.dll to compile it\n", what);
        return 0;
    }
    hr = compile_fn(src, n, what, NULL, NULL, "main", profile, COMPILE_FLAGS, 0, &blob, &err);
    if (FAILED(hr) || !blob) {
        fprintf(stderr, "rr: d3d11: %s could not be compiled (0x%08lx)%s%.*s\n", what, (unsigned long)hr, err ? ":\n" : "",
                err ? (int)ID3D10Blob_GetBufferSize(err) : 0, err ? (const char *)ID3D10Blob_GetBufferPointer(err) : "");
        if (err)
            ID3D10Blob_Release(err);
        if (blob)
            ID3D10Blob_Release(blob);
        return 0;
    }
    if (err)
        ID3D10Blob_Release(err);
    out->size = ID3D10Blob_GetBufferSize(blob);
    if (!(out->code = malloc(out->size)))
        exit(70);
    memcpy(out->code, ID3D10Blob_GetBufferPointer(blob), out->size);
    ID3D10Blob_Release(blob);
    cache_write(h1, h2, out->code, out->size);
    return 1;
}

/* the engine's programs, compiled on as many threads as the computer has cores (at most 8): the first run's wait */
typedef struct { const char *src; size_t n; const char *profile; char what[32]; Code out; int ok; } Job;
static Job jobs[RR_PROGRAMS * 2];
static volatile LONG job_next;

static DWORD WINAPI compile_worker(LPVOID arg)
{
    LONG k;
    (void)arg;
    while ((k = InterlockedIncrement(&job_next) - 1) < RR_PROGRAMS * 2)
        jobs[k].ok = compile(jobs[k].src, jobs[k].n, jobs[k].profile, jobs[k].what, &jobs[k].out);
    return 0;
}

/* 0 when no program could be made: none compiled, none kept */
static int programs_make(void)
{
    HANDLE th[8];
    int k, nth, made = 0;
    compiler_dll = LoadLibraryA("d3dcompiler_47.dll");
    compile_fn = compiler_dll ? (pD3DCompile)(void (*)(void))GetProcAddress(compiler_dll, "D3DCompile") : NULL;
    cache_open();
    for (k = 0; k < RR_PROGRAMS * 2; k++) {
        const Program *p = &programs[k / 2];
        jobs[k].src = k & 1 ? p->fs : p->vs;
        jobs[k].n = (k & 1 ? p->fs_size : p->vs_size) - 1;     /* without the 0 that ends it */
        jobs[k].profile = k & 1 ? "ps_5_0" : "vs_5_0";
        snprintf(jobs[k].what, sizeof jobs[k].what, "program %d's %s stage", k / 2, k & 1 ? "fragment" : "vertex");
        jobs[k].ok = 0;
    }
    job_next = 0;
    nth = (int)host_cores();
    nth = nth < 1 ? 1 : nth > 8 ? 8 : nth;
    for (k = 0; k < nth; k++)
        if (!(th[k] = CreateThread(NULL, 0, compile_worker, NULL, 0, NULL)))
            break;
    nth = k;
    if (!nth)
        compile_worker(NULL);
    WaitForMultipleObjects((DWORD)nth, th, TRUE, INFINITE);
    for (k = 0; k < nth; k++)
        CloseHandle(th[k]);
    for (k = 0; k < RR_PROGRAMS; k++) {
        Job *v = &jobs[k * 2], *f = &jobs[k * 2 + 1];
        if (v->ok && f->ok && SUCCEEDED(ID3D11Device_CreateVertexShader(dev, v->out.code, v->out.size, NULL, &prog_vs[k])) &&
            SUCCEEDED(ID3D11Device_CreatePixelShader(dev, f->out.code, f->out.size, NULL, &prog_ps[k])))
            made++;
        else {
            if (v->ok && f->ok)
                fprintf(stderr, "rr: d3d11: program %d could not be made: its draws are left out\n", k);
            if (prog_vs[k])
                ID3D11VertexShader_Release(prog_vs[k]);
            prog_vs[k] = NULL;
        }
        free(v->out.code);
        free(f->out.code);
        v->out.code = f->out.code = NULL;
    }
    return made > 0;
}

/* ---- buffers and textures ---- */
static void zeros_fit(size_t n)
{
    if (zeros_size >= n)
        return;
    free(zeros);
    if (!(zeros = calloc(1, n)))
        exit(70);
    zeros_size = n;
}

/* a texture let go, and its views */
static void tex_free(Tex *t)
{
    int k;
    if (t->srv)
        ID3D11ShaderResourceView_Release(t->srv);
    if (t->lsrv) {
        for (k = 0; k < t->levels * t->layers; k++)
            if (t->lsrv[k])
                ID3D11ShaderResourceView_Release(t->lsrv[k]);
        free(t->lsrv);
    }
    if (t->rtv) {
        for (k = 0; k < t->rtvs; k++)
            if (t->rtv[k])
                ID3D11RenderTargetView_Release(t->rtv[k]);
        free(t->rtv);
    }
    if (t->dsv)
        ID3D11DepthStencilView_Release(t->dsv);
    if (t->r)
        ID3D11Texture2D_Release(t->r);
    t->r = NULL;
    t->srv = NULL;
    t->lsrv = NULL;
    t->rtv = NULL;
    t->dsv = NULL;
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

/* of the formats a texture that starts with every texel 0 has: COLOUR, LIGHT, R8_UINT and R32_UINT */
static int bytes_of_dxgi(DXGI_FORMAT f) { return f == DXGI_FORMAT_R8_UINT ? 1 : f == LIGHT ? 8 : 4; }

/* a texture of `levels` levels and `layers` layers. bind: D3D11_BIND_*: one that is read is given a view of every level
   and layer; a render target a view of each layer's each level; a depth one view. One that is not multisampled nor a
   depth starts with every texel 0 (rr.h): Direct3D 11 leaves a texture made without its texels undefined */
static void tex_make_layers(Tex *t, DXGI_FORMAT f, int w, int h, int samples, int levels, int layers, int array, UINT bind)
{
    D3D11_TEXTURE2D_DESC d;
    D3D11_SUBRESOURCE_DATA *init = NULL;
    int k;
    tex_free(t);
    memset(&d, 0, sizeof d);
    d.Width = (UINT)w;
    d.Height = (UINT)h;
    d.MipLevels = (UINT)levels;
    d.ArraySize = (UINT)layers;
    d.Format = f;
    d.SampleDesc.Count = (UINT)samples;
    d.Usage = D3D11_USAGE_DEFAULT;
    d.BindFlags = bind;
    if (samples == 1 && !(bind & D3D11_BIND_DEPTH_STENCIL)) {
        size_t row = (size_t)w * (size_t)bytes_of_dxgi(f);
        zeros_fit(row * (size_t)h);
        if (!(init = (D3D11_SUBRESOURCE_DATA *)calloc((size_t)(levels * layers), sizeof *init)))
            exit(70);
        for (k = 0; k < levels * layers; k++) {
            init[k].pSysMem = zeros;
            init[k].SysMemPitch = (UINT)row;    /* every level's rows within the first's: the zeros cover them */
        }
    }
    if (FAILED(ID3D11Device_CreateTexture2D(dev, &d, init, &t->r))) {
        fprintf(stderr, "rr: d3d11: a texture of %d x %d could not be made\n", w, h);
        exit(70);
    }
    free(init);
    if (bind & D3D11_BIND_SHADER_RESOURCE) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sv;
        memset(&sv, 0, sizeof sv);
        sv.Format = f;
        if (array) {
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            sv.Texture2DArray.MipLevels = (UINT)levels;
            sv.Texture2DArray.ArraySize = (UINT)layers;
        } else {
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sv.Texture2D.MipLevels = (UINT)levels;
        }
        if (FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)t->r, &sv, &t->srv))) {
            fprintf(stderr, "rr: d3d11: a view of a texture of %d x %d could not be made\n", w, h);
            exit(70);
        }
    }
    if (bind & D3D11_BIND_RENDER_TARGET) {
        int ly, lv;
        t->rtvs = levels * layers;
        if (!(t->rtv = (ID3D11RenderTargetView **)calloc((size_t)t->rtvs, sizeof *t->rtv)))
            exit(70);
        for (ly = 0; ly < layers; ly++)
            for (lv = 0; lv < levels; lv++) {
                D3D11_RENDER_TARGET_VIEW_DESC rv;
                memset(&rv, 0, sizeof rv);
                rv.Format = f;
                if (samples > 1)
                    rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DMS;
                else if (array) {
                    rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2DARRAY;
                    rv.Texture2DArray.MipSlice = (UINT)lv;
                    rv.Texture2DArray.FirstArraySlice = (UINT)ly;
                    rv.Texture2DArray.ArraySize = 1;
                } else {
                    rv.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
                    rv.Texture2D.MipSlice = (UINT)lv;
                }
                if (FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)t->r, &rv, &t->rtv[ly * levels + lv]))) {
                    fprintf(stderr, "rr: d3d11: a target's view of a texture of %d x %d could not be made\n", w, h);
                    exit(70);
                }
            }
    }
    if (bind & D3D11_BIND_DEPTH_STENCIL) {
        D3D11_DEPTH_STENCIL_VIEW_DESC dv;
        memset(&dv, 0, sizeof dv);
        dv.Format = f;
        dv.ViewDimension = samples > 1 ? D3D11_DSV_DIMENSION_TEXTURE2DMS : D3D11_DSV_DIMENSION_TEXTURE2D;
        if (FAILED(ID3D11Device_CreateDepthStencilView(dev, (ID3D11Resource *)t->r, &dv, &t->dsv))) {
            fprintf(stderr, "rr: d3d11: a depth of %d x %d could not be made\n", w, h);
            exit(70);
        }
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
    t->samples = samples;
}

static void tex_make(Tex *t, DXGI_FORMAT f, int w, int h, int samples, UINT bind)
{
    tex_make_layers(t, f, w, h, samples, 1, 1, 0, bind);
}

static DXGI_FORMAT format_of(int f) { return f == RR_R8U ? DXGI_FORMAT_R8_UINT : f == RR_R32U ? DXGI_FORMAT_R32_UINT : f == RR_RGBA16F ? LIGHT : f == RR_RGB10A2 ? PACKED : COLOUR; }
/* the window of the frame being drawn is of floats (rr_window.h rr_glow), as is the target of a display
   shader's last program, the one
   program ever drawn into such a window, draws into */
static int win_wide;
static DXGI_FORMAT window_format(void) { return win_wide ? LIGHT : COLOUR; }
static int bytes_of(int f) { return f == RR_R8U ? 1 : 4; }

/* level `level` of layer `layer` of t alone, as an array of one layer if t is an array: made when first asked for */
static ID3D11ShaderResourceView *tex_level(Tex *t, int level, int layer)
{
    int i = layer * t->levels + level;
    if (!t->lsrv && !(t->lsrv = (ID3D11ShaderResourceView **)calloc((size_t)(t->levels * t->layers), sizeof *t->lsrv)))
        exit(70);
    if (!t->lsrv[i]) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sv;
        memset(&sv, 0, sizeof sv);
        sv.Format = format_of(t->format);
        if (t->array) {
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2DARRAY;
            sv.Texture2DArray.MostDetailedMip = (UINT)level;
            sv.Texture2DArray.MipLevels = 1;
            sv.Texture2DArray.FirstArraySlice = (UINT)layer;
            sv.Texture2DArray.ArraySize = 1;
        } else {
            sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
            sv.Texture2D.MostDetailedMip = (UINT)level;
            sv.Texture2D.MipLevels = 1;
        }
        if (FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)t->r, &sv, &t->lsrv[i])))
            t->lsrv[i] = NULL;
    }
    return t->lsrv[i];
}

/* the swap chain's back buffer, after it is made or made again */
static void swapchain_buffer(void)
{
    sc_img = NULL;
    if (FAILED(IDXGISwapChain1_GetBuffer(swapchain, 0, &IID_ID3D11Texture2D, (void **)&sc_img)))
        sc_img = NULL;
}

/* the swap chain's buffers made w x h, of floats taken as scRGB when `wide` (Windows 10, a flip model's), else as they ever were.
   One that cannot be so is not asked again: sc_no_wide, and plain */
static HRESULT swapchain_size(int w, int h, int wide)
{
    HRESULT hr;
    IDXGISwapChain3 *s3 = NULL;
    if (wide && FAILED(IDXGISwapChain1_QueryInterface(swapchain, &IID_IDXGISwapChain3, (void **)&s3))) {
        sc_no_wide = 1;
        wide = 0;
    }
    hr = IDXGISwapChain1_ResizeBuffers(swapchain, 0, (UINT)w, (UINT)h, wide == sc_wide ? DXGI_FORMAT_UNKNOWN : wide ? LIGHT : COLOUR, sc_flags);
    if (SUCCEEDED(hr) && wide != sc_wide) {
        if (!s3)
            IDXGISwapChain1_QueryInterface(swapchain, &IID_IDXGISwapChain3, (void **)&s3);
        if (s3 && FAILED(IDXGISwapChain3_SetColorSpace1(s3, wide ? DXGI_COLOR_SPACE_RGB_FULL_G10_NONE_P709 : DXGI_COLOR_SPACE_RGB_FULL_G22_NONE_P709)) && wide) {
            hr = IDXGISwapChain1_ResizeBuffers(swapchain, 0, (UINT)w, (UINT)h, COLOUR, sc_flags);
            sc_no_wide = 1;
            wide = 0;
        }
    } else if (FAILED(hr) && wide && !sc_wide && !removed(hr)) {
        hr = IDXGISwapChain1_ResizeBuffers(swapchain, 0, (UINT)w, (UINT)h, DXGI_FORMAT_UNKNOWN, sc_flags);
        sc_no_wide = 1;
        wide = 0;
    }
    if (SUCCEEDED(hr))
        sc_wide = wide;
    if (s3)
        IDXGISwapChain3_Release(s3);
    return hr;
}

/* a swap chain for the window, of the flip model where the system has it: FLIP_DISCARD (Windows 10), else
   FLIP_SEQUENTIAL (8), else the old DISCARD; with a frame latency object where it can have one (8.1) */
static int swapchain_make(HWND hwnd, int w, int h)
{
    static const DXGI_SWAP_EFFECT effects[3] = { DXGI_SWAP_EFFECT_FLIP_DISCARD, DXGI_SWAP_EFFECT_FLIP_SEQUENTIAL, DXGI_SWAP_EFFECT_DISCARD };
    DXGI_SWAP_CHAIN_DESC1 sd;
    int e, waitable;
    for (e = 0; e < 3; e++)
        for (waitable = 1; waitable >= 0; waitable--) {
            if (waitable && e == 2)
                continue;
            memset(&sd, 0, sizeof sd);
            sd.Width = (UINT)(w > 0 ? w : 256);
            sd.Height = (UINT)(h > 0 ? h : 224);
            sd.Format = COLOUR;
            sd.SampleDesc.Count = 1;
            sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
            sd.BufferCount = e == 2 ? 1 : FRAMES;
            sd.SwapEffect = effects[e];
            sd.Flags = waitable ? DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT : 0;
            if (SUCCEEDED(IDXGIFactory2_CreateSwapChainForHwnd(factory, (IUnknown *)dev, hwnd, &sd, NULL, NULL, &swapchain)))
                goto made;
        }
    return 0;
made:
    sc_flags = sd.Flags;
    {   /* a picture is drawn once the swap chain can take it, and at most SC_LATENCY wait to be shown
           (NSHVC_DEV_FRAME_LATENCY=N, the developer's: N in its place, to compare) */
        const char *v = getenv("NSHVC_DEV_FRAME_LATENCY");
        int n = v && *v ? atoi(v) : SC_LATENCY;
        IDXGISwapChain2 *s2 = NULL;
        IDXGIDevice1 *d1 = NULL;
        n = n >= 1 && n <= 16 ? n : SC_LATENCY;
        if (sc_flags && SUCCEEDED(IDXGISwapChain1_QueryInterface(swapchain, &IID_IDXGISwapChain2, (void **)&s2))) {
            IDXGISwapChain2_SetMaximumFrameLatency(s2, (UINT)n);
            sc_waitable = IDXGISwapChain2_GetFrameLatencyWaitableObject(s2);
            IDXGISwapChain2_Release(s2);
        } else if (SUCCEEDED(ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice1, (void **)&d1))) {
            IDXGIDevice1_SetMaximumFrameLatency(d1, (UINT)n);
            IDXGIDevice1_Release(d1);
        }
    }
    sc_w = (int)sd.Width;
    sc_h = (int)sd.Height;
    swapchain_buffer();
    return 1;
}

/* a step of opening failed: whatever was made, let go */
static int open_failed(const char *why)
{
    if (why)
        fprintf(stderr, "rr: d3d11: %s\n", why);
    rr_close();
    return 0;
}

int rr_open(void)
{
    static const D3D_FEATURE_LEVEL levels[2] = { D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0 };
    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;
    HRESULT hr;
    HWND hwnd;
    int k;
    {
        const char *e = getenv("RR_DRAW");
        draw_all = e && *e && strcmp(e, "0");
        /* NSHVC_D3D11_DEBUG=1, the developer's: the debug layer (Windows' Graphics Tools), its messages in the debugger */
        e = getenv("NSHVC_D3D11_DEBUG");
        if (e && *e && strcmp(e, "0"))
            flags |= D3D11_CREATE_DEVICE_DEBUG;
    }

    /* feature level 11_0 at least: the programs are shader model 5.0. A system of Direct3D 11.0 alone knows no 11_1 */
    hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags, levels, 2, D3D11_SDK_VERSION, &dev, &level, &ctx);
    if (hr == E_INVALIDARG)
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags, levels + 1, 1, D3D11_SDK_VERSION, &dev, &level, &ctx);
    if (FAILED(hr) && (flags & D3D11_CREATE_DEVICE_DEBUG)) {
        fprintf(stderr, "rr: d3d11: no debug layer here: without it\n");
        flags &= ~(UINT)D3D11_CREATE_DEVICE_DEBUG;
        hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags, levels, 2, D3D11_SDK_VERSION, &dev, &level, &ctx);
        if (hr == E_INVALIDARG)
            hr = D3D11CreateDevice(NULL, D3D_DRIVER_TYPE_HARDWARE, NULL, flags, levels + 1, 1, D3D11_SDK_VERSION, &dev, &level, &ctx);
    }
    if (FAILED(hr))
        return open_failed("no GPU of feature level 11_0 here");
    {
        /* the factory that made the device's adapter, for the swap chain */
        IDXGIDevice *dd = NULL;
        IDXGIAdapter *ad = NULL;
        if (FAILED(ID3D11Device_QueryInterface(dev, &IID_IDXGIDevice, (void **)&dd)))
            return open_failed("no DXGI device");
        hr = IDXGIDevice_GetAdapter(dd, &ad);
        IDXGIDevice_Release(dd);
        if (FAILED(hr))
            return open_failed("no DXGI adapter");
        hr = IDXGIAdapter_GetParent(ad, &IID_IDXGIFactory2, (void **)&factory);
        IDXGIAdapter_Release(ad);
        if (FAILED(hr))
            return open_failed("no DXGI 1.2 (Windows 8, or 7 with its platform update)");
    }
    {
        /* each draw's uniforms a window of one buffer, where Direct3D 11.1 and the driver allow it */
        D3D11_FEATURE_DATA_D3D11_OPTIONS o;
        memset(&o, 0, sizeof o);
        offsets = SUCCEEDED(ID3D11DeviceContext_QueryInterface(ctx, &IID_ID3D11DeviceContext1, (void **)&ctx1)) &&
                  SUCCEEDED(ID3D11Device_CheckFeatureSupport(dev, D3D11_FEATURE_D3D11_OPTIONS, &o, sizeof o)) && o.ConstantBufferOffsetting;
    }
    {
        /* the samples the screens have: the counts the device fills for the colour and depth-stencil formats, 4 if it has
           them (8 doubles the bandwidth of every window-sized target on a GPU that keeps its samples in memory), else fewer */
        int c;
        samples_have = 1;
        for (c = 2; c <= 16; c *= 2) {
            UINT qc = 0, qd = 0;
            if (SUCCEEDED(ID3D11Device_CheckMultisampleQualityLevels(dev, COLOUR, (UINT)c, &qc)) && qc > 0 &&
                SUCCEEDED(ID3D11Device_CheckMultisampleQualityLevels(dev, DEPTH, (UINT)c, &qd)) && qd > 0)
                samples_have |= c;
        }
        pass_samples = samples_have & 4 ? 4 : samples_have & 2 ? 2 : 1;
    }
    {
        D3D11_QUERY_DESC q;
        memset(&q, 0, sizeof q);
        q.Query = D3D11_QUERY_EVENT;
        for (k = 0; k < INFLIGHT; k++)
            if (FAILED(ID3D11Device_CreateQuery(dev, &q, &done[k])))
                return open_failed("no event query");
    }
    if (!programs_make())
        return open_failed("no program could be compiled");
    {
        /* s2-s12, as Direct3D 12's static samplers: s3, s4 and s8-s11 filtered and anisotropic, s3 and s8 repeating, s4 and
           s9-s11 transparent outside the texture; the rest (s12 too) at texels, level 0 alone */
        for (k = 0; k < SLOTS; k++) {
            D3D11_SAMPLER_DESC s;
            int f = k == 1 || k == 2 || (k >= 6 && k < 10);
            memset(&s, 0, sizeof s);
            s.Filter = f ? D3D11_FILTER_ANISOTROPIC : D3D11_FILTER_MIN_MAG_MIP_POINT;
            s.MaxAnisotropy = f ? 16 : 1;
            s.AddressU = s.AddressV = s.AddressW = !f ? D3D11_TEXTURE_ADDRESS_CLAMP
                                                      : k == 1 || k == 6 ? D3D11_TEXTURE_ADDRESS_WRAP : D3D11_TEXTURE_ADDRESS_BORDER;
            s.ComparisonFunc = D3D11_COMPARISON_NEVER;
            s.MaxLOD = f ? D3D11_FLOAT32_MAX : 0.0f;
            if (FAILED(ID3D11Device_CreateSamplerState(dev, &s, &samplers[k])))
                return open_failed("a sampler could not be made");
        }
    }
    {
        /* with no window of one buffer: each draw's block of its own */
        D3D11_BUFFER_DESC b;
        memset(&b, 0, sizeof b);
        b.ByteWidth = 256;
        b.Usage = D3D11_USAGE_DYNAMIC;
        b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(ID3D11Device_CreateBuffer(dev, &b, NULL, &ucb)))
            return open_failed("a constant buffer could not be made");
    }
    tex_make(&none_colour, COLOUR, 1, 1, 1, D3D11_BIND_SHADER_RESOURCE);
    tex_make(&none_index, DXGI_FORMAT_R8_UINT, 1, 1, 1, D3D11_BIND_SHADER_RESOURCE);
    tex_make_layers(&none_array, COLOUR, 1, 1, 1, 1, 1, 1, D3D11_BIND_SHADER_RESOURCE);
    none_colour.format = RR_BGRA8;
    none_index.format = RR_R8U;
    none_array.format = RR_BGRA8;

    hwnd = (HWND)host_window_handle();
    if (hwnd) {
        int w = 0, h = 0;
        host_window_pixels(&w, &h);
        if (!swapchain_make(hwnd, w, h))
            return open_failed("no swap chain for the window");
    }
    fprintf(stderr, "rr: d3d11: feature level %u_%u, %d samples a pixel, %s\n", (unsigned)level >> 12, ((unsigned)level >> 8) & 15, pass_samples,
            offsets ? "uniforms by offset" : "uniforms a draw");
    return 1;
}

const char *rr_name(void) { return "d3d11"; }
int rr_depth_own(void) { return 1; }      /* D32_FLOAT is a required depth-stencil format of feature level 11_0 */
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
const char *rr_shader_ext(void) { return "hlsl50"; }
const char *rr_shader_ext_source(void) { return NULL; }

/* ---- a draw's states: made when first asked for, a failure kept too, found by hashing ---- */
static int integer_kind(int kind) { return kind == KIND_INDEX || kind == KIND_INDEX32; }

typedef struct {
    ID3D11VertexShader *vs;
    ID3D11PixelShader *ps;
    ID3D11BlendState *bs;
    ID3D11RasterizerState *rs;
    ID3D11DepthStencilState *ds;
} Pipe;
typedef struct { UINT64 key, key2; Pipe *p; int used; } PipeSlot;   /* key2: the rasteriser state and the depth bias */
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

static void pipe_free(Pipe *p)
{
    if (!p)
        return;
    if (p->bs)
        ID3D11BlendState_Release(p->bs);
    if (p->rs)
        ID3D11RasterizerState_Release(p->rs);
    if (p->ds)
        ID3D11DepthStencilState_Release(p->ds);
    free(p);
}

/* own: 0 the frame's depth; 1 a depth of its own (rr_pass.depth_own), nearer less; 2 the same, nearer greater; 3 the
   frame's depth, nearer greater (rr_pass.depth_greater in a screen's pass). The key as Direct3D 12's: the program, the shader, blend, depth, stencil and its masks, the target's kind and samples;
   key2 the cull, own, the bias as a whole number and the slope's bits */
static const Pipe *pipe_of(const rr_cmd *c, int kind, int samples, int own)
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
    UINT64 key = (UINT64)c->program | (UINT64)c->shader << 8 | (UINT64)c->blend << 24 | (UINT64)depth << 28 | (UINT64)stencil << 30 |
                 (UINT64)kind << 33 | (UINT64)(stencil ? c->read_mask : 0) << 40 | (UINT64)(stencil ? c->write_mask : 0) << 48 | (UINT64)samples << 56;
    PipeSlot *slot = pipe_slot(key, key2);
    Pipe *p;
    D3D11_BLEND_DESC bd;
    D3D11_RASTERIZER_DESC rd;
    D3D11_DEPTH_STENCIL_DESC dd;
    D3D11_DEPTH_STENCILOP_DESC so;
    int k;
    if (slot->used)
        return slot->p;
    slot->used = 1;
    slot->key = key;
    slot->key2 = key2;
    slot->p = NULL;
    npipes++;
    if (c->program >= RR_PROGRAMS || !prog_vs[c->program]) {
        fprintf(stderr, "rr: d3d11: no program %u\n", c->program);
        return NULL;
    }
    if (c->shader && (c->shader >= MAX_SHADERS || !game_ps[c->shader])) {
        fprintf(stderr, "rr: d3d11: no game shader %u\n", c->shader);
        return NULL;
    }
    if (!(p = (Pipe *)calloc(1, sizeof *p)))
        exit(70);
    p->vs = prog_vs[c->program];
    p->ps = c->shader ? game_ps[c->shader] : prog_ps[c->program];
    /* blending, where the target can blend: an integer target never does */
    memset(&bd, 0, sizeof bd);
    bd.RenderTarget[0].RenderTargetWriteMask = c->blend == RR_BLEND_NOCOLOUR ? 0 : D3D11_COLOR_WRITE_ENABLE_ALL;
    bd.RenderTarget[0].BlendEnable = c->blend == RR_BLEND_OVER && !integer_kind(kind);
    bd.RenderTarget[0].BlendOp = bd.RenderTarget[0].BlendOpAlpha = D3D11_BLEND_OP_ADD;
    bd.RenderTarget[0].SrcBlend = bd.RenderTarget[0].SrcBlendAlpha = D3D11_BLEND_ONE;
    bd.RenderTarget[0].DestBlend = bd.RenderTarget[0].DestBlendAlpha = D3D11_BLEND_INV_SRC_ALPHA;
    for (k = 1; k < 8; k++)
        bd.RenderTarget[k] = bd.RenderTarget[0];
    memset(&rd, 0, sizeof rd);
    rd.FillMode = D3D11_FILL_SOLID;
    /* Direct3D judges the front by the render target's winding as an image, which the engine's programs draw upright
       (clip y up, no turn or mirror here): the view's */
    rd.CullMode = cull == RR_CULL_BACK ? D3D11_CULL_BACK : cull == RR_CULL_FRONT ? D3D11_CULL_FRONT : D3D11_CULL_NONE;
    rd.FrontCounterClockwise = kind == KIND_SCREEN && c->front_ccw != 0;
    rd.DepthBias = bias_i;
    rd.SlopeScaledDepthBias = slope;
    rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = TRUE;
    rd.MultisampleEnable = kind == KIND_SCREEN && samples > 1;
    memset(&dd, 0, sizeof dd);
    if (kind == KIND_SCREEN) {
        dd.DepthEnable = depth != RR_DEPTH_OFF;
        dd.DepthWriteMask = depth == RR_DEPTH_LEQUAL || depth == RR_DEPTH_SET ? D3D11_DEPTH_WRITE_MASK_ALL : D3D11_DEPTH_WRITE_MASK_ZERO;
        dd.DepthFunc = depth == RR_DEPTH_SET ? D3D11_COMPARISON_ALWAYS
                        : up ? D3D11_COMPARISON_GREATER_EQUAL : D3D11_COMPARISON_LESS_EQUAL;
        dd.StencilEnable = stencil != RR_STENCIL_OFF;
        dd.StencilReadMask = c->read_mask;
        dd.StencilWriteMask = c->write_mask;
        so.StencilFailOp = so.StencilDepthFailOp = so.StencilPassOp = D3D11_STENCIL_OP_KEEP;
        so.StencilFunc = D3D11_COMPARISON_EQUAL;
        if (stencil == RR_STENCIL_EQUAL_INC)
            so.StencilDepthFailOp = so.StencilPassOp = D3D11_STENCIL_OP_INCR_SAT;
        else if (stencil == RR_STENCIL_SET) {
            so.StencilFunc = D3D11_COMPARISON_ALWAYS;
            so.StencilDepthFailOp = so.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
        } else if (stencil == RR_STENCIL_MARK)
            so.StencilPassOp = D3D11_STENCIL_OP_REPLACE;
        dd.FrontFace = dd.BackFace = so;
    } else {
        dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
        dd.FrontFace.StencilFunc = dd.BackFace.StencilFunc = D3D11_COMPARISON_ALWAYS;
        dd.FrontFace.StencilFailOp = dd.FrontFace.StencilDepthFailOp = dd.FrontFace.StencilPassOp = D3D11_STENCIL_OP_KEEP;
        dd.BackFace = dd.FrontFace;
    }
    if (FAILED(ID3D11Device_CreateBlendState(dev, &bd, &p->bs)) || FAILED(ID3D11Device_CreateRasterizerState(dev, &rd, &p->rs)) ||
        FAILED(ID3D11Device_CreateDepthStencilState(dev, &dd, &p->ds))) {
        fprintf(stderr, "rr: d3d11: the states of program %u could not be made\n", c->program);
        pipe_free(p);
        return NULL;
    }
    slot->p = p;
    return p;
}

/* ---- what a draw binds ---- */
/* the texture binding `slot` reads: one of another kind than the binding's
   (colour, integer, array of colour) reads as none, said once a frame */
static Tex *slot_tex(int32_t t, int slot)
{
    static uint64_t said;
    Tex *r = NULL;
    if (t == RR_TEX_FRAME)
        r = &screen_res[0];
    else if (t == RR_TEX_EXTRA0 || t == RR_TEX_EXTRA1)
        r = &screen_res[t == RR_TEX_EXTRA0 ? 1 : 2];
    else if (t == RR_TEX_PICTURE)
        r = &picture;
    else if (t <= RR_TEX_SIDE0 && t > RR_TEX_SIDE0 - RR_SIDES)
        r = &screen_res[4 + (RR_TEX_SIDE0 - t)];
    else if (t <= RR_TEX_LIGHT0 && t > RR_TEX_LIGHT0 - RR_LIGHTS)
        r = light[RR_TEX_LIGHT0 - t].r && light[RR_TEX_LIGHT0 - t].fresh[0] ? &none_colour : &light[RR_TEX_LIGHT0 - t];
    else if (t > 0 && t < MAX_TEXTURES)
        r = &tex[t];
    if (r && r->r && r->srv) {
        int integer = r->format < RR_BGRA8;
        if (slot < 3 || slot >= 9 ? !r->array && !integer : slot < 6 ? !r->array && integer : r->array && !integer)
            return r;
        if (said != frame_no) {
            said = frame_no;
            fprintf(stderr, "rr: d3d11: texture %d is of another kind than binding %d reads: read as none\n", (int)t, slot + 2);
        }
    }
    return slot >= 9 || slot < 3 ? &none_colour : slot >= 6 ? &none_array : &none_index;
}

/* the views bound to bindings 2-12 now (the same in both stages), to bind only what changes */
static ID3D11ShaderResourceView *bound[SLOTS];

static void views_unbind(void)
{
    static ID3D11ShaderResourceView *const nothing[SLOTS];
    ID3D11DeviceContext_VSSetShaderResources(ctx, 2, SLOTS, nothing);
    ID3D11DeviceContext_PSSetShaderResources(ctx, 2, SLOTS, nothing);
    memset(bound, 0, sizeof bound);
}

static void views_bind(ID3D11ShaderResourceView *const *v)
{
    int lo, hi;
    for (lo = 0; lo < SLOTS && v[lo] == bound[lo]; lo++)
        ;
    if (lo == SLOTS)
        return;
    for (hi = SLOTS - 1; v[hi] == bound[hi]; hi--)
        ;
    ID3D11DeviceContext_VSSetShaderResources(ctx, (UINT)(2 + lo), (UINT)(hi - lo + 1), v + lo);
    ID3D11DeviceContext_PSSetShaderResources(ctx, (UINT)(2 + lo), (UINT)(hi - lo + 1), v + lo);
    memcpy(bound + lo, v + lo, (size_t)(hi - lo + 1) * sizeof *v);
}

/* block k of the uniforms, for the next draw */
static void uniform_bind(size_t k)
{
    if (offsets) {
        UINT first = (UINT)(k * 16), num = 16;
        ID3D11DeviceContext1_VSSetConstantBuffers1(ctx1, 0, 1, &ubuf, &first, &num);
        ID3D11DeviceContext1_PSSetConstantBuffers1(ctx1, 0, 1, &ubuf, &first, &num);
    } else {
        D3D11_MAPPED_SUBRESOURCE m;
        HRESULT hr = ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)ucb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        if (removed(hr))
            lost("a constant buffer's Map", hr);
        if (FAILED(hr))
            return;
        memcpy(m.pData, ublocks + k * 256, 256);
        ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)ucb, 0);
    }
}

/* the frame's uniforms (n blocks, in ublocks) where the draws read them; n 0: as the last frame left them (a frame run
   again for a read). A buffer too large to be made: each draw's block its own from here on */
static void uniforms_put(size_t n)
{
    D3D11_MAPPED_SUBRESOURCE m;
    HRESULT hr;
    if (!offsets) {
        ID3D11DeviceContext_VSSetConstantBuffers(ctx, 0, 1, &ucb);
        ID3D11DeviceContext_PSSetConstantBuffers(ctx, 0, 1, &ucb);
        return;
    }
    if (!n)
        return;
    if (ubuf_size < n * 256) {
        D3D11_BUFFER_DESC b;
        if (ubuf)
            ID3D11Buffer_Release(ubuf);
        ubuf = NULL;
        memset(&b, 0, sizeof b);
        b.ByteWidth = (UINT)(n * 2 * 256);
        b.Usage = D3D11_USAGE_DYNAMIC;
        b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        if (FAILED(ID3D11Device_CreateBuffer(dev, &b, NULL, &ubuf))) {
            fprintf(stderr, "rr: d3d11: a constant buffer of %u bytes could not be made: each draw's uniforms its own\n", b.ByteWidth);
            ubuf_size = 0;
            offsets = 0;
            uniforms_put(n);
            return;
        }
        ubuf_size = n * 2 * 256;
    }
    hr = ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)ubuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
    if (removed(hr))
        lost("the uniforms' Map", hr);
    if (SUCCEEDED(hr)) {
        memcpy(m.pData, ublocks, n * 256);
        ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)ubuf, 0);
    }
}

/* the frame's words (binding 1): a raw buffer at least as large, written */
static void words_put(const uint32_t *w, size_t n)
{
    size_t size = (n + 1) * 4;
    if (dbuf_size < size) {
        D3D11_BUFFER_DESC b;
        D3D11_SHADER_RESOURCE_VIEW_DESC sv;
        if (dbuf_srv)
            ID3D11ShaderResourceView_Release(dbuf_srv);
        if (dbuf)
            ID3D11Buffer_Release(dbuf);
        dbuf = NULL;
        dbuf_srv = NULL;
        memset(&b, 0, sizeof b);
        b.ByteWidth = (UINT)(size * 2);
        b.Usage = D3D11_USAGE_DYNAMIC;
        b.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        b.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
        dbuf_dynamic = 1;
        if (FAILED(ID3D11Device_CreateBuffer(dev, &b, NULL, &dbuf))) {
            /* a driver that has no dynamic raw buffer: one written with UpdateSubresource */
            b.Usage = D3D11_USAGE_DEFAULT;
            b.CPUAccessFlags = 0;
            dbuf_dynamic = 0;
            if (FAILED(ID3D11Device_CreateBuffer(dev, &b, NULL, &dbuf))) {
                fprintf(stderr, "rr: d3d11: a buffer of %u bytes could not be made\n", b.ByteWidth);
                exit(70);
            }
        }
        memset(&sv, 0, sizeof sv);
        sv.Format = DXGI_FORMAT_R32_TYPELESS;
        sv.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        sv.BufferEx.NumElements = b.ByteWidth / 4;
        sv.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        if (FAILED(ID3D11Device_CreateShaderResourceView(dev, (ID3D11Resource *)dbuf, &sv, &dbuf_srv))) {
            fprintf(stderr, "rr: d3d11: a view of a buffer of %u bytes could not be made\n", b.ByteWidth);
            exit(70);
        }
        dbuf_size = size * 2;
    }
    if (!n)
        return;
    if (dbuf_dynamic) {
        D3D11_MAPPED_SUBRESOURCE m;
        HRESULT hr = ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)dbuf, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        if (removed(hr))
            lost("the words' Map", hr);
        if (SUCCEEDED(hr)) {
            memcpy(m.pData, w, n * 4);
            ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)dbuf, 0);
        }
    } else {
        D3D11_BOX box = { 0, 0, 0, (UINT)(n * 4), 1, 1 };
        ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)dbuf, 0, &box, w, 0, 0);
    }
}

/* the state every frame starts from: the words, the samplers, the uniforms' buffer, triangles, no textures */
static void frame_state(size_t blocks)
{
    ID3D11DeviceContext_VSSetShaderResources(ctx, 1, 1, &dbuf_srv);
    ID3D11DeviceContext_PSSetShaderResources(ctx, 1, 1, &dbuf_srv);
    ID3D11DeviceContext_VSSetSamplers(ctx, 2, SLOTS, samplers);
    ID3D11DeviceContext_PSSetSamplers(ctx, 2, SLOTS, samplers);
    ID3D11DeviceContext_IASetInputLayout(ctx, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    uniforms_put(blocks);
    views_unbind();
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

/* a screen target (0 the frame, 1 and 2 the extra ones, 3 the window's, 4 and on side targets) of w x h and `samples`.
   The window's is drawn into screen_ms at any samples, resolved (or, at one, copied) into the window */
static int screen_wide;                 /* the window's target as it was made: win_wide */
static void screen_fit(int k, int w, int h, int samples, int own)
{
    if (screen_w[k] == w && screen_h[k] == h && screen_samp[k] == samples && screen_own[k] == own && (k != 3 || screen_wide == win_wide))
        return;
    screen_free(k);
    if (samples > 1 || k == 3)
        tex_make(&screen_ms[k], k == 3 ? window_format() : COLOUR, w, h, samples, D3D11_BIND_RENDER_TARGET);
    tex_make(&screen_ds[k], own ? DEPTH_OWN : DEPTH, w, h, samples, D3D11_BIND_DEPTH_STENCIL);
    if (k != 3) {
        /* at one sample the readable texture is what is drawn into */
        tex_make(&screen_res[k], COLOUR, w, h, 1, D3D11_BIND_SHADER_RESOURCE | (samples > 1 ? 0 : D3D11_BIND_RENDER_TARGET));
        screen_res[k].format = RR_BGRA8;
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
/* how many light targets a pass fills */
static int lights_of(const rr_pass *ps) { return ps->layer + ps->more < RR_LIGHTS ? 1 + ps->more : 1; }

static void targets_fit(const rr_frame *f, int w, int h, int window, int others, int again)
{
    int k, pic = 0, used[SCREENS] = { 0 }, count[SCREENS] = { 0 }, own[SCREENS] = { 0 }, tw[SCREENS] = { 0 }, th[SCREENS] = { 0 };
    size_t p;
    for (p = 0; p < f->npasses; p++) {
        const rr_pass *ps = &f->passes[p];
        int t = ps->target, sc = screen_at(ps);
        if (t == RR_TARGET_TEXTURE || pass_out(ps, window, others, again))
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
                    tex_make(l, rr_light_packs(f, ps) ? PACKED : LIGHT, (int)ps->width, (int)ps->height, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
                    l->format = rr_light_packs(f, ps) ? RR_RGB10A2 : RR_RGBA16F;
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
            tex_make(&picture, COLOUR, w, h, 1, D3D11_BIND_RENDER_TARGET | D3D11_BIND_SHADER_RESOURCE);
            picture.format = RR_BGRA8;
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
        int levels, array, layers;
        if (o->op != RR_TEX_CREATE)
            continue;
        if (o->id >= MAX_TEXTURES) {
            fprintf(stderr, "rr: d3d11: texture %u past the most\n", o->id);
            continue;
        }
        if (!o->w || !o->h) {
            fprintf(stderr, "rr: d3d11: texture %u of no size left out\n", o->id);
            continue;
        }
        t = &tex[o->id];
        levels = o->flags & RR_TEX_MIPS && o->format == RR_BGRA8 ? levels_of((int)o->w, (int)o->h) : 1;
        array = (o->flags & RR_TEX_ARRAY) != 0;
        layers = array && o->layers ? (int)o->layers : 1;
        tex_make_layers(t, format_of(o->format), (int)o->w, (int)o->h, 1, levels, layers, array,
                        D3D11_BIND_SHADER_RESOURCE | (o->flags & RR_TEX_TARGET ? D3D11_BIND_RENDER_TARGET : 0));
        t->format = o->format;
        t->target = (o->flags & RR_TEX_TARGET) != 0;
        t->made_frame = frame_no;
        t->made_at = i;
    }
}

/* the frame's texture writes (a texture just made has every texel 0 already) */
static void put_texops(const rr_frame *f)
{
    size_t i;
    for (i = 0; i < f->ntexops; i++) {
        const rr_tex_op *o = &f->texops[i];
        Tex *t;
        D3D11_BOX box;
        if (o->op != RR_TEX_WRITE || o->id >= MAX_TEXTURES || !tex[o->id].r)
            continue;
        /* a write before the texture's last making went to the texture it replaced */
        if (tex[o->id].made_frame == frame_no && i < tex[o->id].made_at)
            continue;
        if ((uint64_t)o->x + o->w > (uint64_t)tex[o->id].w || (uint64_t)o->y + o->h > (uint64_t)tex[o->id].h || !o->w || !o->h) {
            fprintf(stderr, "rr: d3d11: a write past texture %u's edge left out\n", o->id);
            continue;
        }
        t = &tex[o->id];
        box.left = o->x;
        box.top = o->y;
        box.front = 0;
        box.right = o->x + o->w;
        box.bottom = o->y + o->h;
        box.back = 1;
        ID3D11DeviceContext_UpdateSubresource(ctx, (ID3D11Resource *)t->r, 0, &box, f->upload + o->at, o->w * (UINT)bytes_of(t->format), 0);
        t->fresh[0] = 0;                /* written: a pass that keeps what it held keeps this */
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

/* the uniforms of the levels a pass's mips make: blocks past the frame's own, one a level, in the order the passes make
   them; their count */
static size_t mip_blocks_of(const rr_frame *f, int ow, int oh)
{
    size_t p, n = 0;
    for (p = 0; p < f->npasses; p++) {
        const rr_pass *ps = &f->passes[p];
        Tex *to;
        int kind, tw, th, lv, w, h;
        if (ps->target != RR_TARGET_TEXTURE || !ps->mips || !pass_target(ps, ow, oh, 0, &kind, &tw, &th, &to) || to->levels <= 1 ||
            integer_kind(kind))
            continue;
        for (lv = 1, w = to->w, h = to->h; lv < to->levels; lv++, n++) {
            rr_uniform u;
            w = w > 1 ? w / 2 : 1;
            h = h > 1 ? h / 2 : 1;
            memset(&u, 0, sizeof u);
            u.f[0][0] = (float)w;
            u.f[0][1] = (float)h;
            u.f[0][2] = 1.0f;
            u.f[0][3] = 0.0f;           /* the orientation code (rr.h): clip y up, not turned */
            memcpy(ublocks + (f->nuniforms + n) * 256, &u, sizeof u);
        }
    }
    return n;
}

static void ublocks_fit(size_t n)
{
    if (ublocks_cap >= n)
        return;
    free(ublocks);
    if (!(ublocks = (uint8_t *)malloc(n * 2 * 256)))
        exit(70);
    ublocks_cap = n * 2;
}

/* ---- the pass that every refresh has (rr_scan.h) ----
   Direct3D 11 has one line of work for the GPU, and nothing in it goes ahead of what was sent before. So a frame is sent a pass at a
   time while the beam is there, with no more than two waiting: a refresh is then behind little of it, however long the frame takes
   (a Radeon RX 6950 XT with twice as much to draw as it has time for: done within 7 ms of being sent, always; behind a whole frame,
   40). Both threads draw with the one context, a pass at a time (`turn`), and each sets all that it needs. While the beam is there a refresh
   waits behind the one on screen, so that one that comes late is still in time. */
#define SCAN_LATENCY 2
#define PIECES 2                        /* a frame's passes sent and not finished, at the most */
static CRITICAL_SECTION turn;
static int turn_made;
static volatile LONG scan_wants;        /* the beam's thread waits for its turn: it goes before the frame's next pass */
static volatile LONG scan_drew;         /* it has had one: what the frame has set is gone */
static volatile LONG scan_covered;      /* no display paces it: the window is covered, or gone */
static int in_pieces;                   /* this frame is sent so */
static ID3D11Query *piece[PIECES];
static int piece_sent[PIECES];
static unsigned piece_at;
static struct { ID3D11ShaderResourceView *srv[1 + RR_SCAN_CMDS]; const Pipe *pipe; } scan_kept[RR_KEEPS];       /* what a picture's pass reads (round it, and its halves), held for as long as it may */
static ID3D11RenderTargetView *scan_rtv;        /* the back buffer's */
static ID3D11Buffer *scan_cb;

static void turn_take(void) { EnterCriticalSection(&turn); }
static void turn_give(void) { LeaveCriticalSection(&turn); }

/* the turn given, and had again once the beam's thread has had one if it waits; what the frame's passes all need set again if so */
static void turn_pass(void)
{
    turn_give();
    while (InterlockedCompareExchange(&scan_wants, 0, 0))
        SwitchToThread();
    turn_take();
    if (InterlockedExchange(&scan_drew, 0))
        frame_state(0);
}

/* piece k finished */
static void piece_wait(unsigned k)
{
    const uint64_t until = host_ticks_ns() + 10000000000ull;
    HRESULT hr;
    if (!piece_sent[k])
        return;
    while ((hr = ID3D11DeviceContext_GetData(ctx, (ID3D11Asynchronous *)piece[k], NULL, 0, D3D11_ASYNC_GETDATA_DONOTFLUSH)) == S_FALSE) {
        if (host_ticks_ns() > until)
            lost("the GPU's work (none finished in 10 seconds)", ID3D11Device_GetDeviceRemovedReason(dev));
        turn_give();
        Sleep(0);
        turn_take();
    }
    if (FAILED(hr) || FAILED(ID3D11Device_GetDeviceRemovedReason(dev)))
        lost("the GPU's work", ID3D11Device_GetDeviceRemovedReason(dev));
    piece_sent[k] = 0;
}

/* a pass of a frame that is sent in pieces: on its way, once there is room */
static void piece_end(void)
{
    const unsigned k = piece_at++ % PIECES;
    ID3D11DeviceContext_End(ctx, (ID3D11Asynchronous *)piece[k]);
    ID3D11DeviceContext_Flush(ctx);
    piece_sent[k] = 1;
    piece_wait(piece_at % PIECES);      /* the oldest */
    turn_pass();
}

/* the frame's passes run: the textures' (not when `again`, a frame being run
   again for reading: they are what they were), the window's when `window`
   (resolved into wres) and the other screens' and the picture's when `others` */
static void run_passes(const rr_frame *f, int ow, int oh, float aspect, int window, int others, int again, ID3D11Texture2D *wres)
{
    size_t i, p;
    for (p = 0; p < f->npasses; p++) {
        const rr_pass *ps = &f->passes[p];
        ID3D11RenderTargetView *rt;
        int kind, tw, th, layer = 0, vx, vy, vw, vh, sc = screen_at(ps), own = ps->target == RR_TARGET_SIDE && ps->depth_own ? (ps->depth_greater ? 2 : 1) : ps->depth_greater ? 3 : 0;
        Tex *to;
        const Pipe *last = NULL;
        UINT last_ref = 0x100;
        if (pass_out(ps, window, others, again))
            continue;
        if (in_pieces)
            piece_end();                /* the one before, and the frame's writes before the first */
        if (!pass_target(ps, ow, oh, wres != NULL, &kind, &tw, &th, &to)) {
            if (ps->count)
                fprintf(stderr, "rr: d3d11: a pass into no target (%u, texture %u, layer %u) left out\n", ps->target, ps->texture, ps->layer);
            continue;
        }
        /* nothing this pass draws into stays bound to be read */
        views_unbind();
        /* the view: the frame's units shown at their aspect, centred in this target; a
           window-sized target with no window and no RR_SIZE is the units themselves, filled */
        rr_view(ps->target == RR_TARGET_TEXTURE ? f->aspect : aspect, tw, th, &vx, &vy, &vw, &vh);
        if (kind == KIND_SCREEN) {
            ID3D11DepthStencilView *ds = screen_ds[sc].dsv;
            rt = screen_ms[sc].r ? screen_ms[sc].rtv[0] : screen_res[sc].rtv[0];     /* at one sample, drawn straight into */
            ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &rt, ds);
            ID3D11DeviceContext_ClearRenderTargetView(ctx, rt, ps->clear);
            if (own == 1 || own == 2)
                ID3D11DeviceContext_ClearDepthStencilView(ctx, ds, D3D11_CLEAR_DEPTH, ps->depth_clear, 0);
            else
                ID3D11DeviceContext_ClearDepthStencilView(ctx, ds, D3D11_CLEAR_DEPTH | D3D11_CLEAR_STENCIL, own == 3 ? 0.0f : 1.0f, 0);
        } else {
            layer = to->array ? (int)ps->layer : 0;
            rt = to->rtv[layer * to->levels];
            {
                ID3D11RenderTargetView *rts[RR_LIGHTS_AT_ONCE] = { rt };
                UINT n = 1;
                for (; kind == KIND_LIGHT && n < (UINT)lights_of(ps); n++) {
                    rts[n] = to[n].rtv[0];
                    to[n].fresh[0] = 0;         /* wholly drawn */
                }
                ID3D11DeviceContext_OMSetRenderTargets(ctx, n, rts, NULL);
            }
            /* kept, unless just made: then cleared */
            if (!ps->load || to->fresh[layer]) {
                FLOAT clear[4];
                memcpy(clear, ps->clear, sizeof clear);
                if (integer_kind(kind))
                    clear[1] = clear[2] = clear[3] = 0;
                ID3D11DeviceContext_ClearRenderTargetView(ctx, rt, clear);
            }
            to->fresh[layer] = 0;
        }
        /* what is seen only round the picture, where the picture fills the window: cleared and no more */
        for (i = ps->first; i < ps->first + ps->count && !(ps->round && vx <= 0 && vy <= 0 && vx + vw >= tw && vy + vh >= th); i++) {
            const rr_cmd *c = &f->cmds[i];
            const Pipe *pl = pipe_of(c, kind, kind == KIND_SCREEN ? pass_n(ps) : 1, own);
            D3D11_VIEWPORT vp;
            D3D11_RECT sr;
            ID3D11ShaderResourceView *v[SLOTS];
            int view = c->space == RR_SPACE_VIEW, k;
            if (!pl || !c->vertices || !c->instances)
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
            for (k = 0; k < SLOTS; k++)
                v[k] = slot_tex(c->tex[k], k)->srv;
            if (pl != last || c->ref != last_ref) {
                ID3D11DeviceContext_VSSetShader(ctx, pl->vs, NULL, 0);
                ID3D11DeviceContext_PSSetShader(ctx, pl->ps, NULL, 0);
                ID3D11DeviceContext_OMSetBlendState(ctx, pl->bs, NULL, 0xFFFFFFFFu);
                ID3D11DeviceContext_RSSetState(ctx, pl->rs);
                ID3D11DeviceContext_OMSetDepthStencilState(ctx, pl->ds, c->ref);
                last = pl;
                last_ref = c->ref;
            }
            views_bind(v);
            uniform_bind(c->uniform);
            ID3D11DeviceContext_RSSetViewports(ctx, 1, &vp);
            ID3D11DeviceContext_RSSetScissorRects(ctx, 1, &sr);
            ID3D11DeviceContext_DrawInstanced(ctx, c->vertices, c->instances, 0, 0);
        }
        if (kind == KIND_SCREEN) {
            /* resolved into its texture, or the window's into the back buffer (or the texture read back); at one sample it
               was drawn into its texture (the window's copied) */
            ID3D11Texture2D *dres = sc == 3 ? wres : screen_res[sc].r;
            if (!screen_ms[sc].r)
                continue;
            if (screen_samp[sc] > 1)
                ID3D11DeviceContext_ResolveSubresource(ctx, (ID3D11Resource *)dres, 0, (ID3D11Resource *)screen_ms[sc].r, 0, sc == 3 ? window_format() : COLOUR);
            else
                ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)dres, (ID3D11Resource *)screen_ms[sc].r);
            continue;
        }
        if (ps->target == RR_TARGET_TEXTURE && ps->mips && to->levels > 1 && !integer_kind(kind)) {
            /* its smaller levels (that layer's), each the mean of the one before (the renderer's own program); the level
               drawn into is bound before the one read, so the two are never bound together the other way round */
            rr_cmd mc;
            const Pipe *pl;
            int lv, w = to->w, h = to->h;
            size_t base = mip_at;       /* this pass's blocks (mip_blocks_of), whatever it leaves undone */
            mip_at += (size_t)(to->levels - 1);
            memset(&mc, 0, sizeof mc);
            mc.program = to->array ? RR_MIPS_LAYER : RR_MIPS;
            pl = pipe_of(&mc, KIND_COLOUR, 1, 0);
            if (pl) {
                ID3D11DeviceContext_VSSetShader(ctx, pl->vs, NULL, 0);
                ID3D11DeviceContext_PSSetShader(ctx, pl->ps, NULL, 0);
                ID3D11DeviceContext_OMSetBlendState(ctx, pl->bs, NULL, 0xFFFFFFFFu);
                ID3D11DeviceContext_RSSetState(ctx, pl->rs);
                ID3D11DeviceContext_OMSetDepthStencilState(ctx, pl->ds, 0);
            }
            for (lv = 1; pl && lv < to->levels; lv++) {
                ID3D11ShaderResourceView *v[SLOTS];
                D3D11_VIEWPORT vp;
                D3D11_RECT sr;
                int k;
                w = w > 1 ? w / 2 : 1;
                h = h > 1 ? h / 2 : 1;
                vp.TopLeftX = vp.TopLeftY = 0;
                vp.Width = (FLOAT)w;
                vp.Height = (FLOAT)h;
                vp.MinDepth = 0;
                vp.MaxDepth = 1;
                sr.left = sr.top = 0;
                sr.right = w;
                sr.bottom = h;
                views_unbind();
                ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &to->rtv[layer * to->levels + lv], NULL);
                v[0] = tex_level(to, lv - 1, layer);
                for (k = 1; k < SLOTS; k++)
                    v[k] = (k >= 9 || k < 3 ? &none_colour : k >= 6 ? &none_array : &none_index)->srv;
                if (!v[0])
                    break;              /* no view of the level: the smaller levels left as they were */
                views_bind(v);
                uniform_bind(f->nuniforms + base + (size_t)(lv - 1));
                ID3D11DeviceContext_RSSetViewports(ctx, 1, &vp);
                ID3D11DeviceContext_RSSetScissorRects(ctx, 1, &sr);
                ID3D11DeviceContext_DrawInstanced(ctx, 6, 1, 0, 0);
            }
        }
    }
    /* the targets let go of, so the next frame's writes and reads of them are free */
    views_unbind();
    ID3D11DeviceContext_OMSetRenderTargets(ctx, 0, NULL, NULL);
}

/* the swap chain's buffers of the window's size, and of floats or not: 1 if they are now */
static int swapchain_fit(int w, int h, int wide)
{
    HRESULT hr;
    if (w == sc_w && h == sc_h && wide == sc_wide)
        return 1;
    if (scan_rtv)
        ID3D11RenderTargetView_Release(scan_rtv);
    scan_rtv = NULL;
    if (sc_img)
        ID3D11Texture2D_Release(sc_img);
    sc_img = NULL;
    ID3D11DeviceContext_Flush(ctx);
    hr = swapchain_size(w, h, wide);
    if (removed(hr))
        lost("IDXGISwapChain1_ResizeBuffers", hr);
    /* the buffer again, made at the new size or kept at the old */
    swapchain_buffer();
    if (FAILED(hr)) {
        fprintf(stderr, "rr: d3d11: the window's buffers could not be made %d x %d (0x%08lx)\n", w, h, (unsigned long)hr);
        return 0;
    }
    sc_w = w;
    sc_h = h;
    return 1;
}

static void latency_set(UINT n)
{
    IDXGISwapChain2 *s2 = NULL;
    if (sc_flags && SUCCEEDED(IDXGISwapChain1_QueryInterface(swapchain, &IID_IDXGISwapChain2, (void **)&s2))) {
        IDXGISwapChain2_SetMaximumFrameLatency(s2, n);
        IDXGISwapChain2_Release(s2);
    }
}

static int scan_finished(uint64_t mark) { (void)mark; return 1; }       /* a frame is given once it is */

/* one refresh drawn and handed on: 0 if there is nowhere to show it. With the turn */
static int scan_refresh(rr_scan_picture *now, rr_scan_picture *was, float from, float till, int w, int h)
{
    static const rr_glow plain = { 0, 0, 1.0f, 1.0f, 0 };
    const int k = (int)(now - rr_scan.keep), before = (int)(was - rr_scan.keep);
    const Pipe *pl = scan_kept[k].pipe;
    D3D11_VIEWPORT vp = { 0, 0, (FLOAT)w, (FLOAT)h, 0, 1 };
    D3D11_RECT sr = { 0, 0, w, h };
    HRESULT hr;
    int d, i;
    if (!swapchain_fit(w, h, now->glow.wide && !sc_no_wide) || !sc_img || !pl)
        return 0;
    if (!sc_wide)
        now->glow = plain;              /* the window could not be made so */
    if (!scan_rtv && FAILED(ID3D11Device_CreateRenderTargetView(dev, (ID3D11Resource *)sc_img, NULL, &scan_rtv)))
        return 0;
    views_unbind();
    ID3D11DeviceContext_VSSetSamplers(ctx, 2, SLOTS, samplers);
    ID3D11DeviceContext_PSSetSamplers(ctx, 2, SLOTS, samplers);
    ID3D11DeviceContext_IASetInputLayout(ctx, NULL);
    ID3D11DeviceContext_IASetPrimitiveTopology(ctx, D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ID3D11DeviceContext_VSSetConstantBuffers(ctx, 0, 1, &scan_cb);
    ID3D11DeviceContext_PSSetConstantBuffers(ctx, 0, 1, &scan_cb);
    ID3D11DeviceContext_OMSetRenderTargets(ctx, 1, &scan_rtv, NULL);
    ID3D11DeviceContext_ClearRenderTargetView(ctx, scan_rtv, now->clear);
    ID3D11DeviceContext_VSSetShader(ctx, pl->vs, NULL, 0);
    ID3D11DeviceContext_PSSetShader(ctx, pl->ps, NULL, 0);
    ID3D11DeviceContext_OMSetBlendState(ctx, pl->bs, NULL, 0xFFFFFFFFu);
    ID3D11DeviceContext_RSSetState(ctx, pl->rs);
    ID3D11DeviceContext_OMSetDepthStencilState(ctx, pl->ds, 0);
    ID3D11DeviceContext_RSSetViewports(ctx, 1, &vp);
    ID3D11DeviceContext_RSSetScissorRects(ctx, 1, &sr);
    for (d = 0; d < now->count; d++) {
        const rr_uniform u = rr_scan_uniform(now, d, w, h, 0, from, till);
        ID3D11ShaderResourceView *v[SLOTS];
        D3D11_MAPPED_SUBRESOURCE m;
        for (i = 0; i < SLOTS; i++)
            v[i] = (i >= 9 || i < 3 ? &none_colour : i >= 6 ? &none_array : &none_index)->srv;
        if (scan_kept[k].srv[0])
            v[0] = scan_kept[k].srv[0];
        v[9] = scan_kept[before].srv[1 + d];
        v[10] = scan_kept[k].srv[1 + d];
        views_bind(v);
        hr = ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)scan_cb, 0, D3D11_MAP_WRITE_DISCARD, 0, &m);
        if (FAILED(hr))
            lost("a constant buffer's Map", hr);
        memcpy(m.pData, &u, sizeof u);
        ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)scan_cb, 0);
        ID3D11DeviceContext_Draw(ctx, now->cmds[d].vertices, 0);
    }
    views_unbind();
    ID3D11DeviceContext_OMSetRenderTargets(ctx, 0, NULL, NULL);
    InterlockedExchange(&scan_drew, 1);
    hr = IDXGISwapChain1_Present(swapchain, 1, 0);
    if (removed(hr))
        lost("IDXGISwapChain1_Present", hr);
    rr_scan_shown(now, was);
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
        int w = 0, h = 0, shown = 0;
        const int is = rr_scan_next(scan_finished, &now, &was, &from, &till);
        if (!is)
            return;
        host_window_pixels(&w, &h);
        if (w >= 1 && h >= 1) {
            WaitForSingleObjectEx(sc_waitable, 1000, TRUE);
            InterlockedExchange(&scan_wants, 1);
            turn_take();
            InterlockedExchange(&scan_wants, 0);
            shown = scan_refresh(now, was, from, till, w, h);
            turn_give();
        }
        InterlockedExchange(&scan_covered, !shown);
        if (!shown)
            host_sleep_ms(rr_scan_rest_ms());   /* no display paces it */
    }
}

/* the swap chain is the render thread's again */
static void scan_stop(void)
{
    if (!rr_scan_on())
        return;
    rr_scan_stop();
    {   /* both have been shown: one waits again */
        int n;
        for (n = SC_LATENCY; n < SCAN_LATENCY; n++)
            WaitForSingleObjectEx(sc_waitable, 100, TRUE);
        latency_set(SC_LATENCY);
    }
}

/* what a pass that is to be run at every refresh needs: 0, it cannot be */
static int scan_start(void)
{
    D3D11_BUFFER_DESC b;
    D3D11_QUERY_DESC q;
    int k;
    if (!sc_waitable)
        return 0;                       /* Present would wait for the display itself, with the frame's thread behind it */
    if (rr_scan_on())
        return 1;
    memset(&b, 0, sizeof b);
    b.ByteWidth = 256;
    b.Usage = D3D11_USAGE_DYNAMIC;
    b.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    b.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    memset(&q, 0, sizeof q);
    q.Query = D3D11_QUERY_EVENT;
    if (!scan_cb && FAILED(ID3D11Device_CreateBuffer(dev, &b, NULL, &scan_cb)))
        return 0;
    for (k = 0; k < PIECES; k++)
        if (!piece[k] && FAILED(ID3D11Device_CreateQuery(dev, &q, &piece[k])))
            return 0;
    return 1;
}

static void scan_hold(ID3D11ShaderResourceView **at, ID3D11ShaderResourceView *v)
{
    if (v)
        ID3D11ShaderResourceView_AddRef(v);
    if (*at)
        ID3D11ShaderResourceView_Release(*at);
    *at = v;
}

/* a picture's pass for the beam's thread, its drawing finished */
static void scan_give(const rr_frame *f, const rr_pass *ps, float aspect, rr_glow glow)
{
    const rr_cmd *c = &f->cmds[ps->first];
    size_t i;
    scan_hold(&scan_kept[ps->keep].srv[0], c->tex[0] ? slot_tex(c->tex[0], 0)->srv : NULL);
    for (i = 0; i < ps->count; i++)
        scan_hold(&scan_kept[ps->keep].srv[1 + i], slot_tex(c[i].tex[10], 10)->srv);
    scan_kept[ps->keep].pipe = pipe_of(c, KIND_COLOUR, 1, 0);
    if (!rr_scan_on())
        latency_set(SCAN_LATENCY);
    rr_scan_give(f, ps, aspect, glow, 0, scan_thread);
}

static int frame_draw(rr_frame *f, const rr_pass *beam);
int rr_draw(rr_frame *f)
{
    const rr_pass *beam = swapchain && !f->try_w ? rr_scan_pass(f) : NULL;
    int paced;
    if (!turn_made) {
        InitializeCriticalSection(&turn);
        turn_made = 1;
    }
    if (beam) {
        int w = 0, h = 0;
        host_window_pixels(&w, &h);
        if (w < 1 || h < 1 || !scan_start())
            beam = NULL;                /* minimised */
    }
    if (beam)
        rr_scan_room(beam->keep);       /* the context keeps a refresh before what is sent after it */
    else
        scan_stop();
    in_pieces = beam != NULL;
    turn_take();
    InterlockedExchange(&scan_drew, 0);
    paced = frame_draw(f, beam);
    turn_give();
    in_pieces = 0;
    if (beam)
        paced = rr_scan_wait(beam->refreshes) * !InterlockedCompareExchange(&scan_covered, 0, 0);
    return paced;
}

/* with the turn */
static int frame_draw(rr_frame *f, const rr_pass *beam)
{
    size_t i, p, mips;
    uint64_t from;
    const int shown = swapchain && !f->try_w;       /* for the window; else with none, or only tried */
    int ow = f->width, oh = f->height, paced = 0, show = 0, others, sink, window;
    float aspect = f->aspect;
    rr_glow glow = rr_glow_of(f, shown, 1), plain = glow;

    if (!swapchain && done_ended[done_at % INFLIGHT])
        wait_gpu(done[done_at % INFLIGHT]);
    frame_no++;
    for (i = 0; i < f->nshaders; i++) {
        /* compiled (or found kept) as it arrives; its source let go */
        uint32_t id = f->shaders[i].id;
        if (id && id < MAX_SHADERS) {
            Code c;
            char what[48];
            snprintf(what, sizeof what, "game shader %u", id);
            if (game_ps[id])
                ID3D11PixelShader_Release(game_ps[id]);
            game_ps[id] = NULL;
            if (compile((const char *)f->shaders[i].code, f->shaders[i].size, "ps_5_0", what, &c)) {
                if (FAILED(ID3D11Device_CreatePixelShader(dev, c.code, c.size, NULL, &game_ps[id])))
                    fprintf(stderr, "rr: d3d11: %s could not be made\n", what);
                free(c.code);
            }
        } else {
            fprintf(stderr, "rr: d3d11: shader %u past the most\n", id);
        }
        free((void *)f->shaders[i].code);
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
                show = swapchain_fit(ww, wh, glow.wide);
                if (sc_waitable)
                    WaitForSingleObjectEx(sc_waitable, 1000, TRUE);     /* until the swap chain can take the picture */
                if (!sc_img || sc_w != ww || sc_h != wh)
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
        tex_make(&draw_tex, COLOUR, ow, oh, 1, 0);
    else if (!sink && draw_tex.r)
        tex_free(&draw_tex);
    window = show || sink;
    others = window || beam || has_picture(f);      /* an interlaced picture builds up: its passes but the window's always run */
    rr_lights_fit(f, aspect, ow, oh);
    targets_fit(f, ow, oh, window, others, 0);
    make_textures(f);

    /* the words and the uniforms, each block given its target's size and samples; past the frame's blocks, one for
       each level the mips make */
    words_put(f->data, f->data_words);
    mips = 0;
    for (p = 0; p < f->npasses; p++) {
        const rr_pass *ps = &f->passes[p];
        Tex *to;
        int kind, tw, th;
        if (ps->target == RR_TARGET_TEXTURE && ps->mips && pass_target(ps, ow, oh, 0, &kind, &tw, &th, &to) && to->levels > 1)
            mips += (size_t)(to->levels - 1);
    }
    ublocks_fit(f->nuniforms + mips + 1);
    if (f->nuniforms)
        memcpy(ublocks, f->uniforms, f->nuniforms * 256);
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
            memcpy(ublocks + (size_t)f->cmds[i].uniform * 256, &u, sizeof u);
        }
    }
    mip_blocks_of(f, ow, oh);           /* at most `mips` */
    mip_at = 0;
    frame_state(f->nuniforms + mips + 1);

    from = host_ticks_ns();
    put_texops(f);
    run_passes(f, ow, oh, aspect, window, others, 0, show ? sc_img : sink ? draw_tex.r : NULL);
    if (show) {
        HRESULT hr = IDXGISwapChain1_Present(swapchain, 1, 0);
        if (removed(hr))
            lost("IDXGISwapChain1_Present", hr);
        if (FAILED(hr))
            fprintf(stderr, "rr: d3d11: the picture could not be shown (0x%08lx)\n", (unsigned long)hr);
        else {
            paced = hr != DXGI_STATUS_OCCLUDED;     /* a covered window paces nothing: the loop asks once an update */
            present_watch(f->update, f->between);
        }
    }
    if (beam) {                 /* all of it finished, and the beam's */
        unsigned k;
        piece_end();
        for (k = 0; k < PIECES; k++)
            piece_wait(k);
        scan_give(f, beam, aspect, glow);
    }
    ID3D11DeviceContext_End(ctx, (ID3D11Asynchronous *)done[done_at % INFLIGHT]);
    done_ended[done_at++ % INFLIGHT] = 1;
    if (!show)
        ID3D11DeviceContext_Flush(ctx);     /* nothing shown: the work sent now, as a present would have sent it */
    if (f->try_w) {
        wait_gpu(done[(done_at - 1) % INFLIGHT]);
        f->try_ms = (double)(host_ticks_ns() - from) / 1e6;     /* the frame before it was waited for as well */
    }
    {
        HRESULT why = ID3D11Device_GetDeviceRemovedReason(dev);
        if (FAILED(why))
            lost("the GPU's work", why);
    }
    ever = 1;
    last_w = ow;
    last_h = oh;
    last_aspect = aspect;
    last_frame = f;
    return paced;
}

int rr_read(uint32_t *argb, int *w, int *h)
{
    *w = last_w;
    *h = last_h;
    if (!ever || !last_frame || !has_window(last_frame))
        return 0;
    if (argb) {
        D3D11_TEXTURE2D_DESC d;
        D3D11_MAPPED_SUBRESOURCE m;
        ID3D11Texture2D *staging = NULL;
        Tex img;
        HRESULT hr;
        int y, pic = has_picture(last_frame);
        /* the last frame's passes again (its words and uniforms are as it left them), the window's into a texture of the
           window's size; of an interlaced picture only the window's, the picture being that frame's */
        turn_take();
        win_wide = 0;
        targets_fit(last_frame, last_w, last_h, 1, !pic, 1);
        memset(&img, 0, sizeof img);
        tex_make(&img, COLOUR, last_w, last_h, 1, 0);
        mip_at = 0;
        frame_state(0);
        run_passes(last_frame, last_w, last_h, last_aspect, 1, !pic, 1, img.r);
        memset(&d, 0, sizeof d);
        d.Width = (UINT)last_w;
        d.Height = (UINT)last_h;
        d.MipLevels = d.ArraySize = 1;
        d.Format = COLOUR;
        d.SampleDesc.Count = 1;
        d.Usage = D3D11_USAGE_STAGING;
        d.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (FAILED(ID3D11Device_CreateTexture2D(dev, &d, NULL, &staging))) {
            fprintf(stderr, "rr: d3d11: a texture to read %d x %d into could not be made\n", last_w, last_h);
            exit(70);
        }
        ID3D11DeviceContext_CopyResource(ctx, (ID3D11Resource *)staging, (ID3D11Resource *)img.r);
        hr = ID3D11DeviceContext_Map(ctx, (ID3D11Resource *)staging, 0, D3D11_MAP_READ, 0, &m);
        if (FAILED(hr))
            lost("the picture's Map", hr);
        /* BGRA bytes are 0xAARRGGBB words */
        for (y = 0; y < last_h; y++)
            memcpy(argb + (size_t)y * last_w, (const char *)m.pData + (size_t)y * m.RowPitch, (size_t)last_w * 4);
        ID3D11DeviceContext_Unmap(ctx, (ID3D11Resource *)staging, 0);
        ID3D11Texture2D_Release(staging);
        tex_free(&img);
        turn_give();
    }
    return 1;
}

void rr_close(void)
{
    size_t i;
    int k;
    rr_scan_close();
    for (k = 0; k < RR_KEEPS; k++)
        for (i = 0; i < 1 + RR_SCAN_CMDS; i++)
            scan_hold(&scan_kept[k].srv[i], NULL);
    memset(scan_kept, 0, sizeof scan_kept);
    for (k = 0; k < PIECES; k++) {
        if (piece[k])
            ID3D11Query_Release(piece[k]);
        piece[k] = NULL;
        piece_sent[k] = 0;
    }
    if (scan_rtv)
        ID3D11RenderTargetView_Release(scan_rtv);
    scan_rtv = NULL;
    if (scan_cb)
        ID3D11Buffer_Release(scan_cb);
    scan_cb = NULL;
    if (ctx) {
        ID3D11DeviceContext_ClearState(ctx);
        ID3D11DeviceContext_Flush(ctx);
    }
    for (i = 0; i < cap_pipes; i++)
        if (pipes[i].used)
            pipe_free(pipes[i].p);
    free(pipes);
    pipes = NULL;
    cap_pipes = npipes = 0;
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
        if (game_ps[k])
            ID3D11PixelShader_Release(game_ps[k]);
        game_ps[k] = NULL;
    }
    for (k = 0; k < RR_PROGRAMS; k++) {
        if (prog_vs[k])
            ID3D11VertexShader_Release(prog_vs[k]);
        if (prog_ps[k])
            ID3D11PixelShader_Release(prog_ps[k]);
        prog_vs[k] = NULL;
        prog_ps[k] = NULL;
    }
    for (k = 0; k < SLOTS; k++) {
        if (samplers[k])
            ID3D11SamplerState_Release(samplers[k]);
        samplers[k] = NULL;
    }
    if (dbuf_srv)
        ID3D11ShaderResourceView_Release(dbuf_srv);
    if (dbuf)
        ID3D11Buffer_Release(dbuf);
    if (ubuf)
        ID3D11Buffer_Release(ubuf);
    if (ucb)
        ID3D11Buffer_Release(ucb);
    for (k = 0; k < INFLIGHT; k++) {
        if (done[k])
            ID3D11Query_Release(done[k]);
        done[k] = NULL;
        done_ended[k] = 0;
    }
    done_at = 0;
    dbuf_srv = NULL;
    dbuf = ubuf = ucb = NULL;
    dbuf_size = ubuf_size = 0;
    free(ublocks);
    ublocks = NULL;
    ublocks_cap = 0;
    free(zeros);
    zeros = NULL;
    zeros_size = 0;
    if (sc_img)
        ID3D11Texture2D_Release(sc_img);
    sc_img = NULL;
    if (sc_waitable)
        CloseHandle(sc_waitable);
    sc_waitable = NULL;
    if (swapchain)
        IDXGISwapChain1_Release(swapchain);
    swapchain = NULL;
    if (factory)
        IDXGIFactory2_Release(factory);
    factory = NULL;
    if (ctx1)
        ID3D11DeviceContext1_Release(ctx1);
    ctx1 = NULL;
    if (ctx)
        ID3D11DeviceContext_Release(ctx);
    ctx = NULL;
    if (dev)
        ID3D11Device_Release(dev);
    dev = NULL;
    /* the compiler stays loaded: a later rr_open finds it so */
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
    memset(screen_own, 0, sizeof screen_own);
    memset(screen_sized, 0, sizeof screen_sized);
    memset(bound, 0, sizeof bound);
    pass_samples = samples_have = draw_all = offsets = 0;
    memset(&draw_tex, 0, sizeof draw_tex);
    sc_w = sc_h = 0;
    sc_flags = 0;
    sc_wide = sc_no_wide = win_wide = screen_wide = 0;
    last_w = last_h = ever = 0;
    picture_used = 0;
    last_frame = NULL;
    last_aspect = 0;
    mip_at = 0;
    frame_no = 0;
}
