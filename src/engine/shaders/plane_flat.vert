#version 450
#extension GL_GOOGLE_include_directive : require
/* plane_flat: Mode 7's plane as one rectangle, its tiles found by the fragment stage: for the GPUs that lose plane.vert's
   instances (rr_vulkan.c, powervr). The uniforms and textures are plane.vert's */
#include "common.glsl"
void main()
{
    gl_Position = clip_at(corner(gl_VertexIndex) * u.f[1].xy, 0.0);
}
