/*
 * rr.h: the renderer, the same for every GPU API. It knows textures, render
 * targets, depth, stencil, blend state, geometry and shaders, and nothing of
 * any console. The engine fills a frame on the game thread: what changed in
 * its textures, the words its draws read, their uniforms, and passes of
 * draws. A backend runs the frame on the render thread, in order, and shows
 * it. Everything runs on the render thread but rr_open, which runs on the
 * system thread after the window opens. Two frames may be on the GPU at once
 * (6.23): a backend keeps two frames' worth of what it writes for one, and
 * lets go of what a frame may still use only once the GPU is past it.
 *
 * Targets. The window target is the window itself: the window's size,
 * multisampled (rr_samples) with depth and stencil, cleared when its pass
 * begins and resolved straight into the window's drawable when it ends.
 * With no drawable (a window that is gone or hidden, or none: headless, but
 * for RR_DRAW) the window's pass does not run; and when the frame has no pass into the picture
 * target, no pass but a texture's and a light target's does (what only the
 * window's pass reads is left out with it). A frame that has one is an interlaced picture, state
 * that builds up from one picture to the next: all its passes but the
 * window's run on every picture, drawable or not. The frame target and the two extra targets
 * are made the same way, multisampled with depth and stencil, but resolved
 * into textures of their own (RR_TEX_FRAME, RR_TEX_EXTRA0, RR_TEX_EXTRA1)
 * for a later pass to read. The picture target is the window's size, one
 * sample a pixel, and keeps what was drawn into it from one frame to the
 * next (RR_TEX_PICTURE). A side target (RR_TARGET_SIDE, the pass's `layer` of
 * RR_SIDES) is a window-sized target made the same way with the pass's own
 * `samples`, resolved into its own texture (RR_TEX_SIDE0 - layer); with
 * `samples` 1 it is not multisampled and is drawn straight into its texture.
 * It is cleared to the pass's colour, turned like the other window-sized
 * targets, and run again for a read like the extra ones. A side target whose
 * pass gives it a size of its own (`width`, `height`) is made that size
 * instead, never turned (code 0 or 1, as a texture target's), and feeds the
 * frame's textures, not the window: its pass runs on every frame, drawable or
 * not, and is not run again for a read, as a texture's. A target is made
 * when passes draw into it, and let go of after some frames in which none does.
 * A light target (RR_TARGET_LIGHT, the pass's `layer` of RR_LIGHTS) holds
 * linear light: four 16-bit floats a pixel, which every device here can
 * filter and blend, one sample, no depth or stencil, of the size its pass
 * gives (`width`, `height`) and never turned (code 0 or 1). It keeps what was
 * last drawn into it, so a frame may read what one before drew: its pass runs
 * on every frame, drawable or not, and is not run again for a read. One never
 * drawn into reads 0. Not multisampled, its pass has no draw that uses depth.
 * A texture target is one of the frame's textures made with RR_TEX_TARGET.
 * A pass into the picture or a texture clears it to the pass's colour, or
 * keeps what it held (`load`; a target just made, and neither written nor
 * drawn into since, is cleared; a write keeps its texels, the frame's order
 * holding); a colour texture made with RR_TEX_MIPS has its smaller levels
 * made from the first when a pass into it asks (`mips`). A
 * texture made with RR_TEX_ARRAY has `layers` layers; a pass draws into one
 * of them (`layer`), and makes that layer's smaller levels. A texture just
 * made reads 0 in every texel, level and layer until it is written or drawn
 * into, on every backend; so does a binding with no texture.
 *
 * Orientation. Where the display is turned from the picture (a phone held
 * sideways), the window and every window-sized target take the display's own
 * extent and are drawn turned (the uniform block's code, below): the backend
 * is told no more than that, and turns each viewport and scissor with the
 * draws. Their pixels line up with one another, so a pass reads another's
 * target at its own pixel. rr_read gives the picture unturned.
 *
 * Reading. Nothing of a frame is kept for rr_read but the frame itself: the
 * backend keeps a reference to the last frame it ran (its owner leaves it
 * whole until a later frame has been run), and rr_read runs that frame's
 * passes again, the window's into a texture of the window's size, and reads
 * that; of a frame with a pass into the picture target only the window's pass
 * is run again (the picture is already that frame's).
 *
 * Spaces. A draw in RR_SPACE_VIEW is in the frame's own units (width x
 * height), shown at its aspect, centred in the target and as large as fits
 * (rr_view): the viewport. With no window and no RR_SIZE, the window-sized
 * targets are the units themselves and are filled; a texture target is
 * placed the same way with a window or without. RR_SPACE_TARGET covers the
 * whole target.
 *
 * Programs. A program is a vertex and a fragment stage, compiled into the
 * backend (rr_spv.h, rr_msl.h, rr_dxil.h, from src/render/shaders), or for
 * Direct3D 11 its HLSL (rr_hlsl.h), compiled when the renderer opens. It reads
 * the draw's uniform block (binding 0), the frame's words (binding 1) and up
 * to eleven textures (bindings 2-12): binding 2 sampled at its texels, bindings
 * 3 and 4 with their levels (a sampler of linear, anisotropic filtering is set for a game's own
 * shader; the engine's programs read them with texelFetch at a level they choose, Cathode's filtered at level 0): 3 the
 * texture repeating, 4 transparent outside it; bindings 5-7 integer
 * textures read at their texels; bindings 8, 9 and 10 arrays of layers,
 * filtered: 8 repeating, 9 and 10 transparent outside; a texture of
 * another kind than its binding's reads as nothing there; 11 and 12 colour
 * textures, 11 filtered as 4 is, 12 read at its texels. It
 * draws `vertices` vertices of each of `instances` instances, with nothing
 * in vertex buffers, as triangles. A game's shader takes the place of a
 * program's fragment stage.
 *
 *   RR_SIZE=WxH   with no window: the target's size (default: the frame's units)
 *   RR_DRAW=1     with no window: every frame's passes run as for a window, the window's
 *                 into a texture kept for it and never read or shown (to time the drawing
 *                 without a display); read once, at rr_open; a window ignores it
 *   RR_HDR=N      with no window: a picture shader drawn as for a display that shows N times its
 *                 white, and dimmed N times so that a read holds all of it; a window ignores it
 *   RR_SCAN=N     with no window: Cathode's beam takes N pictures to cross the screen, as on
 *                 a display that shows N to one of the tube's, and a read holds each; a window ignores it
 *   RR_SCAN_PART=P  with RR_SCAN: the crossings begin that part of a refresh, 0 to 1, after one does
 *   RR_STEADY=1   Cathode's picture does not swell when it is suddenly brighter, for tests that compare
 *                 pictures; read once, at nshvc_run
 */
