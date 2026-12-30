/* picture.h: what picture.c (the game's picture calls and its objects) and
 * compose.c (the picture's capabilities as the renderer's draws) share. */
#ifndef ENGINE_PICTURE_H
#define ENGINE_PICTURE_H

#include <stdint.h>
#include "nshvc/nshvc.h"
#include "rr.h"

#define ENG_OBJECTS 4096
#define ENG_RGB 0x1000000u      /* a palette entry past 15 bits: ENG_RGB | 0xRRGGBB */

#define ENG_FADES 0x80000000u   /* a row of eng_picture's fade that has one */

/* objects, each a texture */
/* R8U: `cols` tiles a row, 8 * tpp texels a side; tile0 the texel at each of
   tile 0's 8 x 8 pixels' centres (Mode 7's outside), changed with tile0_gen */
typedef struct { uint32_t tex, count, bpp, tpp, cols, gen, tile0_gen; uint8_t tile0[64]; uint32_t *cls; } eng_tiles;
/* cls: each tile's class, two bits a tile, 16 a word, kept when the tile is written (once, never per
   picture): ENG_TILE_BLANK every texel 0, ENG_TILE_SOLID none 0, ENG_TILE_MIXED both; a tile never written is blank */
enum { ENG_TILE_BLANK, ENG_TILE_SOLID, ENG_TILE_MIXED };
typedef struct { uint32_t tex, w, h, gen; } eng_map;                      /* R32U: tile | palette << 16 | priority << 19 | hflip << 20 | vflip << 21 */
typedef struct { uint32_t tex, w, h, format; } eng_image;                 /* BGRA8, or R8U indexed */
extern eng_tiles eng_tiles_of[ENG_OBJECTS];
extern eng_map eng_maps_of[ENG_OBJECTS];
extern eng_image eng_images_of[ENG_OBJECTS];
extern uint32_t eng_ntiles, eng_nmaps, eng_nimages;
const uint32_t *eng_map_entries(uint32_t id);    /* a map's entries as its texture has them, a row after the other */

/* a draw list: filled by the game or by a job given it */
typedef struct {
    uint32_t first, count, lines;
    uint32_t mesh, ninst, moff; /* an instanced mesh (nshvc_draw_mesh): its id, its instances, and where its view's words
                                   (ENG_VIEW_WORDS) and then its instances' (4 each) start in the list's mesh words; the
                                   mesh's vertices are the mesh's, `count` is its count when drawn */
    uint8_t cull, front_ccw, keep;   /* the list's draw state when this was drawn (triangles and meshes) */
    uint8_t front;              /* an image (nshvc_draw_image): at the list's nearest depth, whichever end that is when it is composed */
    float bias, slope;
    uint32_t image;             /* full colour or indexed (through the row's palette), or 0 */
    uint32_t shader;
    float inputs[8];
} eng_list_cmd;
typedef struct {
    uint32_t w, h, rule, samples;     /* samples: asked for, 1, 2, 4, 8 (the default) or 16 */
    nshvc_vertex *v;
    size_t nv, cap_v;
    eng_list_cmd *cmd;
    size_t nc, cap_c;
    float *mw;                  /* the mesh commands' view and instance words, as floats */
    size_t nmw, cap_mw;
    nshvc_draw_state state;     /* what triangles and meshes drawn now take; zero after a clear */
    uint32_t own;               /* a depth of its own */
    uint32_t order;             /* nshvc_depth_order */
} eng_list;
#define ENG_VIEW_WORDS 20
/* a mesh: its vertices, six words each (x, y, z, u, v, colour), in an R32U texture 1024 words wide, kept between pictures */
typedef struct { uint32_t tex, max, count; } eng_mesh;
#define ENG_MESH_WIDTH 1024
/* Mode 7's plane, texels a side: the console's, and the most, the GPU's largest texture (6.26, nshvc_mode7's whole_map) */
#define ENG_PLANE 1024
#define ENG_PLANE_MOST 16384
extern eng_mesh eng_meshes_of[ENG_OBJECTS];
extern uint32_t eng_nmeshes;
#define ENG_LISTS 256
extern eng_list eng_lists_of[ENG_LISTS];
extern uint32_t eng_nlists;

