/*
 * rr_metal.m: the renderer (rr.h) on Metal (macOS, iOS). The frame's
 * textures are Metal textures; its words and uniforms are copied into two
 * buffers; each pass is a render encoder, its draws instanced draws with no
 * vertex buffers. Pipelines and depth-stencil states are made when first
 * used and kept (a failure too), found by hashing. The programs are MSL
 * (rr_msl.h), compiled at start-up; a game's shaders are MSL too, compiled
 * when loaded. The multisampled targets are never kept past their pass, so
 * they take no memory where the GPU can do without (memoryless). The window
 * pass resolves straight into the drawable. Two frames are in flight (6.23), three on macOS:
 * each has its own buffers (FRAMES), and a texture write is a blit from the
 * frame's own upload buffer, in order on the GPU, never a write from the CPU
 * into a texture the frame before may still be reading. A frame read back
 * (rr_read) is run again: the backend keeps a reference to the last frame it
 * ran, and its passes but the textures' are encoded again, the window's into
 * a texture.
 */
#import <Metal/Metal.h>
#import <QuartzCore/QuartzCore.h>
#include <TargetConditionals.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rr.h"
#include "rr_window.h"
#include "rr_scan.h"
#include "rr_msl.h"
#include "host.h"
#include "../../engine/shaders/programs.h"

CAMetalLayer *host_metal_layer(void);
void host_metal_layer_fit(int *w, int *h);
void host_metal_layer_wide(int on);
__attribute__((weak)) CAMetalLayer *host_metal_layer(void) { return nil; }
__attribute__((weak)) void host_metal_layer_fit(int *w, int *h) { *w = *h = 0; }
__attribute__((weak)) void host_metal_layer_wide(int on) { (void)on; }

typedef struct { const void *vs; size_t vs_size; const void *fs; size_t fs_size; } Program;
static const Program programs[RR_PROGRAMS] = { RR_PROGRAM_TABLE };

#define MAX_TEXTURES 16384
#define MAX_SHADERS 256
#define DEPTH_FORMAT MTLPixelFormatDepth32Float_Stencil8
#define UNUSED_FRAMES 120               /* an extra target unused this many frames is let go */
/* frames in flight, each with its own buffers (6.23): on macOS as many as the layer has drawables at most (drawables_now) */
#if TARGET_OS_IPHONE
#define FRAMES 2
#else
#define FRAMES 3
#endif

/* what a pass draws into: the multisampled screens (the window's too) with depth
   and stencil, an 8-bit or 32-bit integer texture, or a colour texture or the picture */
enum { KIND_SCREEN, KIND_INDEX, KIND_INDEX32, KIND_COLOUR, KIND_LIGHT, KINDS };   /* KIND_LIGHT: a light target */

static id<MTLDevice> dev;
static id<MTLCommandQueue> queue;
static dispatch_semaphore_t inflight;
static id<MTLFunction> vfn[RR_PROGRAMS], ffn[RR_PROGRAMS], game_fns[MAX_SHADERS];
static id<MTLTexture> tex[MAX_TEXTURES];
static uint8_t tex_format[MAX_TEXTURES];
static uint8_t *tex_fresh[MAX_TEXTURES];        /* each layer: not drawn into yet */
static id<MTLTexture> none_colour, none_index, none_array;
/* the screens by index: 0 the frame, 1 and 2 the extra targets (resolved into screen_res), 3 the window (into the
   drawable), 4 and on the side targets (RR_SIDES, resolved into screen_res, or drawn into it at one sample) */
#define SCREENS (4 + RR_SIDES)
static id<MTLTexture> screen_ms[SCREENS], screen_ds[SCREENS], screen_res[SCREENS], picture, read_tex;
static int screen_samples[SCREENS];     /* the samples a side target was made with */
static int screen_sized[SCREENS];       /* a side target made at a size of its own (rr_pass.width), not the window's */
static int draw_all;                    /* RR_DRAW, read at rr_open: with no window, the window's pass is run too, into draw_tex */
static id<MTLTexture> draw_tex;
static int pass_samples, samples_have;  /* the screens' samples a pixel; the counts the device has (a bit each) */
static int picture_fresh, memoryless;
static int windowed;                    /* drawn for a window's layer, not headless */
static int trying;                      /* the frame being drawn is only tried (rr_frame.try_w): none of it is for the window */
static id<MTLTexture> light[RR_LIGHTS];
static uint8_t light_fresh[RR_LIGHTS];  /* not drawn into yet */
static uint64_t screen_used[SCREENS], light_used[RR_LIGHTS], picture_used, frame_no;
static const rr_frame *last_frame;      /* the last frame run, for rr_read: its owner leaves it whole until a later one is run */
static float last_aspect;
static id<MTLBuffer> ubufs[FRAMES], dbufs[FRAMES], sbufs[FRAMES], rbuf;
static id<MTLBuffer> ubuf, dbuf;        /* the last frame's: its uniforms and words, which a read of it uses too */
static id<MTLSamplerState> sampler, filtered, bordered;   /* at texels; filtered repeating; filtered, transparent outside */
static int last_w, last_h, ever;

/* pipelines by program (and game shader), blend and pass kind; depth-stencil
   states by their settings: hashed, a failure kept as NSNull */
static NSMutableDictionary *pipes, *dss;

static id<MTLFunction> function_of(const char *src, const char *what)
{
    NSError *err = nil;
    NSString *s = [NSString stringWithUTF8String:src];
    id<MTLLibrary> lib = s ? [dev newLibraryWithSource:s options:nil error:&err] : nil;
    id<MTLFunction> fn = lib ? [lib newFunctionWithName:@"main0"] : nil;
    if (!fn)
        fprintf(stderr, "rr: metal: %s: %s\n", what, err ? [[err description] UTF8String] : "no main0");
    return fn;
}

static void pipes_ready(uint32_t shader);
int rr_open(void)
{
    @autoreleasepool {
        CAMetalLayer *ml;
        int k;
        /* first, so that rr_close can let go of whatever is made if a later step fails */
        inflight = dispatch_semaphore_create(FRAMES);
        dev = MTLCreateSystemDefaultDevice();
        if (!dev) {
            rr_close();
            return 0;
        }
        queue = [dev newCommandQueue];
        pipes = [NSMutableDictionary new];
        dss = [NSMutableDictionary new];
        /* memoryless targets on Apple's own GPUs */
        memoryless = 0;
        if (@available(macOS 11.0, iOS 13.0, *))
            memoryless = [dev supportsFamily:MTLGPUFamilyApple1];
        {
            const char *e = getenv("RR_DRAW");
            draw_all = e && *e && strcmp(e, "0");
        }
        /* the samples the screens have: 4 where the device has them (8 doubles the bandwidth of every window-sized target on a GPU that keeps its samples in memory), else fewer */
        samples_have = 1;
        for (k = 2; k <= 16; k *= 2)
            if ([dev supportsTextureSampleCount:(NSUInteger)k])
                samples_have |= k;
        pass_samples = samples_have & 4 ? 4 : samples_have & 2 ? 2 : 1;
        for (k = 0; k < RR_PROGRAMS; k++) {
            vfn[k] = function_of((const char *)programs[k].vs, "a program's vertex stage");
            ffn[k] = function_of((const char *)programs[k].fs, "a program's fragment stage");
            if (!vfn[k] || !ffn[k]) {
                rr_close();
                return 0;
            }
        }
        {
            MTLSamplerDescriptor *sd = [MTLSamplerDescriptor new];
            sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterNearest;
            sd.sAddressMode = sd.tAddressMode = MTLSamplerAddressModeClampToEdge;
            sampler = [dev newSamplerStateWithDescriptor:sd];
            sd = [MTLSamplerDescriptor new];
            sd.minFilter = sd.magFilter = MTLSamplerMinMagFilterLinear;
            sd.mipFilter = MTLSamplerMipFilterLinear;
            sd.maxAnisotropy = 16;
            sd.sAddressMode = sd.tAddressMode = MTLSamplerAddressModeRepeat;
            filtered = [dev newSamplerStateWithDescriptor:sd];
            sd.sAddressMode = sd.tAddressMode = MTLSamplerAddressModeClampToZero;   /* (0, 0, 0, 0) outside: it has alpha */
            bordered = [dev newSamplerStateWithDescriptor:sd];
        }
        {
            MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:1 height:1 mipmapped:NO];
            static const uint32_t zero = 0;
            none_colour = [dev newTextureWithDescriptor:td];
            [none_colour replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:&zero bytesPerRow:4];
            td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatR8Uint width:1 height:1 mipmapped:NO];
            none_index = [dev newTextureWithDescriptor:td];
            [none_index replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 withBytes:&zero bytesPerRow:1];
            td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm width:1 height:1 mipmapped:NO];
            td.textureType = MTLTextureType2DArray;
            td.arrayLength = 1;
            none_array = [dev newTextureWithDescriptor:td];
            [none_array replaceRegion:MTLRegionMake2D(0, 0, 1, 1) mipmapLevel:0 slice:0 withBytes:&zero bytesPerRow:4 bytesPerImage:4];
        }
        ml = host_metal_layer();
        windowed = ml != nil;
        if (ml) {
            [ml setDevice:dev];
            [ml setMaximumDrawableCount:3];
            pipes_ready(0);
        }
    }
    return 1;
}