#ifndef RR_H
#define RR_H

#include <stddef.h>
#include <stdint.h>

#define RR_SIDES 31             /* the most side targets a frame draws into */
#define RR_LIGHTS 36            /* the most light targets a frame draws into */
#define RR_PROGRAMS 39          /* programs compiled into the backend */
#define RR_CLIP_PROGRAM 17      /* the engine's instanced mesh program (programs.h P_LIST_MESH): its vertex stage writes clip distances, which a Vulkan device without shaderClipDistance lacks: it is then left out and its draws skipped */
#define RR_SHOW 19              /* a texture copied a pixel for a pixel (binding 2, the target's size; i[0].y mirrored, then i[0].x quarter turns clockwise: the engine sets neither, the backend does where it gives an interlaced picture back unturned) */
#define RR_MIPS 20              /* a level made from the one before (binding 2): each texel the mean of four, rounded half up in the shader, the same on every GPU */
#define RR_MIPS_LAYER 21        /* the same for a layer of an array (binding 2, an array of one layer) */
/* The picture shaders' (nshvc_picture_shader_set), each one's together, in the order the engine runs them. Cathode's, the television
   (shaders/cathode/cathode.glsl): */
#define RR_CATHODE_LINES 23     /* the picture as the tube's lines, continuous along each, and turned to light */
#define RR_CATHODE_VIDEO 24     /* the set's trap, for a scene with anything finer than the picture's dots */
#define RR_CATHODE_GUN 25       /* the beam along each line: the light that lands and how tall its spot is, and what the phosphor still holds */
#define RR_CATHODE_GLASS 26     /* light spread in the faceplate, in steps */
#define RR_CATHODE_SCREEN 27    /* the lines, the slots and the glass in the window, at its own pixels */
#define RR_PEEL 28              /* no shader's own: the dots that show one layer, marked for the scene to be drawn again without it there */
#define RR_CATHODE_VEIL 29      /* a layer's cover of every other dot evened out over what lies behind it */
#define RR_CATHODE_DOTS 30      /* the set's trap, a texel a dot, or three where edges lie between dots */
#define RR_CATHODE_WEAVE 31     /* those texels, and which are a dither's grid */
#define RR_CATHODE_WAVE 32      /* and the wave of every other dot about each */
#define RR_CATHODE_LAID 33      /* what lies over the scene, put on it */
#define RR_CATHODE_WOVEN 34     /* how much of a dither each of the grid's dots is in */
#define RR_CATHODE_TUBE 35      /* the tube's light at the window's own pixels, kept for the refreshes the beam crosses the screen in */
#define RR_CATHODE_BEAM 36      /* the light each line gives the window's pixels, a texel for all of a line's in one of its columns */
#define RR_CATHODE_SCAN 37      /* RR_CATHODE_TUBE's light in the window, as much of it as the beam has lit in one refresh */
/* what a backend has to know of them, and all it does: whether a program is one of a picture shader's, whose draws it gives the
   picture's place in the window (rr_window.h rr_place), and whether it is the last of one, which draws the window; that, and what works out
   the light it shows, are given what the window can show */
