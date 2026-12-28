#version 450
#extension GL_GOOGLE_include_directive : require
#include "tube.glsl"
layout(binding = 3) uniform sampler2D pairs;    /* the lines, filtered: read between two samples it is their mean */
layout(binding = 4) uniform sampler2D fine;         /* its alpha: how much here is sent finer than the picture's dots; there when f[3].x is 1 */

/* A dot of a 256-dot line is 0.0052 heights, 186 ns. All three guns pass about
   5 MHz (3 dB), as a good set's do from its component sockets: a narrower band
   for colour, which composite video and S-Video have, would dull every small
   coloured thing. That filter is Gaussian: no ringing.

   A composite set also has a trap, to keep the colour signal at 3.58 MHz out of
   the brightness, and it takes with it whatever detail alternates about as
   fast. Every other column lit does, so games drew waterfalls, shadows and
   lamplight that way and let the set make them see-through. The trap here is
   for that: a narrow one, set to every other dot of the picture's own lines
   (2.7 MHz for 256 dots, 3.4 for 320) where a set's stands at the colour
   signal, and on all three guns alike so it mixes colours and never tints them.
   It is the same everywhere on the screen, whatever is drawn there. A letter's
   strokes are spread over many frequencies, so a narrow trap leaves them most
   of themselves: the narrower, the more, and the further into a striped area
   before its columns are gone. A narrow trap also rings: beside a strong edge
   it would draw faint columns that no one sent. So it takes no more from a
   place than stands out there from the dots on both its sides, which is all of
   a stripe, and nothing beside an edge.

   Every other dot is the dots' of the line there. A hires row has twice as many,
   and so may a layer's finer tiles and what a game lays over the picture:
   strokes two of those wide, with gaps as wide between them, alternate just as
   every other dot of the others does, and are writing. `fine` says where that is, as the engine drew it, and
   the trap leaves it: their own every other dot is the first filter's.

   Both run on the light the voltages make, where a set has them on the
   voltages: there each edge of a strong colour would lose light. */
const float WIDE = 0.00074;
const float TRAPS = 0.95;               /* how much of the alternation is taken */
const float RINGS = 0.016;              /* how far along the line the trap looks, a standard deviation: longer is narrower */
const float DOT = 0.00521;              /* the widest dot a set is sent, a 256-dot line's at 4:3 */

/* the first filter, `off` samples from here */
vec3 passed(float off, float apart, vec2 size)
{
    vec3 sum = vec3(0.0);
    float weight = 0.0;
    for (int k = -5; k <= 5; k++) {
        float a = float(k) * apart / WIDE, w = exp(-0.5 * a * a);
        float along = clamp((gl_FragCoord.x + off + float(k)) / size.x, 0.5 / size.x, 1.0 - 0.5 / size.x);
        sum += w * textureLod(pairs, vec2(along, gl_FragCoord.y / size.y), 0.0).rgb;
        weight += w;
    }
    return sum / weight;
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy), size = textureSize(pairs, 0);
    float shape = u.f[7].z / u.f[7].w, apart = shape / u.f[0].x;    /* one sample to the next, in heights */
    /* a picture stretched wider is the same signal: the trap is as much wider on the screen */
    float stretch = clamp(shape / (u.f[1].x * DOT), 1.0, 1.5);

    /* every other dot, in cycles to a height; finer dots than a set is sent are left to the first filter */
    float every_other = clamp(0.5 * u.f[1].x / shape, 60.0, 125.0);
    vec3 band = vec3(0.0), about = vec3(0.0);
    float bw = 0.0, aw = 0.0, gain = 0.0;
    int reach = int(2.6 * RINGS * stretch / (2.0 * apart));
    for (int k = -reach; k < reach; k++) {
        /* two samples a read */
        float off = 2.0 * float(k) + 0.5, x = off * apart, a = x / (RINGS * stretch);
        float along = clamp((float(p.x) + 0.5 + off) / float(size.x), 0.5 / float(size.x), 1.0 - 0.5 / float(size.x));
        vec3 e = textureLod(pairs, vec2(along, (float(p.y) + 0.5) / float(size.y)), 0.0).rgb;
        float far = exp(-0.5 * a * a), turn = cos(2.0 * PI * every_other * x), wave = far * turn;
        band += wave * e;
        bw += wave;
        about += far * e;
        aw += far;
        gain += wave * turn;
    }
    /* what alternates so and nothing of the level it alternates about. The first filter has lessened it already */
    float soft = exp(-2.0 * PI * PI * every_other * every_other * WIDE * WIDE);
    vec3 trapped = (band - about * (bw / aw)) / (gain * cos(PI * every_other * apart));
    float dot_wide = 0.5 / (every_other * apart);       /* in samples */
    vec3 here = passed(0.0, apart, vec2(size));
    float traps = TRAPS;
    if (u.f[3].x > 0.5)
        traps *= 1.0 - clamp(texelFetch(fine, p, 0).a, 0.0, 1.0);
    vec3 left = here - passed(-dot_wide, apart, vec2(size)), right = here - passed(dot_wide, apart, vec2(size));
    /* half of it is the whole of a stripe; its slowest wave alone, which the trap takes, is a little higher in the middle */
    vec3 most = 0.65 * max(min(left, right), 0.0), least = 0.65 * min(max(left, right), 0.0);
    result = vec4(here - clamp(traps * soft * trapped, least, most), 1.0);
}