/* The beam's own (rr_scan.h): what its pictures' passes read, held for as long as they may, and the pipeline, for a plain window or
   one of floats. It has a queue of its own: Metal gives none a priority, but Apple's GPUs take up a waiting command buffer between
   two passes of another, and one in a second queue the soonest (an iPhone 15 Pro Max with twice as much to draw as it has time for: done
   within 3 ms of being handed over, 99 in 100, and within 11 in the pictures' own queue). It shares no texture with what is being
   drawn. Three drawables, always: a picture waits behind the one on screen. */
static id<MTLCommandQueue> scan_queue;
static _Atomic uint64_t scan_past;      /* the last refresh (rr_scan_shown) that the GPU has finished */
static host_mutex *scan_lock;           /* with it, for the render thread to wait for one */
static host_cond *scan_moved;
static struct { id<MTLTexture> round, half[RR_SCAN_CMDS]; id<MTLRenderPipelineState> pipe; } scan_kept[RR_KEEPS];
static id<MTLDepthStencilState> scan_ds;
static _Atomic uint64_t gpu_past;       /* the last frame (frame_no) that the GPU has finished */

static void spares_let_go(uint64_t before);
void rr_close(void)
{
    int k;
    if (!inflight)
        return;
    rr_scan_close();
    for (k = 0; k < RR_KEEPS; k++)
        scan_kept[k].round = scan_kept[k].half[0] = scan_kept[k].half[1] = nil, scan_kept[k].pipe = nil;
    scan_ds = nil;
    scan_queue = nil;
    atomic_store(&gpu_past, 0);
    atomic_store(&scan_past, 0);
    for (k = 0; k < FRAMES; k++)
        dispatch_semaphore_wait(inflight, DISPATCH_TIME_FOREVER);
    for (k = 0; k < MAX_TEXTURES; k++) {
        tex[k] = nil;
        free(tex_fresh[k]);
        tex_fresh[k] = NULL;
    }
    for (k = 0; k < SCREENS; k++)
        screen_ms[k] = screen_ds[k] = screen_res[k] = nil;
    for (k = 0; k < RR_LIGHTS; k++)
        light[k] = nil;
    for (k = 0; k < MAX_SHADERS; k++)
        game_fns[k] = nil;
    for (k = 0; k < RR_PROGRAMS; k++)
        vfn[k] = ffn[k] = nil;
    spares_let_go(UINT64_MAX);
    picture = read_tex = draw_tex = nil;
    none_colour = none_index = none_array = nil;
    ubuf = dbuf = rbuf = nil;
    for (k = 0; k < FRAMES; k++)
        ubufs[k] = dbufs[k] = sbufs[k] = nil;
    pipes = dss = nil;
    sampler = filtered = bordered = nil;
    queue = nil;
    dev = nil;
    ever = 0;
    /* everything as before the first rr_open, so another opens soundly */
    memset(tex_format, 0, sizeof tex_format);
    memset(screen_used, 0, sizeof screen_used);
    memset(light_used, 0, sizeof light_used);
    memset(screen_samples, 0, sizeof screen_samples);
    pass_samples = samples_have = draw_all = 0;
    picture_fresh = memoryless = windowed = 0;
    picture_used = 0;
    last_frame = NULL;
    last_aspect = 0;
    frame_no = 0;
    last_w = last_h = 0;
    for (k = 0; k < FRAMES; k++)
        dispatch_semaphore_signal(inflight);     /* as made: libdispatch lets none go below its first count */
    inflight = nil;
}

const char *rr_name(void) { return "metal"; }
int rr_depth_own(void) { return 1; }      /* Depth32Float is the frame's depth already */
int rr_shifts(void) { return 1; }
int rr_depth_float(void) { return 1; }    /* Depth32Float_Stencil8 */
int rr_samples(void) { return pass_samples ? pass_samples : 4; }
int rr_samples_at_most(int n)
{
    int c;
    for (c = 16; c > 1; c /= 2)
        if (c <= n && (samples_have & c))
            return c;
    return 1;
}
/* a game's shaders compiled as it was built (tools/nshvc-shaders: a Metal library); the source where a package has only that */
const char *rr_shader_ext(void) { return "metallib"; }
const char *rr_shader_ext_source(void) { return "metal"; }

static MTLPixelFormat format_of(int f) { return f == RR_R8U ? MTLPixelFormatR8Uint : f == RR_R32U ? MTLPixelFormatR32Uint : MTLPixelFormatBGRA8Unorm; }
static int bytes_of(int f) { return f == RR_R8U ? 1 : 4; }

/* a texture just made reads 0 until written (rr.h): every level and layer
   written with zeros (it is the CPU's to write, as every write here is) */
static void zero_new(id<MTLTexture> t, int format)
{
    static uint8_t *zero;
    static size_t cap;
    size_t row = t.width * (size_t)bytes_of(format), need = row * t.height;
    NSUInteger lv, sl;
    int array = t.textureType == MTLTextureType2DArray;
    if (need > cap) {
        free(zero);
        if (!(zero = (uint8_t *)calloc(need, 1)))
            exit(70);
        cap = need;
    }
    for (sl = 0; sl < (array ? t.arrayLength : 1); sl++)
        for (lv = 0; lv < t.mipmapLevelCount; lv++) {
            NSUInteger w = t.width >> lv ? t.width >> lv : 1, h = t.height >> lv ? t.height >> lv : 1;
            /* the stride between images an array's only, 0 otherwise */
            [t replaceRegion:MTLRegionMake2D(0, 0, w, h) mipmapLevel:lv slice:sl withBytes:zero bytesPerRow:w * (NSUInteger)bytes_of(format)
                bytesPerImage:array ? w * h * (NSUInteger)bytes_of(format) : 0];
        }
}

static id<MTLBuffer> buffer_fit(id<MTLBuffer> b, size_t bytes);

/* a write's rows in the upload buffer: at a place of 256 bytes, each row a whole number of words (Metal's least on macOS) */
static size_t write_pitch(const rr_tex_op *o, int format) { return ((size_t)o->w * (size_t)bytes_of(format) + 3) / 4 * 4; }

/* the frame's textures made (zeroed from here: a texture just made is no frame's yet) and written: each write copied into
   this frame's upload buffer `*sb` and blitted from it in cb, before the passes, after what the frame before did with it */
static void apply_texops(const rr_frame *f, id<MTLCommandBuffer> cb, id<MTLBuffer> __strong *sb)
{
    size_t i, need = 0, at = 0;
    id<MTLBlitCommandEncoder> b = nil;
    for (i = 0; i < f->ntexops; i++) {
        const rr_tex_op *o = &f->texops[i];
        if (o->op == RR_TEX_WRITE)
            need += 256 + write_pitch(o, RR_R32U) * o->h;
    }
    if (need)
        *sb = buffer_fit(*sb, need);
    for (i = 0; i < f->ntexops; i++) {
        const rr_tex_op *o = &f->texops[i];
        if (o->id >= MAX_TEXTURES) {
            fprintf(stderr, "rr: metal: texture %u past the most\n", o->id);
            continue;
        }
        if (o->op == RR_TEX_CREATE) {
            MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:format_of(o->format) width:o->w height:o->h
                                                                                         mipmapped:(o->flags & RR_TEX_MIPS) != 0 && o->format == RR_BGRA8];
            uint32_t layers = o->flags & RR_TEX_ARRAY && o->layers ? o->layers : 1;
            /* the default storage, a target's too: it is written from here (replaceRegion) as any texture is */
            td.usage = MTLTextureUsageShaderRead | (o->flags & RR_TEX_TARGET ? MTLTextureUsageRenderTarget : 0);
            if (o->flags & RR_TEX_ARRAY) {
                td.textureType = MTLTextureType2DArray;
                td.arrayLength = layers;
            }
            tex[o->id] = [dev newTextureWithDescriptor:td];
            tex_format[o->id] = o->format;
            if (tex[o->id])
                zero_new(tex[o->id], o->format);
            free(tex_fresh[o->id]);
            tex_fresh[o->id] = (uint8_t *)malloc(layers);
            if (!tex_fresh[o->id])
                exit(70);
            memset(tex_fresh[o->id], 1, layers);
        } else if (tex[o->id] && ((uint64_t)o->x + o->w > tex[o->id].width || (uint64_t)o->y + o->h > tex[o->id].height || !o->w || !o->h)) {
            fprintf(stderr, "rr: metal: a write past texture %u's edge left out\n", o->id);
        } else if (tex[o->id]) {
            size_t row = (size_t)o->w * (size_t)bytes_of(tex_format[o->id]), pitch = write_pitch(o, tex_format[o->id]);
            uint32_t y;
            tex_fresh[o->id][0] = 0;    /* written: a pass that keeps what it held keeps this */
            at = (at + 255) / 256 * 256;
            if (pitch == row)
                memcpy((char *)[*sb contents] + at, f->upload + o->at, row * o->h);
            else
                for (y = 0; y < o->h; y++)
                    memcpy((char *)[*sb contents] + at + y * pitch, f->upload + o->at + y * row, row);
            if (!b)
                b = [cb blitCommandEncoder];
            [b copyFromBuffer:*sb sourceOffset:at sourceBytesPerRow:pitch sourceBytesPerImage:pitch * o->h sourceSize:MTLSizeMake(o->w, o->h, 1)
                    toTexture:tex[o->id] destinationSlice:0 destinationLevel:0 destinationOrigin:MTLOriginMake(o->x, o->y, 0)];
            at += pitch * o->h;
        }
    }
    if (b)
        [b endEncoding];
}

/* a target of w x h; one never kept past its pass takes no memory where the GPU allows */
/* Targets given up for one of another size, kept a while: a scene that goes from whole dots to a finer raster and back has its
   targets change size at any picture, and making one takes longer than drawing it */