static inline int rr_picture_shader_program(int program) { return program >= RR_CATHODE_LINES && program <= RR_CATHODE_SCAN; }
static inline int rr_picture_shader_last(int program) { return program == RR_CATHODE_SCREEN || program == RR_CATHODE_SCAN; }
static inline int rr_picture_shader_lit(int program) { return rr_picture_shader_last(program) || program == RR_CATHODE_TUBE || program == RR_CATHODE_BEAM; }
static inline int rr_picture_shader_packs(int program) { return program == RR_CATHODE_TUBE; }     /* its light target has 10 bits a channel, 0 to 1, and not the others' 16-bit floats */
static inline int rr_picture_shader_fills(int program) { return program == RR_CATHODE_BEAM ? 3 : program == RR_CATHODE_GUN ? 2 : 1; }  /* the light targets it draws at once (rr_pass.more) */
#define RR_KEEPS 4              /* the sets of targets a pass run at every refresh has to read from (rr_pass.keep) */
#define RR_SCAN_FROM_HZ 119.0f  /* the display is at 120 or more (119.88 is a television's), or no pass is run at every refresh */
#define RR_LIGHTS_AT_ONCE 3     /* the most light targets one pass fills */
enum { RR_ALWAYS, RR_SHOWN, RR_READ };  /* rr_pass.when */
#define RR_TEX_SLOTS 11         /* bindings 2, 3, 4: colour textures; 5, 6, 7: integer textures; 8, 9, 10: colour arrays; 11, 12: colour textures */

/* texture formats */
enum { RR_R8U, RR_R32U, RR_BGRA8, RR_RGBA16F, RR_RGB10A2 };        /* the last two a light target's alone, never a texture op's */
#define RR_TEX_TARGET 1         /* a texture drawn into */
#define RR_TEX_MIPS 2           /* with every smaller level, down to 1 x 1 (colour only) */
#define RR_TEX_ARRAY 4          /* an array of layers (colour only) */
/* textures that are no texture of the frame's: the targets, resolved (the window's own is no texture to read) */
#define RR_TEX_EXTRA0 (-1)
#define RR_TEX_EXTRA1 (-2)
#define RR_TEX_FRAME (-3)
#define RR_TEX_PICTURE (-4)
#define RR_TEX_SIDE0 (-5)       /* side target k's: RR_TEX_SIDE0 - k, k < RR_SIDES */
#define RR_TEX_LIGHT0 (RR_TEX_SIDE0 - RR_SIDES)     /* light target k's: RR_TEX_LIGHT0 - k, k < RR_LIGHTS */

/* pass targets */
enum { RR_TARGET_FRAME, RR_TARGET_EXTRA0, RR_TARGET_EXTRA1, RR_TARGET_TEXTURE, RR_TARGET_PICTURE, RR_TARGET_WINDOW, RR_TARGET_SIDE, RR_TARGET_LIGHT };

/* blend states: what a draw does to the colour there; rgba the target's, s the draw's */
enum {
    RR_BLEND_REPLACE,           /* rgba = s */
    RR_BLEND_NOCOLOUR,          /* nothing written */
    RR_BLEND_OVER,              /* rgba = s + rgba * (1 - s.a): premultiplied */
    RR_BLENDS
};
/* depth: off; tested "nearer or equal" and written; or tested the same and not written (RR_DEPTH_KEEP); or written
   without a test (RR_DEPTH_SET, 6.25: a list's depth cleared for the next). Nearer is less,
   unless the pass says `depth_greater` (below): then nearer is greater. Of equal depths the later draw wins either way */
