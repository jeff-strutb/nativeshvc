#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D picture;

vec3 pixel(ivec2 p) { return texelFetch(picture, clamp(p, ivec2(0), textureSize(picture, 0) - 1), 0).rgb; }

/* One scanline is the picture's rows under it, weighted to the middle so a row
   beside it, or a pixel its edge crosses, does not leak in. Art drawn a row a
   line comes through whole; finer pictures are averaged as a camera would.
   Tiles and sprites between dots (f[3].x 1) have many rows to a line, none of them with a pixel mixed of two, and all count
   alike: what scrolls down passes from one line to the next in step with its place, and is as bright all the way. */
void main()
{
    /* the scene, drawn on this raster: a sample for a sample along the line, and some rows to each line */
    ivec2 p = ivec2(gl_FragCoord.xy);
    int rows = textureSize(picture, 0).y / int(u.f[0].y);
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    if (u.f[3].x > 0.5) {
        /* most lines cross no edge */
        vec3 c = pixel(ivec2(p.x, p.y * rows)), first = to_light(c);
        for (int k = 0; k < rows; k++) {
            vec3 d = pixel(ivec2(p.x, p.y * rows + k));
            sum += d == c ? first : to_light(d);
        }
        result = vec4(sum / float(rows), 1.0);
        return;
    }
    for (int k = 0; k < rows; k++) {
        float w = 1.0 - smoothstep(0.24, 0.5, abs((float(k) + 0.5) / float(rows) - 0.5));
        vec3 c = pixel(ivec2(p.x, p.y * rows + k));
        sum += w * c * c;   /* squares stand in for light here: close, cheap, and exact for a flat colour */
        weight += w;
    }
    result = vec4(to_light(sqrt(sum / weight)), 1.0);
}
