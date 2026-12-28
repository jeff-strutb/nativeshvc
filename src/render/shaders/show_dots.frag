#version 450
#extension GL_GOOGLE_include_directive : require
#include "tube.glsl"
layout(binding = 2) uniform sampler2D dots;     /* the light of each dot the console sends */
layout(binding = 11) uniform sampler2D before;  /* each dot's phosphor a picture ago */

/* What each dot's phosphor gives, a texel a dot: nothing is enlarged and nothing is blurred. The beam's shape is not here
   but at the window's own pixels (show_tube).

   What is left alternating every other dot, the two colours of one layer's own dither, runs together as a set's trap makes it
   (show_video says how, for pictures finer than dots): on the dots themselves it is their own two halves, exactly. */
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy), size = textureSize(dots, 0);
    vec3 here = texelFetch(dots, p, 0).rgb, band = vec3(0.0), about = vec3(0.0);
    float sum = 0.0, skew = 0.0, apart = u.f[7].z / (u.f[7].w * u.f[1].x) / (RINGS * trap_stretch());
    for (int k = -9; k <= 9; k++) {
        vec3 e = texelFetch(dots, ivec2(clamp(p.x + k, 0, size.x - 1), p.y), 0).rgb;
        float w = exp(-0.5 * float(k * k) * apart * apart), turn = (k & 1) == 0 ? w : -w;
        sum += w;
        skew += turn;
        band += turn * e;
        about += w * e;
    }
    vec3 left = here - texelFetch(dots, ivec2(max(p.x - 1, 0), p.y), 0).rgb;
    vec3 right = here - texelFetch(dots, ivec2(min(p.x + 1, size.x - 1), p.y), 0).rgb;
    vec3 most = 0.5 * max(min(left, right), 0.0), least = 0.5 * min(max(left, right), 0.0);
    vec3 landed = here - clamp((band - about * (skew / sum)) / sum, least, most);
    vec3 held = u.f[2].y > 0.5 ? texelFetch(before, p, 0).rgb : vec3(0.0);
    result = vec4(landed + max(left_after(held, u.f[2].x) - left_after(landed, u.f[2].x) - 0.000004, 0.0), 1.0);
}
