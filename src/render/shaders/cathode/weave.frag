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
float far(vec3 a, vec3 b) { a -= b; return dot(a, a); }
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy), dot_ = ivec2(int(u.f[3].x), 1);
    vec3 here = pick(p), left = pick(p + BESIDE[0] * dot_), right = pick(p + BESIDE[1] * dot_), up = pick(p + BESIDE[2] * dot_), down = pick(p + BESIDE[3] * dot_);
    /* the four beside it: how far each is from here, and then how near one to be the same colour as here (alike), if that one is the grid's other */
    vec4 step_ = vec4(far(here, left), far(here, right), far(here, up), far(here, down)), near = 0.25 * step_;
    result = vec4(here, 0.0);
    float least = min(min(step_.x, step_.y), min(step_.z, step_.w));
    if (least < 0.0000001)
        return;             /* it goes on that way, as nearly everywhere */
    bvec4 is = lessThanEqual(near, vec4(least));        /* alone */
    /* with its own colour across a corner */
    vec4 corner = vec4(far(pick(p + ivec2(-1, -1) * dot_), here), far(pick(p + ivec2(1, -1) * dot_), here), far(pick(p + ivec2(-1, 1) * dot_), here), far(pick(p + ivec2(1, 1) * dot_), here));
    is = bvec4(uvec4(is) & uvec4(lessThan(vec4(min(min(corner.x, corner.y), min(corner.z, corner.w))), near)));
    if (!any(is))
        return;
    /* and next but one, past one of the other */
    vec4 next = vec4(far(pick(p + 2 * BESIDE[0] * dot_), here), far(pick(p + 2 * BESIDE[1] * dot_), here), far(pick(p + 2 * BESIDE[2] * dot_), here), far(pick(p + 2 * BESIDE[3] * dot_), here));
    float lr = far(left, right), lu = far(left, up), ld = far(left, down), ru = far(right, up), rd = far(right, down), ud = far(up, down);
    is.x = is.x && any(lessThan(max(vec4(0.0, lr, lu, ld), next), vec4(near.x)));
    is.y = is.y && any(lessThan(max(vec4(lr, 0.0, ru, rd), next), vec4(near.y)));
    is.z = is.z && any(lessThan(max(vec4(lu, ru, 0.0, ud), next), vec4(near.z)));
    is.w = is.w && any(lessThan(max(vec4(ld, rd, ud, 0.0), next), vec4(near.w)));
    result.a = is.x ? 1.0 : is.y ? 2.0 : is.z ? 3.0 : is.w ? 4.0 : 0.0;
}
