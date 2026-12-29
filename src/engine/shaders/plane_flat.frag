#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) out uint o;
void main()
{
    int cols = u.i[0].z, tpp = u.i[0].w, s = 8 * tpp;
    ivec2 p = ivec2(gl_FragCoord.xy), m = p >> 3;
    int tile = m.x < u.i[0].x && m.y < u.i[0].y ? int(texelFetch(ti0, m, 0).r & 0xFFu) : 0;
    p &= 7;
    /* a tile past the set's reads 0, as tile_texel's */
    o = tile / cols * s >= textureSize(ti1, 0).y ? 0u
      : texelFetch(ti1, ivec2(tile % cols * s + p.x * tpp + tpp / 2, tile / cols * s + p.y * tpp + tpp / 2), 0).r;
}
