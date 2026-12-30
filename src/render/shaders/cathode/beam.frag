#version 450
#ifdef HALVES
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#endif
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
#include "mask.glsl"
#ifdef HALVES
#define exact
#else
#define exact precise
#endif
layout(binding = 2) uniform sampler2D glass;        /* its first texel's alpha: the supply */
layout(binding = 3) uniform sampler2D landed;       /* gun.frag's light, filtered: along the line only, read at a line's middle */
layout(binding = 4) uniform sampler2D round_;       /* the glass again, filtered */
layout(binding = 11) uniform sampler2D tall_;       /* and gun.frag's other, that light times the spot's height */
layout(location = 1) out vec4 across;
layout(location = 2) out vec4 most;

/* The light each line gives the window's pixels, for tube.glsl: a row for each line, BEYOND more before the first and after the last,
   and a texel for each of the window's columns. Across a line, d lines from its middle, a gun's light is a normal distribution
   cut off at the most the window can show, min(result * exp(-d d across), most): all of what makes it so is the same down the
   whole of a line's pixels there, so it is worked out once here and not at each of them. In alpha, a gun in each, what the glass
   brings to the line's middle; but in the first row, whose line no pixel looks at, how much larger the supply has the raster, and
   the other three the cosine of half the angle of the triads there, for each gun: theirs are a sixth of a turn apart (tube.glsl slots).

   A bright line's middle would be brighter than the window can show. Cut off there it would be a duller line than the same one
   between two rows of dots, and white would pulse as it scrolls. So what is over goes to its shoulders: the middle is flat and the
   sides are steeper, and there is still a gap to the next line. Where the lines meet that costs white and the full colours a
   little: with the matrix (tube.glsl slots) they have about 250 of 255 left. */
const float STEEPER = 0.9;          /* how much, for each part of the window's most that the middle is over it */

/* the glass between its texels, smooth: a cubic B-spline, in four filtered reads */
vec3 through_glass(vec2 uv)
{
    vec2 size = vec2(textureSize(round_, 0)), at = uv * size - 0.5, i = floor(at), f = at - i;
    vec2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0, w1 = 2.0 / 3.0 - 0.5 * f * f * (2.0 - f);
    vec2 w3 = f * f * f / 6.0, w2 = 1.0 - w0 - w1 - w3;
    vec2 a = w0 + w1, b = w2 + w3, low = 0.5 / size;
    vec2 p = clamp((i - 0.5 + w1 / a) / size, low, 1.0 - low), q = clamp((i + 1.5 + w3 / b) / size, low, 1.0 - low);
    return a.y * (a.x * textureLod(round_, p, 0.0).rgb + b.x * textureLod(round_, vec2(q.x, p.y), 0.0).rgb)
         + b.y * (a.x * textureLod(round_, vec2(p.x, q.y), 0.0).rgb + b.x * textureLod(round_, q, 0.0).rgb);
}

void main()
{
    vec4 view = u.f[7];
    float above = max(u.f[6].x, 1.0), count = u.f[1].z, pitch = view.w / count, half_pixel = 0.5 / pitch;
    float out_ = supply_out(texelFetch(glass, ivec2(0, 0), 0).a), grown = 1.0 + RASTER_GROWS * out_;
    float n = floor(gl_FragCoord.y) - float(BEYOND);
    /* the place on the raster, as large as the supply has it now, and the window's that is */
    vec2 at = vec2((gl_FragCoord.x - 0.5 * view.z) / grown + 0.5 * view.z, (n + 0.5) * pitch);
    mid3 glow = mid3(through_glass(vec2(gl_FragCoord.x, (at.y - 0.5 * view.w) * grown + 0.5 * view.w) / view.zw));
    /* the raster runs on past the picture's edge, as a set's does behind its frame */
    vec2 read = vec2(along_line(at.x, view.z, float(textureSize(landed, 0).x)), (clamp(n, 0.0, count - 1.0) + 0.5) / float(textureSize(landed, 0).y)), off = 2.0 * at / view.zw - 1.0;
    float focus = (1.0 + 0.07 * dot(off, off)) * (1.0 + SPOT_SWELLS * max(out_, -0.3));
    float tight = 1.0 - 0.15 * clamp(above - 1.0, 0.0, 1.0);    /* light above white lets white itself have its lines */
    mid3 e = mid3(textureLod(landed, read, 0.0).rgb), tall = mid3(textureLod(tall_, read, 0.0).rgb) / max(e, mid3(0.0001));
    /* the spot over a pixel's own height too, its area kept: half the width is half the line and twice the peak */
    tall = clamp(tall, mid(0.9), mid(3.0)) * mid(focus * tight * SPOT_LEAST * count);
    mid3 narrow = inversesqrt(tall * tall + mid(half_pixel * half_pixel / 3.0));
    /* the brightest a line can be: what the glass brings lies on it, and has to fit under the window's most as well */
    mid3 room = mid(above) - glow;
    mid3 peak = mid(0.39894228) * e * narrow / room, over = max(peak - mid(1.0), mid(0.0));
    mid3 steep = mid(1.0) + mid(STEEPER) * over, x = clamp(peak * steep - mid(1.0), mid(0.0), mid(0.7));
    /* so much higher the distribution has to be for what is left of it under the window's most to be all of the light */
    mid3 up = mid(1.0) + x * (mid(0.243) + x * (mid(1.089) + x * mid(1.638)));
    narrow *= steep;
    mid3 share = one_share(e, room);
    /* as it is written, to the bit: a driver may compile a program again once it has run a while, and a picture that is held must not
       change by the last bit of that. Metal compiles it once, and would do each of these steps in a call of its own */
    exact vec3 high = vec3(mid(0.39894228) * share * narrow * up), sides = vec3(mid(0.5) * narrow * narrow), top = vec3(share / max(e, mid3(0.0001)) * room);
    result = vec4(high, glow.r);
    if (gl_FragCoord.y < 1.0) {
        float turn = PI * (gl_FragCoord.x - 0.5 * view.z) * TRIADS / view.w;
        result = vec4(cos(turn) * vec3(0.5, 1.0, 0.5) + sin(turn) * vec3(-0.8660254, 0.0, 0.8660254), RASTER_GROWS * out_);
    }
    across = vec4(sides, glow.g);
    most = vec4(top, glow.b);
}
