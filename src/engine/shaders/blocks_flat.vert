#version 450
#extension GL_GOOGLE_include_directive : require
/* blocks_flat: a layer under mosaic as its rectangle twice, its blocks found by the fragment stage: for the GPUs that lose
   blocks.vert's instances (rr_vulkan.c, powervr). The uniforms and textures are blocks.vert's. Instance 0 draws the pixels
   of priority 0 and instance 1 those of priority 1: between them the same pixels, at the same depths */
#include "common.glsl"
layout(location = 0) out vec2 v_p;
layout(location = 1) flat out int v_high;
void main()
{
    v_p = mix(u.f[2].xy, u.f[2].zw, corner(gl_VertexIndex));
    v_high = gl_InstanceIndex;
    gl_Position = clip_at(v_p, v_high != 0 ? u.f[3].z : u.f[3].y);
}
