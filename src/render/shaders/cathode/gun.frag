#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D dots;         /* f[4].x 1: the light of each dot, a texel a dot */
layout(binding = 3) uniform sampler2D drive;        /* else the light of each of the raster's samples; filtered: read between two it is their mean */
layout(binding = 11) uniform sampler2D before;      /* this pass's own, a picture ago */

/* What the beam leaves along each line, straight from what the console sent: a row of the light that landed, and under it a row
   of that light times how tall the spot was that brought it (in SPOT_LEASTs), so that both can be read between two samples.
   A line is worked out once here however many of the window's pixels it is tall (screen.frag).

   Along the line two dots run together at their boundary by as much as their own light says (cathode.glsl melts).
   Across it the spot has to be tall enough for white to come near
   to filling the gap to the next line within the brightness the window has. */
vec3 edge(vec3 x)
{
    vec3 t = clamp(0.5 + x * (1.0 / 4.472136), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy), row = ivec2(p.x, p.y & ~1);
    int n = p.y >> 1;
    float shape = u.f[7].z / u.f[7].w, along = (float(p.x) + 0.5) / u.f[0].x, off = 2.0 * along - 1.0;
    float focus = 1.0 + 0.10 * off * off;                /* a little wider toward the sides */
    float pixel = 1.0 / u.f[7].w;                        /* the window's, in heights: the spread is over its own width too */
    float band = WIDE * WIDE + pixel * pixel / 12.0;
    vec3 landed = vec3(0.0), tall = vec3(0.0);
    if (u.f[4].x > 0.5) {
        /* a dot is a stretch of the line at one voltage, so what lands here of it is known exactly: from its boundary with the
           dot before it to the one with the dot after. The edges as smoothstep draws them are within a hundredth or two of the
           normal distribution's integral, and end */
        float dot_wide = shape / u.f[1].x, x = along * u.f[1].x, here = floor(x);
        int last = textureSize(dots, 0).x - 1;
        int reach = int(ceil(2.236 * sqrt(0.0016 * 0.0016 * focus * focus + band) / dot_wide));     /* as far as the widest goes */
        vec3 e = texelFetch(dots, ivec2(clamp(int(here) - reach, 0, last), n), 0).rgb, passed = vec3(1.0);
        for (int j = -reach; j <= reach; j++) {
            vec3 next = texelFetch(dots, ivec2(clamp(int(here) + j + 1, 0, last), n), 0).rgb, wide = melts(e, next) * focus;
            vec3 beyond = edge((x - here - float(j + 1)) * dot_wide * inversesqrt(wide * wide + band));
            vec3 part = stays(e) * (passed - beyond);
            landed += part;
            tall += part * spot(e);
            passed = beyond;
            e = next;
        }
        landed = max(landed, 0.0);
        tall = max(tall, 0.0);
    } else {
        /* the scene has edges between dots: a sample is as good as a tenth of one, two to a read. The boundary a sample is
           near is with what lies most of a dot before it or after it */
        vec2 size = vec2(textureSize(drive, 0));
        float apart = shape / size.x;
        vec3 read[20];
        for (int k = 0; k < 20; k++)
            read[k] = textureLod(drive, vec2(clamp(along + (2.0 * float(k - 10) + 0.5) / size.x, 0.5 / size.x, 1.0 - 0.5 / size.x), (float(n) + 0.5) / size.y), 0.0).rgb;
        for (int k = 4; k < 16; k++) {
            float d = 2.0 * float(k - 10) + 0.5;
            vec3 e = read[k], wide = melts(e, max(read[k - 4], read[k + 4])) * focus;
            vec3 narrow = apart * inversesqrt(wide * wide + band);
            vec3 part = stays(e) * narrow * exp(-0.5 * d * d * narrow * narrow) * (2.0 * 0.39894228);
            landed += part;
            tall += part * spot(e);
        }
    }
    /* A picture's light already holds the tail of its own glow. Only what is left of a brighter one before it is
       seen, so a still picture is steady however unevenly the pictures come. The tail ends below the least light
       the window can show. */
    if (u.f[2].y > 0.5) {
        vec3 held = texelFetch(before, row, 0).rgb;
        vec3 glow = max(left_after(held, u.f[2].x) - left_after(landed, u.f[2].x) - 0.000004, 0.0);
        landed += glow;
        if (p.y != row.y)
            tall += glow * SPOT_LEAST * texelFetch(before, p, 0).rgb / max(held, vec3(0.000001));
    }
    result = vec4(p.y == row.y ? landed : tall / SPOT_LEAST, 1.0);
}