#define SPARES 12
static id<MTLTexture> spare[SPARES];
static uint64_t spare_since[SPARES];
static void spares_let_go(uint64_t before)
{
    int k;
    for (k = 0; k < SPARES; k++)
        if (spare[k] && spare_since[k] < before)
            spare[k] = nil;
}
static id<MTLTexture> spare_for(MTLTextureDescriptor *td)
{
    int k;
    for (k = 0; k < SPARES; k++) {
        id<MTLTexture> t = spare[k];
        if (t && t.width == td.width && t.height == td.height && t.pixelFormat == td.pixelFormat && t.sampleCount == td.sampleCount && t.usage == td.usage &&
            t.storageMode == td.storageMode) {
            spare[k] = nil;
            return t;
        }
    }
    return nil;
}
static void spare_keep(id<MTLTexture> t)
{
    int k, at = 0;
    for (k = 0; k < SPARES; k++) {
        if (!spare[k]) {
            at = k;
            break;
        }
        if (spare_since[k] < spare_since[at])
            at = k;
    }
    spare[at] = t;
    spare_since[at] = frame_no;
}

static id<MTLTexture> target(id<MTLTexture> t, MTLPixelFormat f, int w, int h, int samples, MTLTextureUsage u, int transient)
{
    MTLTextureDescriptor *td;
    id<MTLTexture> was = t;
    if (t && (int)t.width == w && (int)t.height == h && t.pixelFormat == f)
        return t;
    td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:f width:(NSUInteger)w height:(NSUInteger)h mipmapped:NO];
    td.usage = u;
    td.storageMode = MTLStorageModePrivate;
    if (transient && memoryless) {
        if (@available(macOS 11.0, iOS 10.0, *))
            td.storageMode = MTLStorageModeMemoryless;
    }
    if (samples > 1) {
        td.textureType = MTLTextureType2DMultisample;
        td.sampleCount = (NSUInteger)samples;
    }
    t = spare_for(td);
    if (was)
        spare_keep(was);
    return t ? t : [dev newTextureWithDescriptor:td];
}

static int integer_kind(int kind) { return kind == KIND_INDEX || kind == KIND_INDEX32; }
static MTLPixelFormat kind_format(int kind)
{
    return kind == KIND_INDEX ? MTLPixelFormatR8Uint : kind == KIND_INDEX32 ? MTLPixelFormatR32Uint : kind == KIND_LIGHT ? MTLPixelFormatRGBA16Float : MTLPixelFormatBGRA8Unorm;
}

/* the window of the frame being encoded is of floats (rr_window.h rr_glow): the pass and the pipeline of a
   picture shader's last program, the one
   program ever drawn into such a window */
static int win_wide;
static MTLPixelFormat light_format(int packs) { return packs ? MTLPixelFormatRGB10A2Unorm : MTLPixelFormatRGBA16Float; }
static MTLPixelFormat window_format(void) { return win_wide ? MTLPixelFormatRGBA16Float : MTLPixelFormatBGRA8Unorm; }

/* blending, where the target can blend: an integer target never does */
static void blend_of(MTLRenderPipelineColorAttachmentDescriptor *a, int blend, int kind)
{
    a.blendingEnabled = blend == RR_BLEND_OVER && !integer_kind(kind);
    a.writeMask = blend == RR_BLEND_NOCOLOUR ? MTLColorWriteMaskNone : MTLColorWriteMaskAll;
    a.rgbBlendOperation = a.alphaBlendOperation = MTLBlendOperationAdd;
    a.sourceRGBBlendFactor = a.sourceAlphaBlendFactor = MTLBlendFactorOne;
    a.destinationRGBBlendFactor = a.destinationAlphaBlendFactor = MTLBlendFactorOneMinusSourceAlpha;
}

/* a pipeline of these stages, for a target of `format`; nil with what is wrong in err */
static id<MTLRenderPipelineState> pipe_make(id<MTLDevice> on, id<MTLFunction> vs, id<MTLFunction> fs, int blend, int kind, int samples, MTLPixelFormat format, int colours, NSError **err)
{
    MTLRenderPipelineDescriptor *d = [MTLRenderPipelineDescriptor new];
    d.vertexFunction = vs;
    d.fragmentFunction = fs;
    for (int k = 0; k < colours; k++) {
        d.colorAttachments[(NSUInteger)k].pixelFormat = format;
        blend_of(d.colorAttachments[(NSUInteger)k], blend, kind);
    }
    if (kind == KIND_SCREEN) {
        d.depthAttachmentPixelFormat = DEPTH_FORMAT;
        d.stencilAttachmentPixelFormat = DEPTH_FORMAT;
        d.rasterSampleCount = (NSUInteger)samples;
    }
    return [on newRenderPipelineStateWithDescriptor:d error:err];
}

/* The first time a device is asked for a pipeline it takes it 0.1 s on an iPhone, and the picture that waits for it is late: once
   for each kind of draw a game comes to, after it is installed. So they are all made as the game starts, away from the pictures,
   and let go again: the system keeps what it compiled, and has it when a picture asks. shader 0 for the engine's programs, else a
   game's. (render thread) */
static dispatch_queue_t ready_queue;
static void pipes_ready(uint32_t shader)
{
    static const struct { uint8_t program, blend, kind; } others[] = {
        { P_FILL, RR_BLEND_NOCOLOUR, KIND_SCREEN }, { P_PLANE, RR_BLEND_REPLACE, KIND_INDEX }, { P_TINT, RR_BLEND_REPLACE, KIND_COLOUR },
        { P_OVERLAY, RR_BLEND_OVER, KIND_SCREEN }, { P_IMAGE_DOTS, RR_BLEND_REPLACE, KIND_SCREEN }, { P_IMAGE_CELLS, RR_BLEND_REPLACE, KIND_SCREEN }, { RR_PEEL, RR_BLEND_NOCOLOUR, KIND_SCREEN },
        { RR_MIPS, RR_BLEND_REPLACE, KIND_COLOUR }, { RR_MIPS_LAYER, RR_BLEND_REPLACE, KIND_COLOUR } };
    typedef struct { __unsafe_unretained id<MTLFunction> vs, fs; int blend, kind, samples; MTLPixelFormat format; int colours; } Want;
    Want want[2 * RR_PROGRAMS + 2 * sizeof others / sizeof *others];
    NSMutableArray *all = [NSMutableArray new];     /* each: its stages, and the rest in numbers */
    id<MTLDevice> on = dev;
    int n = 0, i, k, few;
    for (few = 0; few < 2; few++) {
        const int samples = few ? 1 : pass_samples;
        if (few && samples == pass_samples)
            break;
        if (shader) {
            want[n++] = (Want){ vfn[P_LIST], game_fns[shader], RR_BLEND_REPLACE, KIND_SCREEN, samples, MTLPixelFormatBGRA8Unorm };
            want[n++] = (Want){ vfn[P_LIST_MESH], game_fns[shader], RR_BLEND_REPLACE, KIND_SCREEN, samples, MTLPixelFormatBGRA8Unorm };
            continue;
        }
        for (k = 0; k < RR_PROGRAMS; k++) {
            const int light = rr_picture_shader_program(k) && k != RR_PEEL && !rr_picture_shader_last(k);
            if (k == P_PLANE || k == P_TINT || k == P_OVERLAY || k == RR_PEEL || k == P_IMAGE_CELLS || (k >= RR_SHOW && k <= P_IMAGE_DOTS))
                continue;
            if (!light && !(rr_picture_shader_last(k) && samples > 1))
                want[n++] = (Want){ vfn[k], ffn[k], RR_BLEND_REPLACE, KIND_SCREEN, samples, MTLPixelFormatBGRA8Unorm };
            if (samples > 1 && (light || rr_picture_shader_last(k)))        /* each once: a light target's, and the window's of floats */
                want[n++] = (Want){ vfn[k], ffn[k], RR_BLEND_REPLACE, light ? KIND_LIGHT : KIND_SCREEN, 1, light ? light_format(rr_picture_shader_packs(k)) : MTLPixelFormatRGBA16Float, light ? rr_picture_shader_fills(k) : 1 };
        }
        for (i = 0; i < (int)(sizeof others / sizeof *others); i++)
            if (others[i].kind == KIND_SCREEN || !few)
                want[n++] = (Want){ vfn[others[i].program], ffn[others[i].program], others[i].blend, others[i].kind, others[i].kind == KIND_SCREEN ? samples : 1, kind_format(others[i].kind) };
    }
    for (i = 0; i < n; i++)
        if (want[i].vs && want[i].fs)
            [all addObject:@[ want[i].vs, want[i].fs, @(want[i].blend), @(want[i].kind), @(want[i].samples), @(want[i].format), @(want[i].colours > 1 ? want[i].colours : 1) ]];
    if (!ready_queue)
        ready_queue = dispatch_queue_create("rr.pipelines", dispatch_queue_attr_make_with_qos_class(DISPATCH_QUEUE_SERIAL, QOS_CLASS_USER_INITIATED, 0));
    for (NSArray *a in all)
        dispatch_async(ready_queue, ^{
            @autoreleasepool {
                /* one that cannot be made says so when it is drawn with */
                (void)pipe_make(on, a[0], a[1], [a[2] intValue], [a[3] intValue], [a[4] intValue], (MTLPixelFormat)[a[5] unsignedIntegerValue], [a[6] intValue], NULL);
            }
        });
}

