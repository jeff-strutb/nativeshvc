#version 450
#extension GL_GOOGLE_include_directive : require
/* blocks: a layer under mosaic as its rectangle twice, whose fragment stage finds the pixel's block: instance 0 draws the
   pixels of priority 0 and instance 1 those of priority 1, each at its depth. A block shows the one texel at its top left.
   f[2]: the rectangle drawn, screen pixels; f[3]: alpha written, depth at priority 0, at 1
   f[6]: the block's size, the grid's origin x and y, screen pixels
   i[6]: what it shows: 0 a tile layer (fields as tiles.vert's, ti0 its tiles, ti1
         its map, ti2 its offset-per-tile map); 1 Mode 7's BG1, 2 its BG2
         (f[4], f[5] the plane's texel = (f[4].x x + f[4].y y + f[4].z,
         f[5].x x + f[5].y y + f[5].z), ti0 the plane, ti1 its tiles);
         Mode 7's outside, its tiles' texels a pixel
   i[3].z: direct colour; the palette's version is the row's (row_palette) */
#include "common.glsl"
layout(location = 0) out vec2 v_p;
layout(location = 1) flat out int v_high;
void main()
{
    v_p = mix(u.f[2].xy, u.f[2].zw, corner(gl_VertexIndex));
    v_high = gl_InstanceIndex;
    gl_Position = clip_at(v_p, v_high != 0 ? u.f[3].z : u.f[3].y);
}
