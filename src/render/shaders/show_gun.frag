#version 450
#extension GL_GOOGLE_include_directive : require
#include "tube.glsl"
layout(binding = 2) uniform sampler2D drive;
layout(binding = 11) uniform sampler2D before;      /* how the phosphor glowed a picture ago */

/* Along the line each point lands with the width its own current gives it, so
   a bright dot spreads over a dark neighbour and never the other way. Across
   the line the spot has to be tall enough for white to fill the gap to the next
   line within the brightness the window has; along it nothing asks that, and a
   well focused gun's is about half as wide as a 256-dot line's dot, so the dark
   between two strokes of a letter stays dark. */
const float ALONG = 0.55;           /* the spot along the line, to what it is across it */
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy), size = textureSize(drive, 0);
    float apart = u.f[7].z / (u.f[7].w * u.f[0].x);
    float off = 2.0 * (float(p.x) + 0.5) / float(size.x) - 1.0;
    float focus = (1.0 + 0.10 * off * off) * ALONG;      /* a little wider toward the sides */
    vec3 landed = vec3(0.0);
    for (int k = -18; k <= 18; k++) {
        vec3 e = texelFetch(drive, ivec2(clamp(p.x + k, 0, size.x - 1), p.y), 0).rgb;
        vec3 wide = spot(e) * focus / apart, d = float(k) / wide;
        landed += e * exp(-0.5 * d * d) / (wide * sqrt(2.0 * PI));
    }
    /* A picture's light already holds the tail of its own glow. Only what is left of a brighter one before it is
       seen, so a still picture is steady however unevenly the pictures come. The tail ends below the least light
       the window can show. */
    vec3 held = u.f[2].y > 0.5 ? texelFetch(before, p, 0).rgb : vec3(0.0);
    result = vec4(landed + max(left_after(held, u.f[2].x) - left_after(landed, u.f[2].x) - 0.000004, 0.0), 1.0);
}
