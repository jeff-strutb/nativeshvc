#version 450
#ifdef HALVES
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#endif
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
#include "tube.glsl"

/* The light of the tube at each of the window's pixels that show it, kept: the beam crosses the screen in several refreshes, and
   each shows its part of this one and of the one before (screen.frag). As this display makes it (shone), so that nothing but
   when each point is lit is left to do at every refresh. */
void main()
{
    result = vec4(vec3(shone(tube(gl_FragCoord.xy, u.f[7], max(u.f[6].x, 1.0)))), 1.0);
}