static id<MTLRenderPipelineState> pipe_of(const rr_cmd *c, int kind, int samples)
{
    int glows = win_wide && kind == KIND_SCREEN && rr_picture_shader_last(c->program);
    NSNumber *key = @((uint64_t)c->program | (uint64_t)c->shader << 8 | (uint64_t)c->blend << 24 | (uint64_t)kind << 32 | (uint64_t)glows << 39 |
                      (uint64_t)samples << 40);
    id found = pipes[key];
    NSError *err = nil;
    id<MTLRenderPipelineState> p;
    id<MTLFunction> fs = c->shader ? (c->shader < MAX_SHADERS ? game_fns[c->shader] : nil) : ffn[c->program];
    if (found)
        return found == [NSNull null] ? nil : found;
    p = nil;
    if (fs) {
        p = pipe_make(dev, vfn[c->program], fs, c->blend, kind, samples, glows ? window_format() : kind == KIND_LIGHT ? light_format(rr_picture_shader_packs(c->program)) : kind_format(kind), kind == KIND_LIGHT ? rr_picture_shader_fills(c->program) : 1, &err);
        if (!p)
            fprintf(stderr, "rr: metal: pipeline %u: %s\n", c->program, [[err description] UTF8String]);
    } else {
        fprintf(stderr, "rr: metal: no shader for program %u (game shader %u)\n", c->program, c->shader);
    }
    pipes[key] = p ? (id)p : (id)[NSNull null];
    return p;
}

/* greater: the pass keeps nearer as greater (rr_pass.depth_greater) */
static id<MTLDepthStencilState> ds_of(const rr_cmd *c, int kind, int greater)
{
    uint32_t k = kind == KIND_SCREEN ? (uint32_t)c->depth | (uint32_t)c->stencil << 4 | (uint32_t)c->read_mask << 8 | (uint32_t)c->write_mask << 16 |
                                           (uint32_t)(greater != 0) << 24 : 0;
    NSNumber *key = @(k);
    id found = dss[key];
    id<MTLDepthStencilState> s;
    MTLDepthStencilDescriptor *d;
    if (found)
        return found == [NSNull null] ? nil : found;
    d = [MTLDepthStencilDescriptor new];
    d.depthCompareFunction = MTLCompareFunctionAlways;
    d.depthWriteEnabled = NO;
    if (kind == KIND_SCREEN) {
        if (c->depth == RR_DEPTH_LEQUAL || c->depth == RR_DEPTH_KEEP) {
            d.depthCompareFunction = greater ? MTLCompareFunctionGreaterEqual : MTLCompareFunctionLessEqual;
            d.depthWriteEnabled = c->depth == RR_DEPTH_LEQUAL;
        } else if (c->depth == RR_DEPTH_SET) {
            d.depthWriteEnabled = YES;
        }
        if (c->stencil != RR_STENCIL_OFF) {
            MTLStencilDescriptor *st = [MTLStencilDescriptor new];
            st.readMask = c->read_mask;
            st.writeMask = c->write_mask;
            st.stencilFailureOperation = MTLStencilOperationKeep;
            st.depthFailureOperation = MTLStencilOperationKeep;
            st.depthStencilPassOperation = MTLStencilOperationKeep;
            st.stencilCompareFunction = MTLCompareFunctionEqual;
            if (c->stencil == RR_STENCIL_EQUAL_INC) {
                st.depthFailureOperation = MTLStencilOperationIncrementClamp;
                st.depthStencilPassOperation = MTLStencilOperationIncrementClamp;
            } else if (c->stencil == RR_STENCIL_SET) {
                st.stencilCompareFunction = MTLCompareFunctionAlways;
                st.depthFailureOperation = MTLStencilOperationReplace;
                st.depthStencilPassOperation = MTLStencilOperationReplace;
            } else if (c->stencil == RR_STENCIL_MARK) {
                st.depthStencilPassOperation = MTLStencilOperationReplace;
            }
            d.frontFaceStencil = st;
            d.backFaceStencil = st;
        }
    }
    s = [dev newDepthStencilStateWithDescriptor:d];
    if (!s)
        fprintf(stderr, "rr: metal: a depth and stencil state could not be made\n");
    dss[key] = s ? (id)s : (id)[NSNull null];
    return s;
}

/* the texture binding `slot` reads: one of another kind than the binding's
   (colour, integer, array of colour) reads as none, said once a frame */
static id<MTLTexture> slot_texture(int32_t t, int slot)
{
    static uint64_t said;
    id<MTLTexture> r = nil;
    if (t == RR_TEX_FRAME)
        r = screen_res[0];
    else if (t == RR_TEX_EXTRA0 || t == RR_TEX_EXTRA1)
        r = screen_res[t == RR_TEX_EXTRA0 ? 1 : 2];
    else if (t == RR_TEX_PICTURE)
        r = picture;
    else if (t <= RR_TEX_SIDE0 && t > RR_TEX_SIDE0 - RR_SIDES)
        r = screen_res[4 + (RR_TEX_SIDE0 - t)];
    else if (t <= RR_TEX_LIGHT0 && t > RR_TEX_LIGHT0 - RR_LIGHTS)
        r = light_fresh[RR_TEX_LIGHT0 - t] ? none_colour : light[RR_TEX_LIGHT0 - t];
    else if (t > 0 && t < MAX_TEXTURES)
        r = tex[t];
    if (r) {
        int array = r.textureType == MTLTextureType2DArray;
        int integer = r.pixelFormat == MTLPixelFormatR8Uint || r.pixelFormat == MTLPixelFormatR32Uint;
        if (slot < 3 || slot >= 9 ? !array && !integer : slot < 6 ? !array && integer : array && !integer)
            return r;
        if (said != frame_no) {
            said = frame_no;
            fprintf(stderr, "rr: metal: texture %d is of another kind than binding %d reads: read as none\n", (int)t, slot + 2);
        }
    }
    return slot >= 9 || slot < 3 ? none_colour : slot >= 6 ? none_array : none_index;
}

static id<MTLBuffer> buffer_fit(id<MTLBuffer> b, size_t bytes)
{
    if (b && [b length] >= bytes)
        return b;
    return [dev newBufferWithLength:bytes * 2 options:MTLResourceStorageModeShared];
}

/* the screen (screen_ms's index) a pass target is: the frame, the extra targets, the window, a side target; -1 none */
static int screen_of(int target) { return target <= RR_TARGET_EXTRA1 ? target : target == RR_TARGET_WINDOW ? 3 : -1; }
static int screen_at(const rr_pass *ps) { return ps->target == RR_TARGET_SIDE ? 4 + (int)(ps->layer % RR_SIDES) : screen_of(ps->target); }

/* a side target with a size of its own: it feeds textures, and runs as a texture's pass does (rr.h) */
static int sized(const rr_pass *ps) { return ps->target == RR_TARGET_SIDE && ps->width && ps->height; }
/* whether a pass is left out: a texture's (and a light's, and a sized side target's) when the frame is run again for a read, the window's
   without `window`, the others' without `others` */
static int pass_out(const rr_pass *ps, int window, int others, int again)
{
    if (rr_not_now(ps, again && windowed) || (windowed && !trying && ps->refreshes > 1))        /* the last, the beam's thread's */
        return 1;
    if (ps->when == RR_READ)
        return 0;
    return ps->target == RR_TARGET_TEXTURE || ps->target == RR_TARGET_LIGHT || sized(ps) ? again : ps->target == RR_TARGET_WINDOW ? !window : !others;
}

/* the samples a pixel of what a pass draws into has: the screens', a side target's own, a colour texture's 1 */
static int pass_n(const rr_pass *ps)
{
    int sc = screen_at(ps);
    return sc < 0 ? 1 : sc == 3 && ps->samples == 1 ? 1 : sc < 4 ? pass_samples : (int)ps->samples;
}

/* the window-sized targets the passes draw into, made at this size, and only
   while passes use them (`window`: the window's pass runs; `others`: the
   other screens', the side targets' and the picture's do); one not drawn into
   is let go when long unused, or no longer the window's size, and reads of it
   read nothing */
