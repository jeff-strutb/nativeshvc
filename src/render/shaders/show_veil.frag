#version 450
#extension GL_GOOGLE_include_directive : require
#include "tube.glsl"
layout(binding = 2) uniform sampler2D lines;        /* the lines' light */
layout(binding = 3) uniform sampler2D shown;        /* alpha: the layer each dot shows, in eighths */
layout(binding = 4) uniform sampler2D under;        /* alpha: the layer behind that */
layout(binding = 11) uniform sampler2D behind;      /* and its colour */

layout(binding = 12) uniform sampler2D fine;        /* its alpha: where the picture is sent finer than its dots; there when f[3].x is 1 */

/* A layer drawn on every other dot is meant to be seen through: a shadow,
   a waterfall, lamplight. A set could only smear the finished picture until the
   two ran together, and whatever lay behind was smeared with it. Here the layer
   is still apart from what it covers, so only the layer's cover is evened
   out: half of it on every dot, over a background as sharp as it was drawn.

   How much of the cover alternates is what the trap of a set would find
   (show_dots), and it is the same everywhere: a letter is on its layer too. */
int layer(sampler2D of, ivec2 p)
{
    return int(texelFetch(of, ivec2(clamp(p.x, 0, textureSize(of, 0).x - 1), p.y), 0).a * 8.0 + 0.5);
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy), size = textureSize(lines, 0), grid = textureSize(shown, 0);
    float dot_ = float(grid.x) / u.f[1].x;                  /* the grid's places to a dot */
    ivec2 at = ivec2(int((float(p.x) + 0.5) * float(grid.x) / float(size.x)), p.y), step_ = ivec2(int(dot_ + 0.5), 0);
    vec3 here = texelFetch(lines, p, 0).rgb;
    result = vec4(here, 1.0);
    if (u.f[3].x > 0.5 && texelFetch(fine, p, 0).a > 0.0)
        return;     /* strokes, which as fine as this alternate as a dither's dots do; or a sheet over the scene */
    int me = layer(shown, at), left = layer(shown, at - step_), right = layer(shown, at + step_);
    if (left == me || right == me)
        return;
    bool under_left = layer(under, at - step_) == me, under_right = layer(under, at + step_) == me;
    bool gap = left == right && under_left && under_right;  /* this dot is what shows between two of a layer's */
    if (!gap && (under_left || under_right))
        return;
    int of = gap ? left : me;
    float sum = 0.0, band = 0.0, skew = 0.0, about = 0.0;
    float apart = u.f[7].z / (u.f[7].w * u.f[1].x) / (RINGS * trap_stretch());
    for (int k = -9; k <= 9; k++) {
        float w = exp(-0.5 * float(k * k) * apart * apart), turn = (k & 1) == 0 ? w : -w;
        float cover = layer(shown, at + ivec2(int(floor(float(k) * dot_ + 0.5)), 0)) == of ? 1.0 : 0.0;
        sum += w;
        skew += turn;
        band += turn * cover;
        about += w * cover;
    }
    float evens = clamp((gap ? -1.0 : 1.0) * (band - about * skew / sum) / sum, 0.0, 0.5);
    if (gap) {
        /* The layer beside a gap may be of two colours, as a letter's edge and the shadow of the letter before it are. What a
           set runs together is what stands out from the dots on both sides (show_dots): a dark gap beside a dark shadow does
           not, however bright the stroke past it, and stays dark. */
        float dot_wide = float(size.x) / u.f[1].x;
        int l = clamp(int(float(p.x) + 0.5 - dot_wide), 0, size.x - 1), r = clamp(int(float(p.x) + 0.5 + dot_wide), 0, size.x - 1);
        vec3 left_ = here - texelFetch(lines, ivec2(l, p.y), 0).rgb, right_ = here - texelFetch(lines, ivec2(r, p.y), 0).rgb;
        result.rgb = here - evens * (max(min(left_, right_), 0.0) + min(max(left_, right_), 0.0));
    } else {
        result.rgb = mix(here, to_light(texelFetch(behind, at, 0).rgb), evens);
    }
}
