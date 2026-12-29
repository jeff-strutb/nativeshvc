#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D dots;     /* weave.frag's */

int dot_;
GRID_OF(dots, dot_)

/* The wave of every other dot about each, as it stands there: what of the line alternates from dot to dot, as far to both sides
   as the trap looks (cathode.glsl RINGS), less what its light as a whole would make of it.
   In alpha, for a dot of a dither's grid, how many of the same grid there are on the line, to eight dots away. */
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    dot_ = int(u.f[3].x);
    vec4 here = texelFetch(dots, p, 0);
    vec3 other = here.a > 0.5 ? partner(p, ivec2(0), here.a) : vec3(0.0), across = here.rgb - other;
    float step_ = dot(across, across);
    vec3 band = vec3(0.0), about = vec3(0.0);
    float grid = 0.0, sum = 0.0, skew = 0.0, apart = u.f[7].z / (u.f[7].w * u.f[1].x) / (RINGS * trap_stretch());
    for (int k = -9; k <= 9; k++) {
        vec4 e = at_dot(p, ivec2(k, 0));
        if (here.a > 0.5 && abs(k) <= 8 && of_pair(p, ivec2(k, 0), e, here.rgb, other, step_))
            grid += 1.0;
        float w = exp(-0.5 * float(k * k) * apart * apart), turn = (k & 1) == 0 ? w : -w;
        sum += w;
        skew += turn;
        band += turn * e.rgb;
        about += w * e.rgb;
    }
    result = vec4((band - about * (skew / sum)) / sum, grid);
}