/* the picture's settings as they stand on a row, as line changes make them */
typedef struct {
    int m, b3, hires, bright, bright_sub, blank, sprites_main, sprites_sub;
    nshvc_layer l[4];
    nshvc_mode7 m7;
    nshvc_windows w;
    nshvc_blend b;
    int anchor[4];              /* the line each layer's mosaic started at */
    int no_sprites;             /* no sprites on this row: nshvc_limits.blank_hides_sprites and the line above
                                   blanked (picture.c build) */
    int pal;                    /* the palette's version */
    int fade;                   /* (6.38) not 0: the fixed colour is the row's in set fade - 1 of eng_picture's fade */
} eng_state;

typedef struct { int x0; uint32_t state; } eng_part;   /* from screen column x0 on */
typedef struct { uint32_t first, count; } eng_row;

typedef struct { uint32_t image; float corners[6]; float alpha; } eng_overlay;
typedef struct { uint32_t list, image; } eng_to_image;     /* a list drawn into an image (6.16) */

/* the picture as draw left it */
typedef struct {
    int w, h, ox, oy, lines, interlace;
    int show_l, show_r, show_t, show_b;
    nshvc_limits limits;
    const eng_row *rows;        /* h of them */
    const eng_part *parts;
    const eng_state *states;
    const uint32_t *fade;       /* (6.38) h of them: the fixed colour in the middle of each row, 10 bits a channel in 32nds of a
                                   5-bit step, with ENG_FADES; 0 where the row has none. NULL: no row has */
    int fade_steep;             /* (6.39) some of them change by more than the display's least step from a row to the next */
    int fade_sets;              /* so many such, one after another: the game's (nshvc_fixed_fade), then picture.c shades_smooth's */
    const uint32_t *palettes;   /* 256 0xFFRRGGBB a version */
    int npalettes;
    const uint32_t *ext_rows;   /* entries 256 on (6.8): ext_pages rows of palette_tex a version (those of the page's 256 entries), or NULL */
    int ext_pages;
    uint32_t palette_tex;
    const nshvc_sprite *sprites;
    uint32_t nsprites, sprite_first;
    int obj_interlace;          /* OBJ interlace: sprites half as high, every other row of each, by field */
    const eng_overlay *overlays;
    const eng_to_image *to_images;  /* in the order the game asked */
    uint32_t nto_images;
    int plain;                  /* (6.25) a picture of draw lists alone (nshvc_picture_lists): the lists, in order; no rows,
                                   parts, states, palette versions or sprites */
    const uint32_t *lists;
    uint32_t nlists;
    uint32_t over;              /* 0xAARRGGBB blended over them by its alpha */
} eng_picture;

/* the picture shader that is on, if any, has stepped shades drawn smooth (picture_shader.c) */
int eng_shader_smooths(void);

/* a texture's id, never used before */
uint32_t eng_texture_id(void);
/* records a texture's creation, or a write of its texels (returned: w * h *
   bytes a texel to fill) in the frame being filled */
void eng_texture_create(rr_frame *f, uint32_t id, uint32_t w, uint32_t h, int format, int flags);
/* an array of `layers` colour layers */
void eng_texture_array(rr_frame *f, uint32_t id, uint32_t w, uint32_t h, uint32_t layers, int flags);
uint8_t *eng_texture_write(rr_frame *f, uint32_t id, uint32_t x, uint32_t y, uint32_t w, uint32_t h, int bytes);

/* the game thread: the frame being filled */
void eng_picture_init(void);
void eng_picture_begin(void);           /* draw is about to run */
rr_frame *eng_picture_end(void);        /* draw has returned: the finished frame */

/* the picture's draws, into f (compose.c) */
void eng_compose(rr_frame *f, const eng_picture *p);

#endif