enum { RR_DEPTH_OFF, RR_DEPTH_LEQUAL, RR_DEPTH_KEEP, RR_DEPTH_SET, RR_DEPTHS };
/* which triangles a draw leaves out, by their winding as the draw's view has them (x right, y down, in the draw's own
   units), whatever the backend's clip space and the display's turns and mirror do to it: RR_CULL_BACK those whose
   winding is not the front's, RR_CULL_FRONT those whose is */
enum { RR_CULL_NONE, RR_CULL_BACK, RR_CULL_FRONT };
/* stencil, with the draw's masks and reference:
   EQUAL     drawn where (stencil & read_mask) == ref
   EQUAL_INC the same, and where drawn or hidden by depth, stencil + 1 under write_mask
   SET       stencil = ref under write_mask
   MARK      drawn where (stencil & read_mask) == (ref & read_mask), and where drawn (depth passed too), stencil = ref under
             write_mask: what a draw covered, marked (6.21) */
enum { RR_STENCIL_OFF, RR_STENCIL_EQUAL, RR_STENCIL_EQUAL_INC, RR_STENCIL_SET, RR_STENCIL_MARK, RR_STENCILS };
/* RR_SPACE_RASTER: a picture shader's, an overlay (programs.h P_OVERLAY) in a target that holds the picture's view alone,
   whatever its size: the backend turns its corners, f[4] and f[5].xy, from the window's pixels to the target's (rr_window.h
   rr_place) */
enum { RR_SPACE_VIEW, RR_SPACE_TARGET, RR_SPACE_RASTER };

/* a draw's uniform block: 256 bytes. f[0] is the backend's: the target's
   width, height (unturned: see below), samples a pixel, and a code, a whole
   number: bit 0 set if the API's clip y is down (else up), bits 1-2 the
   quarter turns clockwise and bit 3 the mirroring, left to right first, that
   a window-sized target is drawn with where the display is turned from the
   picture, and bit 4 that the draw is moved (rr_moved: f[0] is then its own); the rest is the program's. A texture
   target is never turned. A window-sized target's own size is the turned
   one: width and height in f[0] are the picture's orientation's, which
   normalise the units, and the backend turns the draw's viewport and
   scissor with it. */
typedef struct rr_uniform {
    float f[8][4];
    int32_t i[8][4];
} rr_uniform;

typedef struct rr_cmd {
    uint8_t program, blend, depth, stencil;
    uint8_t read_mask, write_mask, ref;
    uint8_t space, scissor;     /* scissor: kept to the rectangle in f[2] (x0, y0, x1, y1, the space's units) */
    uint8_t cull, front_ccw;    /* RR_CULL_*, and whether the front is counter-clockwise (1) or clockwise (0) in the draw's view */
    float bias, slope;          /* depth bias, nearer when positive, whatever the depth holds: `bias` whole steps of the depth's
                                   smallest (rounded to a whole number), and `slope` times the triangle's depth slope a pixel,
                                   as a GPU's polygon offset; the backend gives it the sign that is nearer for the pass's
                                   compare. Steps are those of the format the pass's depth has: float in a pass with
                                   `depth_own`, and in the screens' where rr_depth_float() (Metal and Direct3D 12 and 11
                                   always, since 6.21); else 24 bits (a Vulkan device without a float depth with stencil) */
    uint16_t shader;            /* a game's shader in place of the fragment stage; 0 none */
    uint32_t uniform;           /* its block in the frame's */
    int32_t tex[RR_TEX_SLOTS];  /* the frame's textures, or RR_TEX_EXTRA*; 0 none */
    uint32_t vertices, instances;
    uint16_t only[4];           /* kept to this rectangle of the target's pixels (x0, y0, x1, y1) as well, in a light target or a side target
                                   with a size of its own; all 0: everywhere */
    float aside, down;          /* in RR_SPACE_TARGET, of a pass with `tall`: moved right and down this many pixels: by part of one, what lies
                                   at its pixels' middles moves the other way. A draw moved its own way has a uniform block of its own */
    float depth_max;            /* (6.21) the depth clip z 1 is put at, as a viewport's far depth (its near 0): the draw's depths
                                   scaled by it after clipping, bias and its steps with them; 0 is 1. A power of two keeps
                                   every float depth exact, their order as the draw gave it */
} rr_cmd;

