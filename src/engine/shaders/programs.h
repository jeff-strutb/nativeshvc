/* programs.h: the engine's programs on the renderer (rr.h), for C and GLSL
 * alike: their numbers, and the stencil bits the picture uses. Each
 * program's uniforms are described at its source. */
#ifndef ENGINE_PROGRAMS_H
#define ENGINE_PROGRAMS_H

#define P_FILL 0        /* rectangles of one colour */
#define P_TILES 1       /* a tile layer's stretches of tiles with some texels 0: a rectangle each, the tiles found by the fragment stage */
#define P_BLOCKS 2      /* a layer under mosaic: its rectangle, the blocks found by the fragment stage */
#define P_MODE7 3       /* Mode 7's plane, textured through its matrix */
#define P_SPRITES 4     /* sprites: an instance each */
#define P_IMAGE 5       /* an image as a layer */
#define P_LIST 6        /* a draw list's triangles */
#define P_LINES 7       /* a draw list's lines, as quads a list pixel wide */
#define P_FIELD 8       /* rectangles of a texture copied pixel for pixel: an interlaced picture's field */
#define P_PLANE 9       /* Mode 7's plane drawn from its map and tiles into a texture */
#define P_TINT 10       /* Mode 7's plane (or its tile 0) in colour, with its smaller levels */
#define P_OVERLAY 11    /* an overlay in window pixels */
#define P_PLACED 12     /* a draw list drawn into a side target, placed where its layer is */
#define P_TILES_SOLID 13 /* a tile layer's stretches of solid tiles (no texel 0): tiles.vert, a fragment stage that rejects nothing */
#define P_SPRITES_SOLID 14 /* sprites all of whose tiles are solid: sprites.vert, a fragment stage that rejects nothing */
#define P_SPRITES_P2 15 /* sprites from a tile set whose texels a side and tiles a row are powers of two: shifts for the divisions */
#define P_SPRITES_SOLID_P2 16 /* both */
#define P_LIST_MESH 17  /* a draw list's instanced mesh: projected in the vertex stage, list.frag's fragment stage */
#define P_STRAIGHT 18   /* a draw list's side target, resolved, copied into the image it is drawn into (6.16): straight alpha */
#define P_IMAGE_DOTS 22 /* a finished picture, a texel a dot, enlarged into the window (after the renderer's own, rr.h RR_SHOW to RR_MIPS_LAYER) */
#define P_IMAGE_CELLS 38 /* the same of one with a texel for each stretch of a dot (after the picture shaders' programs) */

/* the stencil's bits in a screen's target */
#define SB_SPRITE 1     /* a sprite's pixel is here: those after it are hidden */
#define SB_STRIPE 2     /* a hires row's even half-column: the sub screen's */
#define SB_GROUP 4      /* the rows of one state, drawn together */
#define SB_LAYER0 8     /* inside layer n's window: SB_LAYER0 << n, BG1-4 and sprites */

#endif
