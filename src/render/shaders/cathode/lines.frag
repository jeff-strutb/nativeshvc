#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D picture;
layout(binding = 3) uniform sampler2D dots;         /* or, f[4].y 1: a texel for each of the few stretches of a dot */

vec3 pixel(ivec2 p) { return texelFetch(picture, clamp(p, ivec2(0), textureSize(picture, 0) - 1), 0).rgb; }

/* One scanline is the picture's rows under it, weighted to the middle so a row
   beside it, or a pixel its edge crosses, does not leak in. Art drawn a row a
   line comes through whole; finer pictures are averaged as a camera would.
   Tiles and sprites between dots (f[3].x 1) have many rows to a line, none of them with a pixel mixed of two, and all count
   alike: what scrolls down passes from one line to the next in step with its place, and is as bright all the way. Mostly all of
   it lies between lines by the same few heights, and a line has as few different rows (f[3].y): then the scene is drawn once for each,
   one below another from the f[3].z'th, and each counts for as much of the line as it is (f[5] and f[6]; f[3].w 1: all alike). */
void main()
{
    /* the scene, drawn on this raster: a sample for a sample along the line, and some rows to each line */
    ivec2 p = ivec2(gl_FragCoord.xy);
    int rows = textureSize(picture, 0).y / int(u.f[0].y);
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    if (u.f[3].y > 0.5) {
        int n = int(u.f[3].y), lines = int(u.f[0].y), down = lines;
        ivec2 at = ivec2(p.x, p.y + lines * int(u.f[3].z));
        bool whole = u.f[4].y > 0.5;
        if (whole) {
            /* the dot this sample's middle is in and the stretch of it (i[0]: how many, and their ends in 256ths of a dot); on the very
               edge the next one, whatever the last bits say */
            float along = (float(p.x) + 0.5) * u.f[1].x / u.f[0].x + 0.0004, in_ = 256.0 * fract(along);
            at = ivec2(min(int(along), textureSize(dots, 0).x - 1), p.y);
            if (u.i[0].x > 1)
                at.y += lines * (int(in_ >= float(u.i[0].y)) + int(in_ >= float(u.i[0].z)) + int(in_ >= float(u.i[0].w)));
            down = lines * u.i[0].x;
        }
        vec3 c = vec3(0.0), first = vec3(0.0);
        for (int k = 0; k < n; k++) {
            ivec2 here = ivec2(at.x, at.y + k * down);
            vec3 d = whole ? texelFetch(dots, here, 0).rgb : texelFetch(picture, here, 0).rgb;
            if (k == 0 || d != c)
                first = to_light(d);
            c = d;
            sum += (u.f[3].w > 0.5 ? 1.0 / float(n) : u.f[5 + (k >> 2)][k & 3]) * first;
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
