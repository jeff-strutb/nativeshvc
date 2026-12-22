#version 450
#extension GL_GOOGLE_include_directive : require
/* plane: Mode 7's plane, drawn into a texture from its map (an instance a
   tile) and tiles: 1024 x 1024 from 128 x 128, larger for a whole map (6.26).
   f[1].xy: the plane's side, twice; i[0]: the map's width and height, the atlas's tiles a row, texels a pixel
   ti0: the map; ti1: the tiles */
#include "common.glsl"
layout(location = 0) flat out uint v_tile;
void main()
{
    int across = int(u.f[1].x) / 8;
    int mx = gl_InstanceIndex % across, my = gl_InstanceIndex / across;
    v_tile = mx < u.i[0].x && my < u.i[0].y ? texelFetch(ti0, ivec2(mx, my), 0).r & 0xFFu : 0u;
    gl_Position = clip_at((vec2(float(mx), float(my)) + corner(gl_VertexIndex)) * 8.0, 0.0);
}
