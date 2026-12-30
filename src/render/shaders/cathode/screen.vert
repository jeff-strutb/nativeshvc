#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"

/* The whole window, or where the tube's light is kept in two halves (f[3].x 1 and 2: screen.frag) the part of it down to the
   middle of the picture, and the rest. A picture that a game reads is steady, f[5].z 0, and all of it in either */
void main()
{
    float half_ = u.f[5].z > 0.5 ? u.f[3].x : 0.0, middle = u.f[7].y + ceil(0.5 * u.f[7].w);
    float from = half_ > 1.5 ? middle : 0.0, to = half_ == 1.0 ? middle : u.f[0].y;
    vec2 k = corner(gl_VertexIndex);
    gl_Position = clip_at_target(vec2(k.x * u.f[0].x, mix(from, to, k.y)));
}