static void targets_fit(const rr_frame *f, int w, int h, int window, int others, int again)
{
    int k, pic = 0, used[SCREENS] = { 0 }, count[SCREENS] = { 0 }, tw[SCREENS] = { 0 }, th[SCREENS] = { 0 };
    size_t p;
    for (p = 0; p < f->npasses; p++) {
        const rr_pass *ps = &f->passes[p];
        int t = ps->target, sc = screen_at(ps);
        if (t == RR_TARGET_TEXTURE || pass_out(ps, window, others, again))
            continue;
        if (sc >= 0) {
            used[sc] = 1;
            count[sc] = pass_n(ps);
            tw[sc] = sized(ps) ? (int)ps->width : w;
            th[sc] = sized(ps) ? (int)ps->height : h;
        } else if (t == RR_TARGET_PICTURE) {
            pic = 1;
        } else if (t == RR_TARGET_LIGHT && ps->layer < RR_LIGHTS && ps->width && ps->height) {
            for (k = (int)ps->layer; k <= (int)(ps->layer + ps->more) && k < RR_LIGHTS; k++) {
                id<MTLTexture> was = light[k];
                light[k] = target(was, light_format(rr_light_packs(f, ps)), (int)ps->width, (int)ps->height, 1, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, 0);
                light_fresh[k] |= light[k] != was;
                light_used[k] = frame_no;
            }
        }
    }
    for (k = 0; k < RR_LIGHTS; k++)
        if (light[k] && frame_no - light_used[k] > UNUSED_FRAMES)
            light[k] = nil;
    spares_let_go(frame_no > UNUSED_FRAMES ? frame_no - UNUSED_FRAMES : 0);
    for (k = 0; k < SCREENS; k++) {
        if (used[k]) {
            int n = count[k];
            if (screen_ds[k] && screen_samples[k] != n)
                screen_ms[k] = screen_ds[k] = screen_res[k] = nil;      /* made again at the samples a side target now has */
            screen_samples[k] = n;
            screen_sized[k] = tw[k] != w || th[k] != h;
            if (n > 1)
                screen_ms[k] = target(screen_ms[k], k == 3 ? window_format() : MTLPixelFormatBGRA8Unorm, tw[k], th[k], n, MTLTextureUsageRenderTarget, 1);
            else
                screen_ms[k] = nil;
            screen_ds[k] = target(screen_ds[k], DEPTH_FORMAT, tw[k], th[k], n, MTLTextureUsageRenderTarget, 1);
            if (k != 3)
                screen_res[k] = target(screen_res[k], MTLPixelFormatBGRA8Unorm, tw[k], th[k], 1, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, 0);
            screen_used[k] = frame_no;
        } else if (screen_ds[k] && (frame_no - screen_used[k] > UNUSED_FRAMES ||
                                    (!screen_sized[k] && ((int)screen_ds[k].width != w || (int)screen_ds[k].height != h)))) {
            /* not drawn into this frame: let go when long unused, or when no longer the window's size (one of its own size
               is kept: a frame run again for a read leaves it out, and it is what it was) */
            screen_ms[k] = screen_ds[k] = screen_res[k] = nil;
        }
    }
    if (pic) {
        id<MTLTexture> was = picture;
        picture = target(picture, MTLPixelFormatBGRA8Unorm, w, h, 1, MTLTextureUsageRenderTarget | MTLTextureUsageShaderRead, 0);
        picture_fresh |= picture != was;
        picture_used = frame_no;
    } else if (picture && (frame_no - picture_used > UNUSED_FRAMES || (int)picture.width != w || (int)picture.height != h)) {
        picture = nil;
    }
}

/* a pass's target: its kind, texture (the window's, `win`) and whether it can be drawn into */
static int pass_target(const rr_pass *ps, id<MTLTexture> win, int *kind, id<MTLTexture> *to)
{
    int k = screen_at(ps);
    *to = nil;
    if (k >= 0) {
        *kind = KIND_SCREEN;
        *to = k == 3 ? win : screen_res[k];
        return screen_ds[k] != nil && (screen_samples[k] <= 1 || screen_ms[k] != nil) && *to != nil;
    }
    if (ps->target == RR_TARGET_TEXTURE) {
        id<MTLTexture> t = ps->texture < MAX_TEXTURES ? tex[ps->texture] : nil;
        /* a texture not made to be drawn into, or an array's layer it has not, is no target */
        if (!t || !(t.usage & MTLTextureUsageRenderTarget) || (t.textureType == MTLTextureType2DArray && ps->layer >= t.arrayLength))
            return 0;
        *to = t;
        *kind = tex_format[ps->texture] == RR_R8U ? KIND_INDEX : tex_format[ps->texture] == RR_R32U ? KIND_INDEX32 : KIND_COLOUR;
        return 1;
    }
    if (ps->target == RR_TARGET_LIGHT) {
        *to = ps->layer < RR_LIGHTS ? light[ps->layer] : nil;
        *kind = KIND_LIGHT;
        return *to != nil;
    }
    *to = picture;
    *kind = KIND_COLOUR;
    return picture != nil;
}

/* the layer is the host's for good: nothing kept on a window that went */
void rr_window(void) {}

/* whether the frame has a pass into the picture target: an interlaced picture */
static int has_window(const rr_frame *f)
{
    size_t p;
    for (p = 0; p < f->npasses; p++)
        if (f->passes[p].target == RR_TARGET_WINDOW)
            return 1;
    return 0;
}

static int has_picture(const rr_frame *f)
{
    size_t p;
    for (p = 0; p < f->npasses; p++)
        if (f->passes[p].target == RR_TARGET_PICTURE)
            return 1;
    return 0;
}

/* the frame's passes encoded: the textures' (not when `again`, a frame being
   run again for reading: they are what they were), the window's when `window`
   and the other screens' and the picture's when `others`. The window's resolves into the drawable of `ml`, taken when its
   pass comes (*shown, if one of this size is there; with none, no window pass
   runs), else into `win` */
