#version 450
#ifdef HALVES
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#endif
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
#include "tube.glsl"
#include "shine.glsl"

/* The light of the tube at each of the window's pixels that show it, kept: the beam crosses the screen in several refreshes, and
   each shows its part of this one and of the one before (scan.frag). As this display makes it (shone), so that nothing but
   when each point is lit is left to do at every refresh. In two halves, f[3].x 0 the upper and 1 the lower, so that a refresh
   works out only what the beam has come to by then (cathode.c show). */
void main()
{
    float above = max(u.f[6].x, 1.0);
    result = vec4(vec3(packed(shone(tube(gl_FragCoord.xy + vec2(0.0, u.f[3].x * u.f[0].y), u.f[7], above)), above)), 1.0);
}
