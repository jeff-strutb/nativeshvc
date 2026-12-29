#version 450
#extension GL_GOOGLE_include_directive : require
#define WEAVES
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D lines;        /* the lines' light, some samples to a dot */
layout(binding = 3) uniform sampler2D pairs;        /* the same, filtered: read between two samples it is their mean */
layout(binding = 4) uniform sampler2D fine;         /* its alpha: how much here is sent finer than the picture's dots; there when f[3].x is 1 */

/* For a scene with edges between dots (dots.frag does the same for one of whole dots). All three guns pass about
   8 MHz (3 dB), as a good set's do from its component sockets: a narrower band
   for colour, which composite video and S-Video have, would dull every small
   coloured thing. That is a Gaussian, and part of the beam's width along the line (gun.frag).

   A composite set also has a trap, to keep the colour signal at 3.58 MHz out of
   the brightness, and it takes with it whatever detail alternates about as
   fast. Every other column lit does, so games drew waterfalls, shadows and
   lamplight that way and let the set make them see-through. The trap here is
   for that: a narrow one, set to every other dot of the picture's own lines
   (2.7 MHz for 256 dots, 3.4 for 320) where a set's stands at the colour
   signal, and on all three guns alike so it mixes colours and never tints them.
   A set's comb then says how much of that it may take (cathode.glsl combed), and it
   is the same everywhere on the screen, whatever is drawn there. A letter's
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
   the trap leaves it.

   It runs on the light the voltages make, where a set has it on the
   voltages: there each edge of a strong colour would lose light. */
vec3 sample_(int x, int y)
{
    return texelFetch(lines, clamp(ivec2(x, y), ivec2(0), textureSize(lines, 0) - 1), 0).rgb;
}
int weave_from;         /* the sample its dot is looked at from (main) */
float weave_wide;       /* a dot, in samples */
vec3 weave_dot(ivec2 by) { return sample_(weave_from + int(floor(float(by.x) * weave_wide + 0.5)), int(gl_FragCoord.y) + by.y); }
/* what stands out at a sample from what lies a dot to both its sides, halved */
vec3 stands(int x, int y, int step_)
{
    vec3 here = sample_(x, y), left = here - sample_(x - step_, y), right = here - sample_(x + step_, y);
    return 0.5 * (max(min(left, right), 0.0) + min(max(left, right), 0.0));
}
/* the wave of every other dot about a sample, by one sample a dot (dots.frag) */
vec3 wave_of(int x, int y, float dot_wide, float apart)
{
    vec3 band = vec3(0.0), about = vec3(0.0);
    float sum = 0.0, skew = 0.0;
    for (int k = -9; k <= 9; k++) {
        vec3 e = sample_(x + int(floor(float(k) * dot_wide + 0.5)), y);
        float w = exp(-0.5 * float(k * k) * apart * apart), turn = (k & 1) == 0 ? w : -w;
        sum += w;
        skew += turn;
        band += turn * e;
        about += w * e;
    }
    return (band - about * (skew / sum)) / sum;
}