static void encode(id<MTLCommandBuffer> cb, const rr_frame *f, int ow, int oh, float aspect, int window, int others, int again, CAMetalLayer *ml,
                   id<MTLTexture> win, id<CAMetalDrawable> *shown)
{
    size_t i, p;
    int k;
    for (p = 0; p < f->npasses; p++) {
        const rr_pass *ps = &f->passes[p];
        MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
        id<MTLRenderCommandEncoder> e;
        id<MTLTexture> to;
        int kind, tw, th, vx, vy, vw, vh, sc = screen_at(ps);
        if (pass_out(ps, window, others, again))
            continue;
        if (ps->target == RR_TARGET_WINDOW && ml) {
            /* shown only when a drawable of this size is there; paced only when shown */
            id<CAMetalDrawable> dr = [ml nextDrawable];
            if (!dr || (int)[dr texture].width != ow || (int)[dr texture].height != oh || [dr texture].pixelFormat != window_format())
                continue;
            *shown = dr;
            win = [dr texture];
        }
        if (!pass_target(ps, win, &kind, &to)) {
            if (ps->count)
                fprintf(stderr, "rr: metal: a pass into no target (%u, texture %u, layer %u) left out\n", ps->target, ps->texture, ps->layer);
            continue;
        }
        tw = (int)to.width;
        th = (int)to.height;
        /* the view: the frame's units shown at their aspect, centred in this target; a
           window-sized target with no window and no RR_SIZE is the units themselves, filled */
        rr_view(ps->target == RR_TARGET_TEXTURE ? f->aspect : aspect, tw, th, &vx, &vy, &vw, &vh);
        if (ps->round && vx <= 0 && vy <= 0 && vx + vw >= tw && vy + vh >= th)
            continue;
        if (kind == KIND_SCREEN) {
            rp.colorAttachments[0].loadAction = MTLLoadActionClear;
            rp.colorAttachments[0].clearColor = MTLClearColorMake(ps->clear[0], ps->clear[1], ps->clear[2], ps->clear[3]);
            if (screen_ms[sc]) {
                rp.colorAttachments[0].texture = screen_ms[sc];
                rp.colorAttachments[0].storeAction = MTLStoreActionMultisampleResolve;
                rp.colorAttachments[0].resolveTexture = to;
            } else {
                rp.colorAttachments[0].texture = to;            /* one sample: drawn straight into its texture */
                rp.colorAttachments[0].storeAction = MTLStoreActionStore;
            }
            rp.depthAttachment.texture = screen_ds[sc];
            rp.depthAttachment.loadAction = MTLLoadActionClear;
            rp.depthAttachment.clearDepth = ps->depth_own ? (double)ps->depth_clear : ps->depth_greater ? 0.0 : 1.0;
            rp.depthAttachment.storeAction = MTLStoreActionDontCare;
            rp.stencilAttachment.texture = screen_ds[sc];
            rp.stencilAttachment.loadAction = MTLLoadActionClear;
            rp.stencilAttachment.clearStencil = 0;
            rp.stencilAttachment.storeAction = MTLStoreActionDontCare;
        } else {
            int fresh = 0;
            if (ps->target == RR_TARGET_TEXTURE) {
                uint32_t layer = to.textureType == MTLTextureType2DArray ? ps->layer : 0;
                fresh = tex_fresh[ps->texture][layer];
                tex_fresh[ps->texture][layer] = 0;
            } else if (ps->target == RR_TARGET_LIGHT) {
                fresh = light_fresh[ps->layer];
                light_fresh[ps->layer] = 0;
                for (k = 1; k <= ps->more && ps->layer + (uint32_t)k < RR_LIGHTS; k++) {
                    rp.colorAttachments[(NSUInteger)k].texture = light[ps->layer + (uint32_t)k];
                    rp.colorAttachments[(NSUInteger)k].loadAction = MTLLoadActionDontCare;       /* wholly drawn */
                    rp.colorAttachments[(NSUInteger)k].storeAction = MTLStoreActionStore;
                    light_fresh[ps->layer + (uint32_t)k] = 0;
                }
            } else {
                fresh = picture_fresh;
                picture_fresh = 0;
            }
            rp.colorAttachments[0].texture = to;
            if (to.textureType == MTLTextureType2DArray)
                rp.colorAttachments[0].slice = ps->layer;
            /* kept, unless just made: then cleared */
            rp.colorAttachments[0].loadAction = ps->load && !fresh ? MTLLoadActionLoad : MTLLoadActionClear;
            rp.colorAttachments[0].clearColor = MTLClearColorMake(ps->clear[0], ps->clear[1], ps->clear[2], ps->clear[3]);
            rp.colorAttachments[0].storeAction = MTLStoreActionStore;
        }
        e = [cb renderCommandEncoderWithDescriptor:rp];
        for (i = ps->first; i < ps->first + ps->count; i++) {
            const rr_cmd *c = &f->cmds[i];
            id<MTLRenderPipelineState> pl = pipe_of(c, kind, kind == KIND_SCREEN ? pass_n(ps) : 1);
            MTLViewport vp;
            MTLScissorRect scr = { 0, 0, (NSUInteger)tw, (NSUInteger)th };
            int view = c->space == RR_SPACE_VIEW;
            if (!pl || !c->vertices || !c->instances)
                continue;
            [e setRenderPipelineState:pl];
            [e setDepthStencilState:ds_of(c, kind, kind == KIND_SCREEN && ps->depth_greater)];
            [e setStencilReferenceValue:c->ref];
            /* the front's winding as the draw's view has it: Metal judges it in clip space, y up, which the engine's programs draw
               upright (rr.h: clip y up, no turn or mirror here), so counter-clockwise there is counter-clockwise in the view */
            [e setCullMode:c->cull == RR_CULL_BACK ? MTLCullModeBack : c->cull == RR_CULL_FRONT ? MTLCullModeFront : MTLCullModeNone];
            [e setFrontFacingWinding:c->front_ccw ? MTLWindingCounterClockwise : MTLWindingClockwise];
            /* positive bias is nearer: added to the depth where nearer is greater, taken from it where less */
            {
                int up = ps->depth_greater;
                [e setDepthBias:(c->bias != 0.0f ? (up ? c->bias : -c->bias) : 0.0f) slopeScale:(c->slope != 0.0f ? (up ? c->slope : -c->slope) : 0.0f) clamp:0.0f];
            }
            {
                double far = c->depth_max > 0.0f ? (double)c->depth_max : 1.0;
                vp = view ? (MTLViewport){ vx, vy, vw, vh, 0, far } : (MTLViewport){ 0, 0, tw, th, 0, far };
            }
            [e setViewport:vp];
            if (c->scissor) {
                /* the rectangle in the draw's own units: the frame's in view space, target pixels else */
                int x0, y0, x1, y1;
                rr_scissor(f->uniforms[c->uniform].f[2], view ? f->width : tw, view ? f->height : th, (int)vp.originX, (int)vp.originY,
                           (int)vp.width, (int)vp.height, &x0, &y0, &x1, &y1);
                if (x1 <= x0 || y1 <= y0)
                    continue;
                scr = (MTLScissorRect){ (NSUInteger)x0, (NSUInteger)y0, (NSUInteger)(x1 - x0), (NSUInteger)(y1 - y0) };
            }
            if (c->only[2]) {
                int x0 = (int)scr.x, y0 = (int)scr.y, x1 = x0 + (int)scr.width, y1 = y0 + (int)scr.height;
                if (!rr_only(c, &x0, &y0, &x1, &y1))
                    continue;
                scr = (MTLScissorRect){ (NSUInteger)x0, (NSUInteger)y0, (NSUInteger)(x1 - x0), (NSUInteger)(y1 - y0) };
            }
            [e setScissorRect:scr];
            [e setVertexBuffer:ubuf offset:(NSUInteger)c->uniform * 256 atIndex:0];
            [e setFragmentBuffer:ubuf offset:(NSUInteger)c->uniform * 256 atIndex:0];
            [e setVertexBuffer:dbuf offset:0 atIndex:1];
            [e setFragmentBuffer:dbuf offset:0 atIndex:1];
            for (k = 0; k < RR_TEX_SLOTS; k++) {
                id<MTLTexture> t = slot_texture(c->tex[k], k);
                id<MTLSamplerState> sm = k == 1 || k == 6 ? filtered : k == 2 || (k >= 7 && k < 10) ? bordered : sampler;
                [e setVertexTexture:t atIndex:(NSUInteger)(2 + k)];
                [e setFragmentTexture:t atIndex:(NSUInteger)(2 + k)];
                [e setVertexSamplerState:sm atIndex:(NSUInteger)(2 + k)];
                [e setFragmentSamplerState:sm atIndex:(NSUInteger)(2 + k)];
            }
            [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:c->vertices instanceCount:c->instances];
        }
        [e endEncoding];
        if (ps->target == RR_TARGET_TEXTURE && ps->mips && to.mipmapLevelCount > 1 && kind == KIND_COLOUR) {
            /* its smaller levels (that layer's), each texel the mean of the 2 x 2 of
               the level before, by the renderer's own program: the same box on every
               backend (Metal's own mipmaps leave the filter to the GPU) */
            int array = to.textureType == MTLTextureType2DArray;
            NSUInteger lv, layer = array ? ps->layer : 0;
            id<MTLRenderPipelineState> pl;
            rr_cmd mc;
            memset(&mc, 0, sizeof mc);
            mc.program = array ? RR_MIPS_LAYER : RR_MIPS;
            mc.blend = RR_BLEND_REPLACE;
            pl = pipe_of(&mc, KIND_COLOUR, 1);
            for (lv = 1; pl && lv < to.mipmapLevelCount; lv++) {
                MTLRenderPassDescriptor *mp = [MTLRenderPassDescriptor renderPassDescriptor];
                id<MTLTexture> from = [to newTextureViewWithPixelFormat:to.pixelFormat textureType:array ? MTLTextureType2DArray : MTLTextureType2D
                                                                 levels:NSMakeRange(lv - 1, 1) slices:NSMakeRange(layer, 1)];
                id<MTLRenderCommandEncoder> me;
                rr_uniform mu;
                memset(&mu, 0, sizeof mu);
                mu.f[0][0] = (float)(to.width >> lv ? to.width >> lv : 1);
                mu.f[0][1] = (float)(to.height >> lv ? to.height >> lv : 1);
                mu.f[0][2] = 1.0f;
                mu.f[0][3] = 0.0f;       /* the orientation code: clip y up, no turn */
                mp.colorAttachments[0].texture = to;
                mp.colorAttachments[0].level = lv;
                mp.colorAttachments[0].slice = layer;
                mp.colorAttachments[0].loadAction = MTLLoadActionDontCare;   /* every texel drawn */
                mp.colorAttachments[0].storeAction = MTLStoreActionStore;
                me = [cb renderCommandEncoderWithDescriptor:mp];
                [me setRenderPipelineState:pl];
                [me setVertexBytes:&mu length:sizeof mu atIndex:0];
                [me setFragmentBytes:&mu length:sizeof mu atIndex:0];
                [me setFragmentTexture:from atIndex:2];
                [me setFragmentSamplerState:sampler atIndex:2];
                [me drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:6];
                [me endEncoding];
            }
        }
    }
}

/* What the display did with the pictures shown (from Metal's presented handler, on its own thread): the host clock's
   time of the newest one it showed, and how many shown in a row it did not (a covered window: nothing on screen) */
static _Atomic uint64_t presented_ns;
static _Atomic unsigned unseen;
static _Atomic unsigned handed_on, seen_to;             /* the pictures handed to the display, and those it has shown or let go */
#define UNSEEN_UNPACED 3                /* so many not seen in a row: the pictures are not paced by the display */

/* The layer's drawables. On macOS two, one picture waiting behind the one on screen (CAMetalLayer's own is 3). On iOS
   three, CAMetalLayer's own: there a picture handed on is on screen two refreshes later, not one, so a drawable is held
   for three refreshes (handed on, the refresh after, on screen) and two came free only every second refresh, the
   pictures 30 a second at 60 Hz whatever the frame cost (an iPhone 15 Pro Max, 2026-11-30: a title screen with no 3D
   30.0 a second, the render thread waiting 32.6 ms of each 33.3 for its drawable). */
#if TARGET_OS_IPHONE
#define DRAWABLES 3
/* A picture is on screen for a 60th of a second at least (host_phone), whatever the display is at: a touch can have a ProMotion one
   at 120 for a while. A little less is asked for, or one that comes a hair early would be held for a refresh more */
#define EACH_AT_LEAST (1.0 / 60.0 - 0.002)
#else
#define DRAWABLES 2
#endif

/* NSHVC_DEV_PRESENT_LOG=FILE, the developer's: a line a picture shown, as the display showed it: the game update it
   was drawn after, its between, the host clock's time it was handed to Metal and the time it was on screen (0: not
   seen), in nanoseconds */
static FILE *present_log;

#if !TARGET_OS_IPHONE
/* The cushion (6.34). With two drawables a picture is on screen a refresh sooner, but any that is late leaves the one before
   on screen for another refresh. So a third is taken as soon as one is late, or the GPU is nearly a refresh with one (another
   program has it), and given back when none has been for CALM_NS: the lag of a third is there only while it is needed. */
#define CALM_NS 60000000000ull
static _Atomic uint64_t late_ns;        /* the last sign of lateness, the host clock's; 0 none */
static uint64_t taken_ns;               /* when the last drawable was had */

static uint64_t refresh_ns(void)
{
    double hz = host_display_hz();
    return hz > 0 ? (uint64_t)(1e9 / hz) : 0;
}

static NSUInteger drawables_now(void)
{
    uint64_t late = atomic_load(&late_ns);
    if (atomic_load(&unseen) >= UNSEEN_UNPACED)
        return DRAWABLES;       /* the window is covered: two hold the pictures to the display's rate, three do not */
    return late && host_ticks_ns() - late < CALM_NS ? 3 : DRAWABLES;
}
#else
static NSUInteger drawables_now(void) { return DRAWABLES; }
#endif

