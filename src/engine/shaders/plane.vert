#version 450
#extension GL_GOOGLE_include_directive : require
/* plane: Mode 7's plane, drawn into a texture from its map and tiles as one rectangle: 1024 x 1024 from 128 x 128 tiles,
   larger for a whole map (6.26).
   f[1].xy: the plane's side, twice; i[0]: the map's width and height, the atlas's tiles a row, texels a pixel
   ti0: the map; ti1: the tiles */
#include "common.glsl"
void main()
{
    gl_Position = clip_at(corner(gl_VertexIndex) * u.f[1].xy, 0.0);
}
