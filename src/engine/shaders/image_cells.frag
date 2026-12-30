#version 450
#extension GL_GOOGLE_include_directive : require
/* image_cells: a picture of tiles between dots, enlarged into the window: image.vert, and image_dots' picture to the last bit. That
   one would be drawn a few pixels to a dot, i[1].x across and i[1].y down, i[0].xy its size; but most of them are alike, as a dot
   is only cut where a layer's edges cross it. So tc0 has a texel for each such stretch of a dot, one picture of them below another
   (compose.c cells_plan), and a pixel is looked up by the ones it would have had there: one look where they are the same.
   i[2]: which stretch each of a dot's pixels is in, four bits each, eight to a word: two words across, two down
   i[1].z: the stretches across; i[1].w: the picture's rows */
#include "common.glsl"
layout(location = 0) in vec2 v_t;
layout(location = 1) in vec2 v_p;
layout(location = 0) out vec4 o;

/* pixel q along one side: its dot, and which stretch of that it is in */
ivec2 cell(int q, int times, ivec2 which)
{
    int dot_ = int((float(q) + 0.5) / float(times)), at = q - dot_ * times;
    return ivec2(dot_, ((at < 8 ? which.x : which.y) >> ((at & 7) * 4)) & 15);
}
vec3 look(ivec2 x, ivec2 y) { return texelFetch(tc0, ivec2(x.x, y.x + (y.y * u.i[1].z + x.y) * u.i[1].w), 0).rgb; }

void main()
{
    ivec2 k, last = u.i[0].xy - 1;
    vec2 w;
    sharp(v_t, k, w);
    ivec2 from = clamp(k - 1, ivec2(0), last), to = clamp(k, ivec2(0), last);
    ivec2 x0 = cell(from.x, u.i[1].x, u.i[2].xy), x1 = cell(to.x, u.i[1].x, u.i[2].xy);
    ivec2 y0 = cell(from.y, u.i[1].y, u.i[2].zw), y1 = cell(to.y, u.i[1].y, u.i[2].zw);
    if (w.x == 1.0)
        x0 = x1;
    else if (w.x == 0.0)
        x1 = x0;
    if (w.y == 1.0)
        y0 = y1;
    else if (w.y == 0.0)
        y1 = y0;
    vec3 c = look(x0, y0);
    if (x0 != x1 || y0 != y1)
        c = c * share(w, 0, 0) + look(x1, y0) * share(w, 1, 0) + look(x0, y1) * share(w, 0, 1) + look(x1, y1) * share(w, 1, 1);
    o = vec4(c, 1.0);
}
