#version 450
#extension GL_GOOGLE_include_directive : require
/* image_dots: a finished picture (tc0), a texel a dot, enlarged into the window: image.vert, i[0].xy its size. The one
   draw that covers every pixel of the window, so it does the least there is to do: a pixel within a dot reads that dot,
   and only one that an edge between dots crosses mixes the two (or four) by how much of it each covers. It rejects
   nothing: no discard, no sample mask.
   On a picture shader's raster (common.glsl sharp) it is the dot as it is, its alpha too (compose.c apart_fill). */
#include "common.glsl"
layout(location = 0) in vec2 v_t;
layout(location = 1) in vec2 v_p;
layout(location = 0) out vec4 o;
void main()
{
    ivec2 k, last = u.i[0].xy - 1;
    vec2 w;
    sharp(v_t, k, w);
    if ((w.x == 0.0 || w.x == 1.0) && (w.y == 0.0 || w.y == 1.0)) {
        o = texelFetch(tc0, clamp(k - 1 + ivec2(w), ivec2(0), last), 0);
        if (u.i[7].y == 0)
            o.a = 1.0;
        return;
    }
    vec3 acc = vec3(0.0);
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++)
            acc += texelFetch(tc0, clamp(k - 1 + ivec2(i, j), ivec2(0), last), 0).rgb * share(w, i, j);
    o = vec4(acc, 1.0);
}
