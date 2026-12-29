#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D dots;     /* the light of each dot the console sends */

/* What each dot drives the guns with, a texel a dot: nothing is enlarged and nothing is blurred. The beam's shape comes after
   (gun.frag, screen.frag).

   What is left alternating every other dot, the two colours of one layer's own dither, runs together as a set's trap and comb
   make it (video.frag, and cathode.glsl combed, say how): on the dots themselves it is their own two halves, exactly. */
vec3 at_dot(int x, int y)
{
    return texelFetch(dots, clamp(ivec2(x, y), ivec2(0), textureSize(dots, 0) - 1), 0).rgb;
}
/* what stands out at a dot from the dots on both its sides, halved */
vec3 stands(int x, int y)
{
    vec3 here = at_dot(x, y), left = here - at_dot(x - 1, y), right = here - at_dot(x + 1, y);
    return 0.5 * (max(min(left, right), 0.0) + min(max(left, right), 0.0));
}
/* the wave of every other dot about a dot, as it stands there */
vec3 wave(int x, int y)
{
    vec3 band = vec3(0.0), about = vec3(0.0);
    float sum = 0.0, skew = 0.0, apart = u.f[7].z / (u.f[7].w * u.f[1].x) / (RINGS * trap_stretch());
    for (int k = -9; k <= 9; k++) {
        vec3 e = at_dot(x + k, y);
        float w = exp(-0.5 * float(k * k) * apart * apart), turn = (k & 1) == 0 ? w : -w;
        sum += w;
        skew += turn;
        band += turn * e;
        about += w * e;
    }
    return (band - about * (skew / sum)) / sum;
}
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 here = at_dot(p.x, p.y), out_ = stands(p.x, p.y);
    result = vec4(here, 1.0);
    float much = dot(out_, out_);
    if (much < 0.00000001)
        return;     /* nothing does, as nearly everywhere */
    vec3 mine = wave(p.x, p.y);
    float opposed = 0.0, own = max(dot(mine, mine), 0.00000001);
    for (int k = -2; k <= 2; k++)
        if (k != 0)
            opposed = max(opposed, -dot(mine, wave(p.x, p.y + k)) / own);
    float tall = 1.0;
    if (opposed < 0.85) {
        /* a column of every other line's dots is one as well */
        int by = dot(stands(p.x, p.y - 1), out_) > 0.25 * much || dot(stands(p.x, p.y + 1), out_) > 0.25 * much ? 1 : 2;
        for (int way = -by; way <= by; way += 2 * by)
            for (int k = way; abs(k) <= TALLEST_LOOKED && dot(stands(p.x, p.y + k), out_) > 0.25 * much; k += way)
                tall += float(by);
    }
    result.rgb = here - combed(opposed, tall) * clamp(mine, min(out_, 0.0), max(out_, 0.0));
}