static void present_watch(id<CAMetalDrawable> dr, uint64_t update, double between)
{
    static int known;
    uint64_t handed = host_ticks_ns();
    unsigned long long u = (unsigned long long)update;
    FILE *log;

    if (!known) {
        const char *v = getenv("NSHVC_DEV_PRESENT_LOG");

        known = 1;
        if (v && *v)
            present_log = fopen(v, "w");
    }
    log = present_log;
#if TARGET_OS_SIMULATOR
    (void)dr, (void)handed, (void)u, (void)between, (void)log, (void)presented_ns;     /* its Metal does not say when a picture was shown */
#else
    atomic_fetch_add(&handed_on, 1);
    [dr addPresentedHandler:^(id<MTLDrawable> d) {
        CFTimeInterval at = d.presentedTime;
        uint64_t ns = 0;

        atomic_fetch_add(&seen_to, 1);

        if (at > 0) {
            /* the handler's clock (the media time) put in the host's: their difference now */
            ns = host_ticks_ns() - (uint64_t)((CACurrentMediaTime() - at) * 1e9);
            atomic_store(&presented_ns, ns);
            atomic_store(&unseen, 0);
        } else {
            atomic_fetch_add(&unseen, 1);
        }
        if (log) {
            fprintf(log, "%llu %.4f %llu %llu\n", u, between, (unsigned long long)handed, (unsigned long long)ns);
            fflush(log);
        }
    }];
#endif
}

/* ---- the pass that every refresh has (rr_scan.h) ---- */

static int scan_finished(uint64_t mark) { return atomic_load(&gpu_past) >= mark; }

/* one refresh drawn into `to` */
static void scan_encode(id<MTLCommandBuffer> cb, id<MTLTexture> to, id<MTLTexture> depth, const rr_scan_picture *now, const rr_scan_picture *was,
                        float from, float till)
{
    const int k = (int)(now - rr_scan.keep), before = (int)(was - rr_scan.keep);
    MTLRenderPassDescriptor *rp = [MTLRenderPassDescriptor renderPassDescriptor];
    id<MTLRenderCommandEncoder> e;
    int d, i;
    rp.colorAttachments[0].texture = to;
    rp.colorAttachments[0].loadAction = MTLLoadActionClear;
    rp.colorAttachments[0].clearColor = MTLClearColorMake(now->clear[0], now->clear[1], now->clear[2], now->clear[3]);
    rp.colorAttachments[0].storeAction = MTLStoreActionStore;
    rp.depthAttachment.texture = rp.stencilAttachment.texture = depth;
    rp.depthAttachment.loadAction = rp.stencilAttachment.loadAction = MTLLoadActionDontCare;
    rp.depthAttachment.storeAction = rp.stencilAttachment.storeAction = MTLStoreActionDontCare;
    e = [cb renderCommandEncoderWithDescriptor:rp];
    [e setRenderPipelineState:scan_kept[k].pipe];
    [e setDepthStencilState:scan_ds];
    for (i = 0; i < RR_TEX_SLOTS; i++) {
        [e setVertexTexture:slot_texture(0, i) atIndex:(NSUInteger)(2 + i)];
        [e setFragmentTexture:slot_texture(0, i) atIndex:(NSUInteger)(2 + i)];
        [e setVertexSamplerState:sampler atIndex:(NSUInteger)(2 + i)];
        [e setFragmentSamplerState:sampler atIndex:(NSUInteger)(2 + i)];
    }
    if (scan_kept[k].round)
        [e setFragmentTexture:scan_kept[k].round atIndex:2];
    for (d = 0; d < now->count; d++) {
        rr_uniform u = rr_scan_uniform(now, was, d, (int)to.width, (int)to.height, 0, from, till);
        [e setVertexBytes:&u length:sizeof u atIndex:0];
        [e setFragmentBytes:&u length:sizeof u atIndex:0];
        [e setVertexBytes:&u length:16 atIndex:1];          /* the frame's words: it reads none */
        [e setFragmentBytes:&u length:16 atIndex:1];
        [e setFragmentTexture:scan_kept[before].half[d] ? scan_kept[before].half[d] : scan_kept[k].half[d] atIndex:11];
        [e setFragmentTexture:scan_kept[k].half[d] atIndex:12];
        [e drawPrimitives:MTLPrimitiveTypeTriangle vertexStart:0 vertexCount:now->cmds[d].vertices];
    }
    [e endEncoding];
}

static void scan_thread(void *arg)
{
    id<MTLTexture> depth = nil;
    (void)arg;
    host_thread_interactive();
    for (;;)
        @autoreleasepool {
            rr_scan_picture *now, *was;
            float from, till;
            CAMetalLayer *ml;
            id<CAMetalDrawable> dr = nil;
            const int is = rr_scan_next(scan_finished, &now, &was, &from, &till);
            if (!is)
                return;
            if (is < 0) {
                host_sleep_ms(1);           /* the first is being drawn */
                continue;
            }
            ml = (__bridge CAMetalLayer *)host_window_take(NULL, NULL);
            if (ml) {
                MTLPixelFormat format = now->glow.wide ? MTLPixelFormatRGBA16Float : MTLPixelFormatBGRA8Unorm;
                host_metal_layer_wide(now->glow.wide);
                if (ml.maximumDrawableCount != 3)
                    ml.maximumDrawableCount = 3;
                dr = [ml nextDrawable];
                if (dr && dr.texture.pixelFormat != format)
                    dr = nil;
            }
            if (dr) {
                id<MTLTexture> to = dr.texture;
                id<MTLCommandBuffer> cb = [scan_queue commandBuffer];
                if (!depth || depth.width != to.width || depth.height != to.height) {
                    MTLTextureDescriptor *td = [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:DEPTH_FORMAT width:to.width height:to.height mipmapped:NO];
                    td.usage = MTLTextureUsageRenderTarget;
                    td.storageMode = MTLStorageModePrivate;
                    if (memoryless) {
                        if (@available(macOS 11.0, iOS 10.0, *))
                            td.storageMode = MTLStorageModeMemoryless;
                    }
                    depth = [dev newTextureWithDescriptor:td];
                }
                scan_encode(cb, to, depth, now, was, from, till);
                present_watch(dr, now->update, now->between);
                {
                    const uint64_t no = rr_scan_shown(now, was);
                    [cb addCompletedHandler:^(id<MTLCommandBuffer> b) {
                        (void)b;
                        host_mutex_lock(scan_lock);
                        atomic_store(&scan_past, no);
                        host_cond_broadcast(scan_moved);
                        host_mutex_unlock(scan_lock);
                    }];
                }
                [cb presentDrawable:dr];
                [cb commit];
            }
            host_window_give(NULL);
            if (!dr || atomic_load(&unseen) >= UNSEEN_UNPACED)
                host_sleep_ms(rr_scan_rest_ms());           /* no display paces it */
        }
}

/* the targets of a pass free to be drawn into: neither shown, nor read by a refresh the GPU is still at */
static void scan_room(int keep)
{
    const uint64_t last = rr_scan_room(keep);
    if (atomic_load(&scan_past) >= last)
        return;
    host_mutex_lock(scan_lock);
    while (atomic_load(&scan_past) < last)
        host_cond_wait(scan_moved, scan_lock, HOST_WAIT_FOREVER);
    host_mutex_unlock(scan_lock);
}

/* a picture's pass for the beam's thread, its drawing in this frame */
static void scan_give(const rr_frame *f, const rr_pass *ps, float aspect, rr_glow glow)
{
    const rr_cmd *c = &f->cmds[ps->first];
    size_t i;
    scan_kept[ps->keep].round = c->tex[0] ? slot_texture(c->tex[0], 0) : nil;
    for (i = 0; i < ps->count; i++)
        scan_kept[ps->keep].half[i] = slot_texture(c[i].tex[10], 10);
    scan_kept[ps->keep].pipe = pipe_of(c, KIND_SCREEN, 1);
    scan_ds = ds_of(c, KIND_SCREEN, 0);
    if (!scan_queue)
        scan_queue = [dev newCommandQueue];
    if (!scan_lock) {
        scan_lock = host_mutex_new();
        scan_moved = host_cond_new();
    }
    if (scan_kept[ps->keep].pipe)
        rr_scan_give(f, ps, aspect, glow, frame_no, scan_thread);
}

/* The beam ends, and its last refresh, a whole one, is on the screen: a layer made plain or wide lets go of what waits to be shown,
   and part of a crossing would stay there until the next picture */
#define SCAN_END_MS 100                 /* not waited for longer: nothing is shown */
static void scan_stop(void)
{
    int ms;
    if (!rr_scan_on())
        return;
    rr_scan_stop();
    for (ms = 0; ms < SCAN_END_MS && atomic_load(&seen_to) != atomic_load(&handed_on) && atomic_load(&unseen) < UNSEEN_UNPACED; ms++)
        host_sleep_ms(1);
}

