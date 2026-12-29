#version 450
#extension GL_GOOGLE_include_directive : require
#include "tube.glsl"
layout(binding = 2) uniform sampler2D dots;         /* f[4].x 1: the light of each dot, a texel a dot */
layout(binding = 3) uniform sampler2D drive;        /* else the light of each of the raster's samples; filtered: read between two it is their mean */
layout(binding = 11) uniform sampler2D before;      /* this pass's own, a picture ago */

/* What the beam leaves along each line, straight from what the console sent: a row of the light that landed, and under it a row
   of that light times how tall the spot was that brought it (in SPOT_LEASTs), so that both can be read between two samples.
   A line is worked out once here however many of the window's pixels it is tall (show_tube).

   Each dot lands with the width its own current gives it, so a bright one spreads over a dark neighbour and never the
   other way. Across the line the spot has to be tall enough for white to fill the gap to the next line within the
   brightness the window has; along it nothing asks that, and a well focused gun's is about half as wide as a 256-dot line's
   dot, so the dark between two strokes of a letter stays dark. */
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
    float focus = (1.0 + 0.10 * off * off) * ALONG;      /* a little wider toward the sides */
    float pixel = 1.0 / u.f[7].w;                        /* the window's, in heights: the spread is over its own width too */
    float band = WIDE * WIDE + pixel * pixel / 12.0;
    vec3 landed = vec3(0.0), tall = vec3(0.0);
    if (u.f[4].x > 0.5) {
        /* a dot is a stretch of the line at one voltage, so what lands here of it is known exactly. The edges as smoothstep
           draws them are within a hundredth or two of the normal distribution's integral, and end */
        float dot_wide = shape / u.f[1].x, x = along * u.f[1].x, here = floor(x);
        int last = textureSize(dots, 0).x - 1;
        int reach = int(ceil(2.236 * sqrt(0.0023 * 0.0023 * focus * focus + band) / dot_wide));     /* as far as white's edge goes */
        for (int j = -reach; j <= reach; j++) {
            vec3 e = texelFetch(dots, ivec2(clamp(int(here) + j, 0, last), n), 0).rgb, s = spot(e);
            vec3 narrow = dot_wide * inversesqrt(s * s * focus * focus + band);
            float d = x - here - float(j);
            vec3 part = e * max(edge(d * narrow) - edge((d - 1.0) * narrow), 0.0);
            landed += part;
            tall += part * s;
        }
    } else {
        /* the scene has edges between dots: a sample is as good as a tenth of one, two to a read */
        vec2 size = vec2(textureSize(drive, 0));
        float apart = shape / size.x;
        for (int k = -6; k < 6; k++) {
            float d = 2.0 * float(k) + 0.5;
            vec3 e = textureLod(drive, vec2(clamp(along + d / size.x, 0.5 / size.x, 1.0 - 0.5 / size.x), (float(n) + 0.5) / size.y), 0.0).rgb;
            vec3 s = spot(e), narrow = apart * inversesqrt(s * s * focus * focus + band);
            vec3 part = e * narrow * exp(-0.5 * d * d * narrow * narrow) * (2.0 * 0.39894228);
            landed += part;
            tall += part * s;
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
