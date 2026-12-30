#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

/* The part of the window down to the middle of the picture, or the rest: the tube's light is kept in two halves (f[3].x 1 and 2: scan.frag) */
void main()
{
    float middle = u.f[7].y + ceil(0.5 * u.f[7].w), from = u.f[3].x > 1.5 ? middle : 0.0, to = u.f[3].x > 1.5 ? u.f[0].y : middle;
    vec2 k = corner(gl_VertexIndex);
    gl_Position = clip_at_target(vec2(k.x * u.f[0].x, mix(from, to, k.y)));
}
