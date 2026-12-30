#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D dots;     /* the light of each dot the console sends, and the grid of a dither (weave.frag) */
layout(binding = 3) uniform sampler2D waves;    /* the wave of every other dot about each (wave.frag) */
layout(binding = 4) uniform sampler2D sure;     /* how surely a dot of a grid is of a dither (woven.frag) */

/* What each dot drives the guns with: nothing is enlarged and nothing is blurred. The beam's shape comes after
   (gun.frag, beam.frag).

   All three guns pass about 8 MHz (3 dB), as a good set's do from its component sockets: a narrower band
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

   It runs on the light the voltages make, where a set has it on the
   voltages: there each edge of a strong colour would lose light. */
int dot_;       /* texels to a dot */
GRID_OF(dots, dot_)
/* what stands out at a dot from the dots on both its sides, halved */
vec3 stands(vec3 here, vec3 left, vec3 right)
{
    left = here - left;
    right = here - right;
    return 0.5 * (max(min(left, right), 0.0) + min(max(left, right), 0.0));
}
bool goes_on(ivec2 p, int down, vec3 out_)
{
    return dot(stands(at_dot(p, ivec2(0, down)).rgb, at_dot(p, ivec2(-1, down)).rgb, at_dot(p, ivec2(1, down)).rgb), out_) > 0.25 * dot(out_, out_);
}
bool same(vec3 a, vec3 b) { a -= b; return dot(a, a) < 0.0000001; }
vec3 trapped(ivec2 p, vec3 here, vec3 out_)
{
    vec3 mine = texelFetch(waves, p, 0).rgb, taken = clamp(mine, min(out_, 0.0), max(out_, 0.0));
    if (dot(taken, taken) < 0.00000001)
        return here;
    float opposed = 0.0, own = max(dot(mine, mine), 0.00000001);
    int lines = textureSize(waves, 0).y - 1;
    for (int k = -2; k <= 2; k++)
        if (k != 0)
            opposed = max(opposed, -dot(mine, texelFetch(waves, ivec2(p.x, clamp(p.y + k, 0, lines)), 0).rgb) / own);
    float tall = 1.0;
    if (opposed < 0.85) {
        /* a column of every other line's dots is one as well */
        int by = goes_on(p, -1, out_) || goes_on(p, 1, out_) ? 1 : 2;
        for (int way = -by; way <= by; way += 2 * by)
            for (int k = way; abs(k) <= TALLEST_LOOKED && tall < 16.0 && goes_on(p, k, out_); k += way)
                tall += float(by);
    }
    return here - combed(opposed, tall) * taken;
}

float sure_at(ivec2 p, ivec2 by) { return texelFetch(sure, clamp(p + by * ivec2(dot_, 1), ivec2(0), textureSize(sure, 0) - 1), 0).a; }
/* how surely a dither has a dot of these two colours in one place beside this one */
float joins(ivec2 p, ivec2 by, float known, vec3 one, vec3 other, float step_)
{
    return known > 0.0 && of_pair(p, by, at_dot(p, by), one, other, step_) ? known : 0.0;
}
/* xyz: how far this dot is from the mean of a dither's two colours; w: how surely it is of one. The grid's own dots are; so is
   one at a section's edge that is alone, and a gap in it with the other colour on three sides */
vec4 woven(ivec2 p, vec4 here, vec4 beside[4])
{
    vec4 near = vec4(sure_at(p, BESIDE[0]), sure_at(p, BESIDE[1]), sure_at(p, BESIDE[2]), sure_at(p, BESIDE[3]));
    vec4 next = vec4(sure_at(p, 2 * BESIDE[0]), sure_at(p, 2 * BESIDE[1]), sure_at(p, 2 * BESIDE[2]), sure_at(p, 2 * BESIDE[3]));
    vec4 corner = vec4(sure_at(p, ivec2(-1, -1)), sure_at(p, ivec2(1, -1)), sure_at(p, ivec2(-1, 1)), sure_at(p, ivec2(1, 1)));
    float own = here.a > 0.5 ? texelFetch(sure, p, 0).a : 0.0;
    vec4 most = max(near, max(next, corner)), best = vec4(0.0);
    if (max(own, max(max(most.x, most.y), max(most.z, most.w))) <= 0.0)
        return best;
    for (int k = 0; k < 4 && best.w < 1.0; k++) {
        /* with the colour on this side of it for the other one */
        vec3 other = beside[k].rgb, d = here.rgb - other;
        float step_ = dot(d, d);
        if (step_ < 0.0000001)
            continue;
        /* one beside it of a colour that was tried already says nothing new */
        if ((k > 0 && other == beside[0].rgb) || (k > 1 && other == beside[1].rgb) || (k > 2 && other == beside[2].rgb))
            continue;
        bvec4 unlike = bvec4(!alike(beside[0].rgb, here.rgb, step_), !alike(beside[1].rgb, here.rgb, step_), !alike(beside[2].rgb, here.rgb, step_), !alike(beside[3].rgb, here.rgb, step_));
        vec4 is_other = vec4(alike(beside[0].rgb, other, step_), alike(beside[1].rgb, other, step_), alike(beside[2].rgb, other, step_), alike(beside[3].rgb, other, step_));
        float n = dot(is_other, vec4(1.0));
        if (!all(unlike) && n < 3.0)
            continue;
        vec3 others = (is_other.x * beside[0].rgb + is_other.y * beside[1].rgb + is_other.z * beside[2].rgb + is_other.w * beside[3].rgb) / n;
        float w = own > 0.0 && alike(partner(p, ivec2(0), here.a), others, step_) ? own : 0.0;
        for (int j = 0; j < 4 && w < 1.0; j++) {
            w = max(w, joins(p, BESIDE[j], near[j], others, here.rgb, step_));
            w = max(w, joins(p, ivec2((j & 1) * 2 - 1, (j & 2) - 1), corner[j], here.rgb, others, step_));
            w = max(w, joins(p, 2 * BESIDE[j], next[j], here.rgb, others, step_));
        }
        if (w > best.w)
            best = vec4(0.5 * (here.rgb - others), w);
    }
    return best;
}
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    dot_ = int(u.f[3].x);
    vec4 self = texelFetch(dots, p, 0);
    vec3 here = self.rgb;
    result = vec4(here, 1.0);
    vec4 beside[4];
    beside[0] = at_dot(p, BESIDE[0]);
    beside[1] = at_dot(p, BESIDE[1]);
    if (same(here, beside[0].rgb) && same(here, beside[1].rgb))
        return;         /* it alternates with neither beside it, as nearly everywhere */
    beside[2] = at_dot(p, BESIDE[2]);
    beside[3] = at_dot(p, BESIDE[3]);
    vec4 weave = vec4(0.0);
    if (!same(here, beside[2].rgb) || !same(here, beside[3].rgb))
        weave = woven(p, self, beside);
    result.rgb = here - weave.xyz;
    if (weave.w < 1.0) {
        vec3 out_ = stands(here, beside[0].rgb, beside[1].rgb);
        result.rgb = mix(dot(out_, out_) < 0.00000001 ? here : trapped(p, here, out_), result.rgb, weave.w);
    }
}