bool same(vec3 a, vec3 b) { a -= b; return dot(a, a) < 0.0000001; }

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy), size = textureSize(lines, 0);
    float shape = u.f[7].z / u.f[7].w, apart = shape / u.f[0].x;    /* one sample to the next, in heights */
    /* every other dot, in cycles to a height; finer dots than a set is sent are the beam's to run together */
    float every_other = clamp(0.5 * u.f[1].x / shape, 60.0, 125.0);
    float dot_wide = 0.5 / (every_other * apart);       /* in samples */
    vec3 here = texelFetch(lines, p, 0).rgb;
    result = vec4(here, 1.0);

    float strokes = u.f[3].x > 0.5 ? clamp(texelFetch(fine, p, 0).a, 0.0, 1.0) : 0.0;
    /* a weave (cathode.glsl). A sample at its dot's edge looks from the one beside it, further in: a dot is no whole number of
       samples wide, and the next ones' would be missed */
    vec4 weave = vec4(0.0);
    if (strokes < 1.0) {
        int in_ = p.x + (same(here, sample_(p.x + 1, p.y)) ? same(here, sample_(p.x - 1, p.y)) ? 0 : 1 : -1), one = int(dot_wide + 0.5);
        if (!(same(here, sample_(in_ - one, p.y)) && same(here, sample_(in_ + one, p.y))) && !(same(here, sample_(in_, p.y - 1)) && same(here, sample_(in_, p.y + 1)))) {
            weave_from = in_;
            weave_wide = dot_wide;
            weave = woven();
            weave.w *= 1.0 - strokes;
        }
    }
    result.rgb = here - weave.w * weave.xyz;
    if (weave.w >= 1.0)
        return;

    /* what stands out here from the dots on both sides */
    int step_ = int(dot_wide + 0.5);
    vec3 left = here - texelFetch(lines, ivec2(max(p.x - step_, 0), p.y), 0).rgb;
    vec3 right = here - texelFetch(lines, ivec2(min(p.x + step_, size.x - 1), p.y), 0).rgb;
    vec3 most = 0.5 * max(min(left, right), 0.0), least = 0.5 * min(max(left, right), 0.0), out_ = most - least;
    out_ *= 1.0 - strokes;
    if (max(out_.r, max(out_.g, out_.b)) < 0.0001)
        return;     /* nothing does, as nearly everywhere */

    /* how strong the wave of every other dot is about here, wherever its crests lie. A picture stretched wider is the same
       signal: the trap is as much wider on the screen */
    float wide = RINGS * trap_stretch(), about_ = 0.0;
    vec3 even = vec3(0.0), odd = vec3(0.0), about = vec3(0.0);
    vec2 skew = vec2(0.0);
    int reach = int(2.6 * wide / (2.0 * apart));
    for (int k = -reach; k < reach; k++) {
        /* two samples a read */
        float off = 2.0 * float(k) + 0.5, x = off * apart, a = x / wide;
        float along = clamp((float(p.x) + 0.5 + off) / float(size.x), 0.5 / float(size.x), 1.0 - 0.5 / float(size.x));
        vec3 e = textureLod(pairs, vec2(along, (float(p.y) + 0.5) / float(size.y)), 0.0).rgb;
        float far = exp(-0.5 * a * a), turn = 2.0 * PI * every_other * x;
        vec2 wave = far * vec2(cos(turn), sin(turn));
        even += wave.x * e;
        odd += wave.y * e;
        skew += wave;
        about += far * e;
        about_ += far;
    }
    even = (even - about * (skew.x / about_)) / about_;
    odd = (odd - about * (skew.y / about_)) / about_;
    /* half the step between two colours that alternate: their wave's first harmonic is 4 / pi of it, seen here halved */
    vec3 stripes = sqrt(even * even + odd * odd) * (0.5 * PI / cos(PI * every_other * apart));
    vec3 mine = wave_of(p.x, p.y, dot_wide, dot_wide * apart / wide), stand = most + least;
    float opposed = 0.0, tall = 1.0, own = max(dot(mine, mine), 0.00000001), much = dot(stand, stand);
    for (int k = -2; k <= 2; k++)
        if (k != 0)
            opposed = max(opposed, -dot(mine, wave_of(p.x, p.y + k, dot_wide, dot_wide * apart / wide)) / own);
    if (opposed < 0.85) {
        int by = dot(stands(p.x, p.y - 1, step_), stand) > 0.25 * much || dot(stands(p.x, p.y + 1, step_), stand) > 0.25 * much ? 1 : 2;
        for (int way = -by; way <= by; way += 2 * by)
            for (int k = way; abs(k) <= TALLEST_LOOKED && dot(stands(p.x, p.y + k, step_), stand) > 0.25 * much; k += way)
                tall += float(by);
    }
    result.rgb = mix(here - combed(opposed, tall) * min(stripes, out_) * sign(stand), here - weave.xyz, weave.w);
}
