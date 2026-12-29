#version 450
#extension GL_GOOGLE_include_directive : require
/* tiles_flat: a tile layer as one rectangle, its tiles found by the fragment stage: for the GPUs that lose tiles.vert's
   instances (rr_vulkan.c, powervr). The uniforms are tiles.vert's. In place of its two classes of tile, i[6].x 1 draws
   the pixels of priority 0 and 2 those of priority 1: between them the same pixels, at the same depths */
#include "common.glsl"
layout(location = 0) out vec2 v_p;
void main()
{
    v_p = mix(u.f[2].xy, u.f[2].zw, corner(gl_VertexIndex));
    gl_Position = clip_at(v_p, u.i[6].x == 1 ? u.f[3].y : u.f[3].z);
}
