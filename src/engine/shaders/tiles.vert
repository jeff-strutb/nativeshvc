#version 450
#extension GL_GOOGLE_include_directive : require
/* tiles: a tile layer's rectangles, whose fragment stage finds each pixel's tile in the map. compose.c finds what of the layer
   there is to draw: the stretches of tiles of one class (solid: no texel 0; mixed: some) and one priority, joined over the rows
   they are alike in, an instance each; or, where they would be too many or the columns move on their own, the whole rectangle
   once for each priority.
   f[2]: the rectangle drawn, screen pixels; f[3]: alpha written, depth at priority 0, at 1
   f[4]: layer pixel = (f[4].x * x + f[4].z, f[4].y * y + f[4].w) for screen pixel (x, y)
   i[0]: the char column and row the stretches are counted from
   i[1]: the map's width and height in tiles, a tile's width and height in layer pixels
   i[2]: texels a pixel, the atlas's tiles a row, wrap; the palette's version is the row's (row_palette)
   i[3]: bits a texel, mode 0's palette group, direct colour, offset-per-tile (1 modes 2 and 6, 2 mode 4; + 4: the
         first offset column takes an entry too, column c reading the table's c, 6.15)
   i[4]: offset-per-tile: its map's width and height, BG3's scroll x and y
   i[5]: offset-per-tile: this layer's bit in an entry, its own scroll x and y, hires
   i[6]: 1 the whole rectangle, 0 stretches; the frame's word they start at (two each: the first char column and row, and those
         past the last, 16 bits each); the set's tile count, a tile past it blank; the priority drawn
   v_run: the first and last texels the instance shows, in the layer
   ti0: the tiles; ti1: the map; ti2: the offset-per-tile map */
#include "common.glsl"
layout(location = 0) out vec2 v_p;
layout(location = 1) flat out ivec4 v_run;
void main()
{
    vec2 q0 = u.f[2].xy, q1 = u.f[2].zw;
    v_run = ivec4(-0x40000000, -0x40000000, 0x40000000, 0x40000000);
    if (u.i[6].x == 0) {
        uint a = word(u.i[6].y + gl_InstanceIndex * 2), b = word(u.i[6].y + gl_InstanceIndex * 2 + 1);
        ivec2 c0 = u.i[0].xy + ivec2(int(a & 0xFFFFu), int(a >> 16)), c1 = u.i[0].xy + ivec2(int(b & 0xFFFFu), int(b >> 16));
        int s = 8 * u.i[2].x;
        q0 = max(q0, (vec2(c0 * 8) - u.f[4].zw) / u.f[4].xy);
        q1 = max(q0, min(q1, (vec2(c1 * 8) - u.f[4].zw) / u.f[4].xy));
        v_run = ivec4(c0 * s, c1 * s - 1);
    }
    v_p = mix(q0, q1, corner(gl_VertexIndex));
    gl_Position = clip_at(v_p, u.i[6].w == 0 ? u.f[3].y : u.f[3].z);
}