typedef struct rr_pass {
    uint8_t target;
    uint8_t load, mips;         /* keep what the target held; then make a texture's smaller levels */
    uint8_t depth_own;          /* RR_TARGET_SIDE's: its depth is 32-bit float, the clip z the draws give kept as it is (the
                                   whole range 0 to 1), without stencil: a pass of draws that use no stencil. Only where
                                   rr_depth_own() */
    uint8_t depth_greater;      /* with depth_own: nearer is greater or equal (else less or equal); (6.21) in a pass into the
                                   window, frame or extra targets, the same, its depth cleared to 0 (else 1) */
    float depth_clear;          /* with depth_own: the depth it is cleared to (the farthest: 1 for less, 0 for greater) */
    uint32_t texture, layer;    /* RR_TARGET_TEXTURE's, and its layer if an array; RR_TARGET_SIDE's, which of RR_SIDES; RR_TARGET_LIGHT's, of RR_LIGHTS */
    uint32_t samples;           /* RR_TARGET_SIDE's samples a pixel (1, 2, 4, 8, 16: at most rr_samples_at_most's); RR_TARGET_WINDOW's 1: its
                                   draws have no edges to smooth, and a backend may draw them with one (Metal does), else 0 */
    uint32_t width, height;     /* RR_TARGET_SIDE's size of its own, not turned; 0: the window's. RR_TARGET_LIGHT's size; width 0: the picture's in the
                                   window, a texel a pixel, not turned, or with a height one of so many equal parts of it, rounded up (rr_window.h rr_lights_fit) */
    uint32_t rows;              /* with RR_TARGET_LIGHT's width 0: not that height but this many rows; 0 not */
    uint8_t more;               /* RR_TARGET_LIGHT's: how many of the light targets after `layer`, at most RR_LIGHTS_AT_ONCE - 1, its draws fill as well,
                                   each with the program's next result */
    uint8_t when;               /* RR_SHOWN: not run when a game reads the picture of a window, which is steady and has no light above its white
                                   (rr_window.h rr_glow); RR_READ: run only then, in that one's place. With no window a read is as shown */
    uint8_t round;              /* RR_TARGET_SIDE's: what is seen only round the picture, where it does not fill the window. Not drawn where it does */
    uint8_t refreshes, keep;    /* RR_TARGET_WINDOW's, refreshes over 1: the pass is run again at each refresh of the display, by itself, whatever
                                   becomes of the frames after it (rr_scan.h), for as many of them as `refreshes` for each frame: a crossing.
                                   Each time, its draws' f[5].x and .y are the part of the crossing that refresh lasts, and binding 11 is what
                                   the pass of the frame shown before had for binding 12. Draws of a triangle pair at most, without depth or a
                                   scissor. The light and side targets it reads are the set `keep`'s, of RR_KEEPS: no frame may draw into them
                                   but one whose own such pass has the same `keep`, and it waits until they are no longer shown. rr_draw
                                   returns once a crossing begins. With no window it is run once, as it is */
    float from_hz;              /* and only while the display is at this many refreshes a second or more (host_display_rate) */
    uint32_t tall;              /* the height its draws in RR_SPACE_TARGET have there, in pixels; 0: the target's. It then holds a whole number of
                                   them, one below another (rr_cmd.down) */
    float clear[4];             /* the colour it is cleared to */
    size_t first, count;        /* its draws */
} rr_pass;

/* A draw in a target of tw x th that is moved (rr_cmd.aside and down), or that has a part of its height, is moved by its vertex
   stage: f[0] is how far, in the target's -1 to 1, then the samples, then the orientation code with bit 4 and, from bit 5 on, how
   many pictures the target holds (common.glsl oriented). Its viewport is the target like any other draw's, and its `only` is what
   keeps it to its place. A viewport moved by part of a pixel, or larger than the target, is not to be had everywhere: a Radeon
   leaves out the last pixel of one that ends within it, and Intel's Direct3D 12 driver cuts what is drawn with a stencil in one
   that goes past the target's right or bottom edge */
static inline void rr_moved(rr_uniform *u, const rr_pass *ps, const rr_cmd *c, int tw, int th)
{
    if (!ps->tall || c->space != RR_SPACE_TARGET)
        return;
    u->f[0][0] = 2.0f * c->aside / (float)tw;
    u->f[0][1] = 2.0f * c->down / (float)th;
    u->f[0][3] += (float)(16 | (th / (int)ps->tall) << 5);
}

