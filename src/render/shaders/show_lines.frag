#version 450
#extension GL_GOOGLE_include_directive : require
#include "tube.glsl"
layout(binding = 2) uniform sampler2D picture;

/* squares stand in for light here: close, cheap, and exact for a flat colour */
vec3 pixel(ivec2 p)
{
    vec3 c = texelFetch(picture, clamp(p, ivec2(0), textureSize(picture, 0) - 1), 0).rgb;
    return c * c;
}

/* One scanline is the picture's rows under it, weighted to the middle so a row
   beside it, or a pixel its edge crosses, does not leak in. Art drawn a row a
   line comes through whole; finer pictures are averaged as a camera would. */
void main()
{
    /* the scene, drawn on this raster: a sample for a sample along the line, and some rows to each line */
    ivec2 p = ivec2(gl_FragCoord.xy);
    int rows = textureSize(picture, 0).y / int(u.f[0].y);
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    for (int k = 0; k < rows; k++) {
        float w = 1.0 - smoothstep(0.24, 0.5, abs((float(k) + 0.5) / float(rows) - 0.5));
        sum += w * pixel(ivec2(p.x, p.y * rows + k));
        weight += w;
    }
    result = vec4(to_light(sqrt(sum / weight)), 1.0);
}
