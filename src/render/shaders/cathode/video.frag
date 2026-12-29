#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D lines;        /* the lines' light, some samples to a dot */
layout(binding = 3) uniform sampler2D dots;         /* three of them to each dot (weave.frag), */
layout(binding = 4) uniform sampler2D fine;         /* its alpha: how much here is sent finer than the picture's dots; there when f[3].x is 1 */
layout(binding = 11) uniform sampler2D ran;         /* and what the trap and the dithers made of them (dots.frag) */

/* For a scene with edges between dots: what dots.frag did to its dots, laid on the raster's samples, whose edges stay where they
   are. A sample is of the one or the other of the two it lies between, or a mixture where an edge crosses it, and has as much of
   what was done to each as it has of its colour.

   Every other dot is the dots' of the line there. A hires row has twice as many,
   and so may a layer's finer tiles and what a game lays over the picture:
   strokes two of those wide, with gaps as wide between them, alternate just as
   every other dot of the others does, and are writing. `fine` says where that is, as the engine drew it, and
   the trap leaves it. */
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    vec3 here = texelFetch(lines, p, 0).rgb;
    result = vec4(here, 1.0);
    float strokes = u.f[3].x > 0.5 ? clamp(texelFetch(fine, p, 0).a, 0.0, 1.0) : 0.0;
    int last = textureSize(dots, 0).x - 1;
    float at = (float(p.x) + 0.5) * float(last + 1) / u.f[0].x - 0.5;
    ivec2 l = ivec2(clamp(int(floor(at)), 0, last), p.y), r = ivec2(min(l.x + 1, last), p.y);
    vec3 a = texelFetch(dots, l, 0).rgb, b = texelFetch(dots, r, 0).rgb;
    vec3 done_a = texelFetch(ran, l, 0).rgb - a, done_b = texelFetch(ran, r, 0).rgb - b, d = b - a;
    float apart = dot(d, d), t = apart > 0.0000001 ? clamp(dot(here - a, d) / apart, 0.0, 1.0) : at - float(l.x) < 0.5 ? 0.0 : 1.0;
    vec3 done = mix(done_a, done_b, t), off = here - mix(a, b, t);
    float much = dot(done, done);
    if (much > 0.0)         /* a colour that is neither's is something else, too narrow for a dot of its own */
        result.rgb = max(here + done * (1.0 - strokes) * (1.0 - smoothstep(0.1, 0.5, dot(off, off) / much)), 0.0);
}
