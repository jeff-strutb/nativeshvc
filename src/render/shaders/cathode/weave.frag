#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D lines;        /* the lines' light, a texel a dot or the raster's */

/* The light of each dot (cathode.glsl: f[3].x texels to one), and in alpha whether it is one of a dither's grid: 0, or which of
   the four beside it is of the grid's other colour, 1 to 4. */
vec3 pick(ivec2 at)
{
    ivec2 from = textureSize(lines, 0), grid = ivec2(u.f[0].xy);
    at = clamp(at, ivec2(0), grid - 1);
    return texelFetch(lines, ivec2(from.x == grid.x ? at.x : int((float(at.x) + 0.5) * float(from.x) / float(grid.x)), at.y), 0).rgb;
}
bool same(vec3 a, vec3 b) { a -= b; return dot(a, a) < 0.0000001; }
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy), dot_ = ivec2(int(u.f[3].x), 1);
    vec3 here = pick(p), beside[4];
    result = vec4(here, 0.0);
    int k, j;
    for (k = 0; k < 4; k++) {
        beside[k] = pick(p + BESIDE[k] * dot_);
        if (same(here, beside[k]))
            return;         /* it goes on that way, as nearly everywhere */
    }
    for (k = 0; k < 4; k++) {
        vec3 d = here - beside[k];
        float step_ = dot(d, d);
        bool alone = true, next = false, corner = false;
        for (j = 0; j < 4; j++)
            alone = alone && !alike(beside[j], here, step_);
        if (!alone)
            continue;
        for (j = 0; j < 4 && !next; j++)
            next = alike(beside[j], beside[k], step_) && alike(pick(p + 2 * BESIDE[j] * dot_), here, step_);
        for (j = 0; j < 4 && next && !corner; j++)
            corner = alike(pick(p + ivec2((j & 1) * 2 - 1, (j & 2) - 1) * dot_), here, step_);
        if (corner) {
            result.a = float(k + 1);
            return;
        }
    }
}
