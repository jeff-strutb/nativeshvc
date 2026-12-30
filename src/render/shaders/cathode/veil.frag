#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D lines;        /* the lines' light */
layout(binding = 3) uniform sampler2D shown;        /* alpha: the layer each dot shows, in eighths */
layout(binding = 4) uniform sampler2D under;        /* alpha: the layer behind that */
layout(binding = 11) uniform sampler2D behind;      /* and its colour */

layout(binding = 12) uniform sampler2D fine;        /* its alpha: where the picture is sent finer than its dots; there when f[3].x is 1 */

/* A layer drawn on every other dot is meant to be seen through: a shadow,
   a waterfall, lamplight. A set could only smear the finished picture until the
   two ran together, and whatever lay behind was smeared with it. Here the layer
   is still apart from what it covers, so only the layer's cover is evened
   out: half of it on every dot, over a background as sharp as it was drawn.

   How much of the cover alternates is what the trap and the comb of a set would find
   (dots.frag; cathode.glsl combed), and it is the same everywhere: a letter is on its layer too. */
int layer_in(sampler2D of, ivec2 p) { return int(texelFetch(of, p, 0).a * 8.0 + 0.5); }
int layer(sampler2D of, ivec2 p) { return layer_in(of, ivec2(clamp(p.x, 0, textureSize(of, 0).x - 1), p.y)); }

/* A layer's cover, dot by dot from here: `seen_at` is the place in the grid, `dot_` its places to a dot, `of` the layer */
ivec2 seen_at, seen_last;
float dot_;
bool covers(int k, int down, int of)
{
    return layer_in(shown, ivec2(clamp(seen_at.x + int(floor(float(k) * dot_ + 0.5)), 0, seen_last.x), clamp(seen_at.y + down, 0, seen_last.y))) == of;
}
/* the wave of every other dot in it, as wave.frag has it of the light */
float weight[10], sum, skew;
void weights()
{
    float apart = u.f[7].z / (u.f[7].w * u.f[1].x) / (RINGS * trap_stretch());
    weight[0] = sum = skew = 1.0;
    for (int k = 1; k <= 9; k++) {
        weight[k] = exp(-0.5 * float(k * k) * apart * apart);
        sum += 2.0 * weight[k];
        skew += (k & 1) == 0 ? 2.0 * weight[k] : -2.0 * weight[k];
    }
}
float wave(int down, int of)
{
    float band = covers(0, down, of) ? 1.0 - skew / sum : 0.0;
    for (int k = 1; k <= 9; k++)
        band += weight[k] * (((k & 1) == 0 ? 1.0 : -1.0) - skew / sum) * float(int(covers(-k, down, of)) + int(covers(k, down, of)));
    return band / sum;
}
bool goes_on(int down, int of, bool here)
{
    return covers(0, down, of) == here && covers(-1, down, of) != here && covers(1, down, of) != here;
}

/* Whether the cover is a weave there (cathode.glsl): its two colours are covered and not. A dot is one of the grid if it is unlike
   all four beside it, and like one next but one and one across a corner */
bool of_grid(ivec2 by, int of, bool is)
{
    if (covers(by.x, by.y, of) != is)
        return false;
    int k;
    for (k = 0; k < 4; k++)
        if (covers(by.x + BESIDE[k].x, by.y + BESIDE[k].y, of) == is)
            return false;
    for (k = 0; k < 4; k++)
        if (covers(by.x + (k & 1) * 2 - 1, by.y + (k & 2) - 1, of) == is)
            break;
    if (k == 4)
        return false;
    for (k = 0; k < 4; k++)
        if (covers(by.x + 2 * BESIDE[k].x, by.y + 2 * BESIDE[k].y, of) == is)
            return true;
    return false;
}
/* a line's cover from ten dots before here to ten after, a bit each; and the dots of the third of five such lines that are of the
   grid, as of_grid has them, all at once */
