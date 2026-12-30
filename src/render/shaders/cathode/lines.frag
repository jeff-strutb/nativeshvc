#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D picture;
layout(binding = 3) uniform sampler2D second;       /* the scene again for each further stretch of the lines */
layout(binding = 4) uniform sampler2D third;
layout(binding = 11) uniform sampler2D fourth;

vec3 pixel(ivec2 p) { return texelFetch(picture, clamp(p, ivec2(0), textureSize(picture, 0) - 1), 0).rgb; }

/* One scanline is the picture's rows under it, weighted to the middle so a row
   beside it, or a pixel its edge crosses, does not leak in. Art drawn a row a
   line comes through whole; finer pictures are averaged as a camera would.
   Tiles and sprites between dots (f[3].x 1) have many rows to a line, none of them with a pixel mixed of two, and all count
   alike: what scrolls down passes from one line to the next in step with its place, and is as bright all the way. Mostly all of
   it lies between lines by the same few heights, and a line has as few different rows (f[3].y): then the scene is drawn once for each,
   and each counts for as much of the line as it is (f[5]). */
void main()
{
    /* the scene, drawn on this raster: a sample for a sample along the line, and some rows to each line */
    ivec2 p = ivec2(gl_FragCoord.xy);
    int rows = textureSize(picture, 0).y / int(u.f[0].y);
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    if (u.f[3].y > 0.5) {
        vec3 c = pixel(p), first = to_light(c);
        sum = u.f[5].x * first;
        if (u.f[3].y > 1.5) {
            vec3 d = texelFetch(second, p, 0).rgb;
            sum += u.f[5].y * (d == c ? first : to_light(d));
        }
        if (u.f[3].y > 2.5) {
            vec3 d = texelFetch(third, p, 0).rgb;
            sum += u.f[5].z * (d == c ? first : to_light(d));
        }
        if (u.f[3].y > 3.5) {
            vec3 d = texelFetch(fourth, p, 0).rgb;
            sum += u.f[5].w * (d == c ? first : to_light(d));
        }
        result = vec4(sum, 1.0);
        return;
    }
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
    /* drawn with some samples to a pixel, it may have fewer of those than the raster (cathode.c plan) */
    int across = p.x * textureSize(picture, 0).x / int(u.f[0].x);
    for (int k = 0; k < rows; k++) {
        float w = 1.0 - smoothstep(0.24, 0.5, abs((float(k) + 0.5) / float(rows) - 0.5));
        vec3 c = pixel(ivec2(across, p.y * rows + k));
        sum += w * c * c;   /* squares stand in for light here: close, cheap, and exact for a flat colour */
        weight += w;
    }
    result = vec4(to_light(sqrt(sum / weight)), 1.0);
}