/* a texture made (or made again, its contents lost) or written: a write's
   texels are rows of w texels, tightly packed, at `at` in the upload bytes */
enum { RR_TEX_CREATE, RR_TEX_WRITE };
typedef struct rr_tex_op {
    uint32_t id;
    uint8_t op, format, flags;
    uint32_t x, y, w, h;        /* a creation's size is w x h */
    uint32_t layers;            /* an array's, at its creation */
    size_t at, bytes;           /* a write's texels in the upload bytes, and how many bytes they are */
} rr_tex_op;

/* a game's shader made since the last frame: the backend's own compiled form;
   as many in a frame as the game loads (all of its init is one frame) */
typedef struct { uint32_t id; const void *code; size_t size; } rr_shader_load;

typedef struct rr_frame {
    rr_tex_op *texops;
    size_t ntexops, cap_texops;
    uint8_t *upload;
    size_t upload_bytes, upload_cap;
    rr_shader_load *shaders;
    uint32_t nshaders;
    size_t cap_shaders;
    uint32_t *data;             /* binding 1's words */
    size_t data_words, data_cap;
    rr_uniform *uniforms;
    size_t nuniforms, cap_uniforms;
    rr_pass *passes;
    size_t npasses, cap_passes;
    rr_cmd *cmds;
    size_t ncmds, cap_cmds;
    int width, height;          /* RR_SPACE_VIEW's units */
    float aspect;               /* the shape they are shown at, width over height; <= 0 the whole target */
    uint64_t update;
    float between;
    int try_w, try_h;           /* 0, or the size it is only tried at: drawn all through, the window's pass too, with nothing shown, and finished
                                   when rr_draw returns, which then has put here: */
    double try_ms;              /* how long the GPU was at it, in milliseconds */
} rr_frame;

/* whether a light target's pass is of a program whose light is packed (rr_picture_shader_packs) */
static inline int rr_light_packs(const rr_frame *f, const rr_pass *ps) { return ps->count && rr_picture_shader_packs(f->cmds[ps->first].program); }

/* the samples a pixel of the window, frame and extra targets have: 4 where the
   device has them for the formats the screens use, else fewer (8 doubled the
   bandwidth of every window-sized target on a GPU that keeps its samples in
   memory, an integrated one most of all, for edges no smoother to see at the
   window's resolution); fixed when the renderer opens (after it, any thread) */
int  rr_samples(void);
/* the largest count of samples a pixel the device supports (for those formats)
   that is not above n; 1 always is */
int  rr_samples_at_most(int n);
/* (6.21) whether the window, frame and extra targets' depth is 32-bit float, with its stencil: Metal and Direct3D 12 and 11
   always; a Vulkan device may lack it (then 24 bits). Fixed when the renderer opens */
int  rr_depth_float(void);
/* whether a side target can have a depth of its own (rr_pass.depth_own): a 32-bit float depth, no stencil. Metal and
   Direct3D 12 and 11 always (their frame depth is, or must be able to be, that format); a Vulkan device may lack it. Fixed
   when the renderer opens */
int  rr_depth_own(void);
int  rr_shifts(void);            /* rr_cmd.aside and .down are kept to a 256th of a pixel (a Vulkan device may keep less) */
/* the file extension of this backend's compiled shaders */
const char *rr_shader_ext(void);
/* the extension of a shader's source, which the backend compiles itself where no compiled one is found; NULL none
   (Metal's: a package made before 6.17 holds only that) */
const char *rr_shader_ext_source(void);
int  rr_open(void);             /* 0 when it cannot run here */
void rr_close(void);
const char *rr_name(void);
/* runs the frame and shows it; the refreshes of the display each frame is on it for if that paced it (1, or rr_pass.refreshes), 0 if
   nothing waited */
int  rr_draw(rr_frame *f);
/* the window went or came between frames (host_window_watch): anything kept
   on a window that went let go now, not at the next frame */
void rr_window(void);
/* the last frame run, as the window shows it (or would), 0xFFRRGGBB, top row
   first; 0 when none. *w, *h its size; argb NULL only asks the size. It runs
   the frame's passes again: nothing is kept on a frame nobody reads */
int  rr_read(uint32_t *argb, int *w, int *h);

#endif
