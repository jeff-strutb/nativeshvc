#version 450
#ifdef HALVES
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#endif
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
#include "window.glsl"
#include "tube.glsl"

/* The tube's light in the window, held for as long as the display holds a picture */
void main()
{
    vec2 window, at;
    if (in_tube(window, at))
        show(window, pow(tube(at, u.f[7], max(u.f[6].x, 1.0)), mid3(1.0 / VIDEO_GAMMA)));
}
