#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D dots;     /* weave.frag's */
layout(binding = 3) uniform sampler2D waves;    /* wave.frag's: its alpha */
int dot_;
GRID_OF(dots, dot_)

/* How surely each dot of a grid is of a dither: by how many of the same grid there are about it, on its own line and on six above
   and six below. A section is followed from line to line, however it leans, from a dot of it to one two along at most. Alpha: 0 none, 1 surely. */
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    dot_ = int(u.f[3].x);
    vec4 here = texelFetch(dots, p, 0);
    result = vec4(0.0);
    if (here.a < 0.5)
        return;
    vec3 other = partner(p, ivec2(0), here.a), across = here.rgb - other;
    float step_ = dot(across, across), many = texelFetch(waves, p, 0).a;
    for (int way = -1; way <= 1 && many < 10.0; way += 2) {
        int along = 0, missed = 0;
        for (int k = 1; k <= 6 && missed < 3 && many < 10.0; k++) {
            missed++;
            for (int j = 0; j < 5; j++) {
                ivec2 by = ivec2(along + ((j & 1) == 0 ? j / 2 : -(j + 1) / 2), k * way);
                if (of_pair(p, by, at_dot(p, by), here.rgb, other, step_)) {
                    ivec2 at = clamp(p + by * ivec2(dot_, 1), ivec2(0), textureSize(waves, 0) - 1);
                    many += texelFetch(waves, at, 0).a;
                    along = by.x;
                    missed = 0;
                    break;
                }
            }
        }
    }
    result = vec4(0.0, 0.0, 0.0, smoothstep(5.0, 10.0, many));
}
