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
    /* the same weight to both sides, alternating: less as much of the mean as the weights leave of it */
    float weight[10], sum = 1.0, skew = 1.0, apart = u.f[7].z / (u.f[7].w * u.f[1].x) / (RINGS * trap_stretch());
    int k;
    weight[0] = 1.0;
    for (k = 1; k <= 9; k++) {
        weight[k] = exp(-0.5 * float(k * k) * apart * apart);
        sum += 2.0 * weight[k];
        skew += (k & 1) == 0 ? 2.0 * weight[k] : -2.0 * weight[k];
    }
    vec3 band = here.rgb * (1.0 - skew / sum);
    if (here.a < 0.5) {
        for (k = 1; k <= 9; k++)
            band += weight[k] * (((k & 1) == 0 ? 1.0 : -1.0) - skew / sum) * (at_dot(p, ivec2(-k, 0)).rgb + at_dot(p, ivec2(k, 0)).rgb);
        result = vec4(band / sum, 0.0);
        return;
    }
    vec3 other = partner(p, ivec2(0), here.a), across = here.rgb - other;
    float step_ = dot(across, across), grid = 1.0;
    for (k = 1; k <= 9; k++) {
        vec4 a = at_dot(p, ivec2(-k, 0)), b = at_dot(p, ivec2(k, 0));
        band += weight[k] * (((k & 1) == 0 ? 1.0 : -1.0) - skew / sum) * (a.rgb + b.rgb);
        if (k < 9)
            grid += (of_pair(p, ivec2(-k, 0), a, here.rgb, other, step_) ? 1.0 : 0.0) + (of_pair(p, ivec2(k, 0), b, here.rgb, other, step_) ? 1.0 : 0.0);
    }
    result = vec4(band / sum, grid);
}