int rr_draw(rr_frame *f)
{
    int paced = 0;
    const rr_pass *beam = windowed && !f->try_w ? rr_scan_pass(f) : NULL;
    trying = f->try_w != 0;
    if (beam)
        scan_room(beam->keep);
    else
        scan_stop();                /* the layer is this thread's again */
    @autoreleasepool {
        /* the layer, held until the frame is committed (iOS lets none be drawn while the app is away) */
        CAMetalLayer *ml = windowed && !trying ? (__bridge CAMetalLayer *)host_window_take(NULL, NULL) : nil;
        if (ml && !beam && ml.maximumDrawableCount != drawables_now())
            ml.maximumDrawableCount = drawables_now();
        id<CAMetalDrawable> dr = nil;
        id<MTLCommandBuffer> cb;
        int ow = 0, oh = 0, show, window, others;
        float aspect = f->aspect;
        size_t i, p;
        int slot;
        rr_glow glow, plain;
        /* this frame's buffers free: the frame that last had them (two before) finished */
        dispatch_semaphore_wait(inflight, DISPATCH_TIME_FOREVER);
        frame_no++;
        slot = (int)(frame_no % FRAMES);
        read_tex = nil;                 /* made again if this frame is read */
        cb = [queue commandBuffer];
        {
            dispatch_semaphore_t s = inflight;
            const uint64_t no = frame_no;
            [cb addCompletedHandler:^(id<MTLCommandBuffer> b) { (void)b; atomic_store(&gpu_past, no); dispatch_semaphore_signal(s); }];
        }
        apply_texops(f, cb, &sbufs[slot]);
        for (i = 0; i < f->nshaders; i++) {
            /* a game's fragment stage, with a program's vertex stage; its code is ours to let go */
            const rr_shader_load *s = &f->shaders[i];
            if (s->id && s->id < MAX_SHADERS && s->size >= 4 && !memcmp(s->code, "MTLB", 4)) {
                /* a library compiled as the game was built: made as it is, nothing compiled here */
                NSError *err = nil;
                dispatch_data_t d = dispatch_data_create(s->code, s->size, NULL, DISPATCH_DATA_DESTRUCTOR_DEFAULT);
                id<MTLLibrary> lib = [dev newLibraryWithData:d error:&err];
                game_fns[s->id] = lib ? [lib newFunctionWithName:@"main0"] : nil;
                if (!game_fns[s->id])
                    fprintf(stderr, "rr: metal: a game's shader %u: %s\n", s->id, err ? [[err description] UTF8String] : "no main0");
            } else if (s->id && s->id < MAX_SHADERS) {
                /* its source (a package made before 6.17), compiled here */
                char *src = (char *)malloc(s->size + 1);
                if (!src)
                    exit(70);
                memcpy(src, s->code, s->size);
                src[s->size] = 0;
                game_fns[s->id] = function_of(src, "a game's shader");
                free(src);
            } else {
                fprintf(stderr, "rr: metal: shader %u past the most\n", s->id);
            }
            if (windowed && s->id && s->id < MAX_SHADERS && game_fns[s->id])
                pipes_ready(s->id);
            free((void *)s->code);
            f->shaders[i].code = NULL;
        }
        f->nshaders = 0;
        glow = plain = rr_glow_of(f, windowed && !trying, 0);
        if (windowed)                   /* read, the picture is what a plain window has */
            plain = (rr_glow){ 0, 0, 1.0f, 1.0f, 0 };
        win_wide = ml != nil && glow.wide;
        if (ml) {
            host_metal_layer_fit(&ow, &oh);
            if (!beam)
                host_metal_layer_wide(win_wide);
        }
        if (ow < 1 || oh < 1) {
            if (windowed && !trying) {
                /* no window to show in now: drawn as before (at the frame's own
                   units before any), not shown; texture targets drawn all the same */
                ow = last_w ? last_w : f->width;
                oh = last_h ? last_h : f->height;
            } else {
                rr_unshown(f, &ow, &oh, &aspect);
            }
            ml = nil;
        }
        if (beam && !ml) {
            rr_scan_stop();
            beam = NULL;
        }
        if (ow < 1 || oh < 1)
            ow = oh = 1;
        /* the window's passes run only where a drawable of this size can be had */
        show = ml && !beam && CGSizeEqualToSize([ml drawableSize], CGSizeMake(ow, oh));
        /* with no window at all and RR_DRAW, or in a frame that is tried, the window's pass runs into a texture kept for it, never
           read or shown */
        if (((draw_all && !windowed) || trying) && has_window(f))
            draw_tex = target(draw_tex, MTLPixelFormatBGRA8Unorm, ow, oh, 1, MTLTextureUsageRenderTarget, 0);
        else
            draw_tex = nil;
        window = show || draw_tex != nil;
        others = window || beam || has_picture(f);      /* an interlaced picture builds up: its passes but the window's always run */
        rr_lights_fit(f, aspect, ow, oh);
        targets_fit(f, ow, oh, window, others, 0);
        last_w = ow;
        last_h = oh;
        last_aspect = aspect;
        last_frame = f;
        ever = 1;

        /* the uniforms, each block given its target's size and samples */
        ubuf = ubufs[slot] = buffer_fit(ubufs[slot], (f->nuniforms + 1) * 256);
        dbuf = dbufs[slot] = buffer_fit(dbufs[slot], (f->data_words + 1) * 4);
        memcpy([dbuf contents], f->data, f->data_words * 4);
        for (p = 0; p < f->npasses; p++) {
            const rr_pass *ps = &f->passes[p];
            id<MTLTexture> to;
            int kind, samples = pass_n(ps), tw = ow, th = oh;
            if ((screen_at(ps) < 0 || sized(ps)) && pass_target(ps, nil, &kind, &to) && to) {
                tw = (int)to.width;
                th = (int)to.height;
            }
            if (ps->target == RR_TARGET_LIGHT) {
                tw = (int)ps->width;            /* its own */
                th = (int)ps->height;
            }
            for (i = ps->first; i < ps->first + ps->count; i++) {
                rr_uniform u = f->uniforms[f->cmds[i].uniform];
                u.f[0][0] = (float)tw;
                u.f[0][1] = (float)th;
                u.f[0][2] = (float)samples;
                u.f[0][3] = 0.0f;               /* the orientation code (rr.h): clip y up, not turned */
                rr_moved(&u, ps, &f->cmds[i], tw, th);
                rr_place(&u, &f->cmds[i], aspect, ow, oh, 0, ps->when == RR_READ ? plain : glow);
                memcpy((char *)[ubuf contents] + (size_t)f->cmds[i].uniform * 256, &u, sizeof u);
            }
        }

        encode(cb, f, ow, oh, aspect, window, others, 0, show ? ml : nil, draw_tex, &dr);
        if (dr) {
#if !TARGET_OS_IPHONE
            {
                uint64_t now = host_ticks_ns(), each = atomic_load(&unseen) < UNSEEN_UNPACED ? refresh_ns() : 0;
                /* half a refresh late or more; a pause (a window hidden, a display changed) is no lateness */
                if (each && taken_ns && now - taken_ns > each + each / 2 && now - taken_ns < 20 * each)
                    atomic_store(&late_ns, now);
                taken_ns = now;
                if (each)
                    [cb addCompletedHandler:^(id<MTLCommandBuffer> b) {
                        uint64_t done = host_ticks_ns();
                        (void)b;
                        if (done - now > each - each / 4)
                            atomic_store(&late_ns, done);
                    }];
            }
#endif
            present_watch(dr, f->update, f->between);
#if TARGET_OS_IPHONE && !TARGET_OS_SIMULATOR          /* the simulator's Metal has no such call, and its display is at 60 */
            [cb presentDrawable:dr afterMinimumDuration:EACH_AT_LEAST];
#else
            [cb presentDrawable:dr];
#endif
            /* paced by the display, but not while it shows none of them (the loop then asks once an update) */
            paced = atomic_load(&unseen) < UNSEEN_UNPACED;
        }
        [cb commit];
        if (trying) {
            [cb waitUntilCompleted];
            f->try_ms = (cb.GPUEndTime - cb.GPUStartTime) * 1e3;
        }
        if (beam)
            scan_give(f, beam, aspect, glow);
        if (windowed && !trying)
            host_window_give(NULL);     /* the layer is the host's for good: nothing kept on it */
    }
    if (beam && rr_scan_on())
        paced = atomic_load(&unseen) < UNSEEN_UNPACED ? rr_scan_wait(beam->refreshes) : 0;
    return paced;
}

int rr_read(uint32_t *argb, int *w, int *h)
{
    size_t p;
    int window = 0;
    *w = last_w;
    *h = last_h;
    if (!ever || !last_frame)
        return 0;
    for (p = 0; p < last_frame->npasses; p++)
        window |= last_frame->passes[p].target == RR_TARGET_WINDOW;
    if (!window)
        return 0;
    if (argb) {
        @autoreleasepool {
            id<MTLCommandBuffer> cb;
            id<MTLBlitCommandEncoder> b;
            size_t bytes = (size_t)last_w * (size_t)last_h * 4;
            int pic;
            /* no frame's buffers written: the last frame's are read as it left them, after it on the GPU; its own
               command buffer waited for, and so everything before it */
            if (!rbuf || [rbuf length] < bytes)
                rbuf = [dev newBufferWithLength:bytes options:MTLResourceStorageModeShared];
            /* the last frame's passes again (its buffers are as it left them), the window's into a texture of the window's size */
            /* the window's pass again; the others' too, but of an interlaced picture, whose picture is already this frame's */
            pic = has_picture(last_frame);
            win_wide = 0;
            targets_fit(last_frame, last_w, last_h, 1, !pic, 1);
            read_tex = target(read_tex, MTLPixelFormatBGRA8Unorm, last_w, last_h, 1, MTLTextureUsageRenderTarget, 0);
            cb = [queue commandBuffer];
            encode(cb, last_frame, last_w, last_h, last_aspect, 1, !pic, 1, nil, read_tex, NULL);
            b = [cb blitCommandEncoder];
            [b copyFromTexture:read_tex sourceSlice:0 sourceLevel:0 sourceOrigin:MTLOriginMake(0, 0, 0)
                    sourceSize:MTLSizeMake((NSUInteger)last_w, (NSUInteger)last_h, 1) toBuffer:rbuf destinationOffset:0
               destinationBytesPerRow:(NSUInteger)last_w * 4 destinationBytesPerImage:bytes];
            [b endEncoding];
            [cb commit];
            [cb waitUntilCompleted];
            /* BGRA bytes are 0xAARRGGBB words */
            memcpy(argb, [rbuf contents], bytes);
            read_tex = nil;
        }
    }
    return 1;
}