uint row(int down, int of)
{
    uint bits = 0u;
    for (int k = 0; k <= 20; k++)
        bits |= uint(covers(k - 10, down, of)) << uint(k);
    return bits;
}
uint grid_of(uint a, uint b, uint c, uint d, uint e)
{
    uint beside = b | d;
    return c & ~(c << 1 | c >> 1 | beside) & (beside << 1 | beside >> 1) & (c << 2 | c >> 2 | a | e);
}
bool woven_cover(int of)
{
    bool here = covers(0, 0, of);
    /* alone, or a gap of the grid with the other colour on three sides */
    int unlike = int(covers(-1, 0, of) != here) + int(covers(1, 0, of) != here);
    if (unlike == 0)
        return false;
    unlike += int(covers(0, -1, of) != here);
    if (unlike < 2)
        return false;
    unlike += int(covers(0, 1, of) != here);
    if (unlike < 3)
        return false;
    bool joined = false;
    for (int j = 0; j < 4 && !joined; j++)
        joined = of_grid(BESIDE[j], of, !here) || of_grid(ivec2((j & 1) * 2 - 1, (j & 2) - 1), of, here) || of_grid(2 * BESIDE[j], of, here);
    if (!joined)
        return false;
    /* how many there are about it, eight dots to both sides on six lines above and six below. Eight are enough */
    int many = 0;
    uint a = row(-8, of), b = row(-7, of), c = row(-6, of), d = row(-5, of);
    for (int line = -6; line <= 6 && many < 8; line++) {
        uint e = row(line + 2, of);
        many += bitCount((grid_of(a, b, c, d, e) | grid_of(~a, ~b, ~c, ~d, ~e)) & 0x7FFFCu);
        a = b, b = c, c = d, d = e;
    }
    return many >= 8;
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy), size = textureSize(lines, 0), grid = textureSize(shown, 0);
    dot_ = float(grid.x) / u.f[1].x;                        /* the grid's places to a dot */
    ivec2 at = ivec2(int((float(p.x) + 0.5) * float(grid.x) / float(size.x)), p.y), step_ = ivec2(int(dot_ + 0.5), 0);
    vec3 here = texelFetch(lines, p, 0).rgb;
    result = vec4(here, 1.0);
    int me = layer_in(shown, at), left = layer(shown, at - step_), right = layer(shown, at + step_);
    if (left == me && right == me)
        return;             /* as nearly everywhere */
    if (u.f[3].x > 0.5 && texelFetch(fine, p, 0).a > 0.0)
        return;     /* strokes, which as fine as this alternate as a dither's dots do; or a sheet over the scene */
    bool under_left = layer(under, at - step_) == me, under_right = layer(under, at + step_) == me;
    seen_last = grid - 1;
    /* from inside the dot, where it is no whole number of the grid's places wide */
    seen_at = at;
    if (dot_ > 1.5)
        seen_at.x += layer(shown, at + ivec2(1, 0)) != me ? -1 : layer(shown, at - ivec2(1, 0)) != me ? 1 : 0;
    if (!under_left && !under_right && woven_cover(me)) {
        result.rgb = mix(here, to_light(texelFetch(behind, at, 0).rgb), 0.5);
        return;
    }
    /* or it shows between a layer's dots: half their colour, of those beside it */
    for (int k = 0; k < 2; k++) {
        int of = k == 0 ? left : right;
        if (of == me || !(k == 0 ? under_left : under_right) || !woven_cover(of))
            continue;
        int dot_wide = int(float(size.x) / u.f[1].x + 0.5);
        vec3 cover = vec3(0.0);
        float n = 0.0;
        for (int j = 0; j < 4; j++) {
            ivec2 by = BESIDE[j];
            if (covers(by.x, by.y, of)) {
                cover += texelFetch(lines, clamp(p + by * ivec2(dot_wide, 1), ivec2(0), size - 1), 0).rgb;
                n += 1.0;
            }
        }
        result.rgb = mix(here, cover / n, 0.5);
        return;
    }
    if (left == me || right == me)
        return;
    bool gap = left == right && under_left && under_right;  /* this dot is what shows between two of a layer's */
    if (!gap && (under_left || under_right))
        return;
    int of = gap ? left : me;
    seen_at = at;
    weights();
    float mine = wave(0, of), evens = clamp(gap ? -mine : mine, 0.0, 0.5);
    if (evens <= 0.0)
        return;
    float opposed = 0.0, tall = 1.0;
    for (int k = -2; k <= 2; k++)
        if (k != 0)
            opposed = max(opposed, -wave(k, of) / mine);
    if (opposed < 0.85) {
        int by = goes_on(-1, of, !gap) || goes_on(1, of, !gap) ? 1 : 2;
        for (int way = -by; way <= by; way += 2 * by)
            for (int k = way; abs(k) <= TALLEST_LOOKED && goes_on(k, of, !gap); k += way)
                tall += float(by);
    }
    evens *= combed(opposed, tall);
    if (gap) {
        /* The layer beside a gap may be of two colours, as a letter's edge and the shadow of the letter before it are. What a
           set runs together is what stands out from the dots on both sides (dots.frag): a dark gap beside a dark shadow does
           not, however bright the stroke past it, and stays dark. */
        float dot_wide = float(size.x) / u.f[1].x;
        int l = clamp(int(float(p.x) + 0.5 - dot_wide), 0, size.x - 1), r = clamp(int(float(p.x) + 0.5 + dot_wide), 0, size.x - 1);
        vec3 left_ = here - texelFetch(lines, ivec2(l, p.y), 0).rgb, right_ = here - texelFetch(lines, ivec2(r, p.y), 0).rgb;
        result.rgb = here - evens * (max(min(left_, right_), 0.0) + min(max(left_, right_), 0.0));
    } else {
        result.rgb = mix(here, to_light(texelFetch(behind, at, 0).rgb), evens);
    }
}
