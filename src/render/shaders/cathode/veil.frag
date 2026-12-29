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
int layer(sampler2D of, ivec2 p)
{
    return int(texelFetch(of, ivec2(clamp(p.x, 0, textureSize(of, 0).x - 1), p.y), 0).a * 8.0 + 0.5);
}

/* whether a layer covers a dot some dots along and lines down from here, and the wave of every other dot in its cover there */
float covers(ivec2 at, float dot_, int k, int down, int of)
{
    int y = clamp(at.y + down, 0, textureSize(shown, 0).y - 1);
    return layer(shown, ivec2(at.x + int(floor(float(k) * dot_ + 0.5)), y)) == of ? 1.0 : 0.0;
}
float wave(ivec2 at, float dot_, int down, int of)
{
    float sum = 0.0, band = 0.0, skew = 0.0, about = 0.0;
    float apart = u.f[7].z / (u.f[7].w * u.f[1].x) / (RINGS * trap_stretch());
    for (int k = -9; k <= 9; k++) {
        float w = exp(-0.5 * float(k * k) * apart * apart), turn = (k & 1) == 0 ? w : -w, cover = covers(at, dot_, k, down, of);
        sum += w;
        skew += turn;
        band += turn * cover;
        about += w * cover;
    }
    return (band - about * skew / sum) / sum;
}
bool goes_on(ivec2 at, float dot_, int down, int of, float here)
{
    return covers(at, dot_, 0, down, of) == here && covers(at, dot_, -1, down, of) != here && covers(at, dot_, 1, down, of) != here;
}

/* a layer's cover as a weave (cathode.glsl): 1 where it is, else 0 */
ivec2 weave_at;
float weave_wide;       /* a dot, in the grid's places */
int weave_of;
vec3 weave_dot(ivec2 by) { return vec3(covers(weave_at, weave_wide, by.x, by.y, weave_of)); }
/* whether a dot is of this colour, against the step to the other of the two */
bool is_of(ivec2 by, vec3 colour, float step_) { vec3 e = weave_dot(by) - colour; return dot(e, e) < 0.25 * step_; }
/* whether a dot is one of the grid of these two colours, itself the first */
bool of_grid(ivec2 by, vec3 ours, vec3 others, float step_)
{
    if (!is_of(by, ours, step_))
        return false;
    int k;
    for (k = 0; k < 4; k++)
        if (is_of(by + BESIDE[k], ours, step_))
            return false;
    for (k = 0; k < 4; k++)
        if (is_of(by + 2 * BESIDE[k], ours, step_) && is_of(by + BESIDE[k], others, step_))
            break;
    if (k == 4)
        return false;
    for (k = 0; k < 4; k++)
        if (is_of(by + ivec2((k & 1) * 2 - 1, (k & 2) - 1), ours, step_))
            return true;
    return false;
}
/* xyz: how far this dot is from the mean of the two colours; w: how surely it is of a dither */
vec4 woven()
{
    vec3 here = weave_dot(ivec2(0)), beside[4];
    int k, j;
    for (k = 0; k < 4; k++)
        beside[k] = weave_dot(BESIDE[k]);
    vec4 best = vec4(0.0);
    for (k = 0; k < 4 && best.w < 1.0; k++) {
        /* with the colour on this side of it for the other one */
        vec3 d = here - beside[k], others = vec3(0.0);
        float step_ = dot(d, d), n = 0.0;
        if (step_ < 0.0000001)
            continue;
        int unlike = 0, tried = 0;
        for (j = 0; j < 4; j++) {
            vec3 e = beside[j] - here, o = beside[j] - beside[k];
            if (dot(e, e) >= 0.25 * step_)
                unlike++;
            if (dot(o, o) < 0.25 * step_) {
                others += beside[j];
                n += 1.0;
                if (j < k)
                    tried = 1;
            }
        }
        /* alone, or a gap of the grid with the other colour on three sides */
        if (tried == 1 || (unlike < 4 && n < 3.0))
            continue;
        others /= n;
        bool joined = false;
        for (j = 0; j < 4 && !joined; j++)
            joined = of_grid(BESIDE[j], others, here, step_) || of_grid(ivec2((j & 1) * 2 - 1, (j & 2) - 1), here, others, step_) || of_grid(2 * BESIDE[j], here, others, step_);
        if (!joined)
            continue;
        /* how many there are about it: its own line first, then those above and below, further and further */
        float many = 0.0;
        for (j = 0; j < 13 * 17 && many < 10.0; j++) {
            int line = j / 17;
            ivec2 by = ivec2(j % 17 - 8, (line & 1) == 0 ? line / 2 : -(line + 1) / 2);
            if (of_grid(by, here, others, step_) || of_grid(by, others, here, step_))
                many += 1.0;
        }
        float sure = smoothstep(5.0, 10.0, many);
        if (sure > best.w)
            best = vec4(0.5 * (here - others), sure);
    }
    return best;
}
bool woven_cover(ivec2 at, float dot_, int of)
{
    weave_at = at;
    weave_wide = dot_;
    weave_of = of;
    return woven().w > 0.5;
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy), size = textureSize(lines, 0), grid = textureSize(shown, 0);
    float dot_ = float(grid.x) / u.f[1].x;                  /* the grid's places to a dot */
    ivec2 at = ivec2(int((float(p.x) + 0.5) * float(grid.x) / float(size.x)), p.y), step_ = ivec2(int(dot_ + 0.5), 0);
    vec3 here = texelFetch(lines, p, 0).rgb;
    result = vec4(here, 1.0);
    if (u.f[3].x > 0.5 && texelFetch(fine, p, 0).a > 0.0)
        return;     /* strokes, which as fine as this alternate as a dither's dots do; or a sheet over the scene */
    int me = layer(shown, at), left = layer(shown, at - step_), right = layer(shown, at + step_);
    if (left == me && right == me)
        return;
    {
        /* from inside the dot, where it is no whole number of the grid's places wide */
        ivec2 in_ = at;
        if (dot_ > 1.5)
            in_.x += layer(shown, at + ivec2(1, 0)) != me ? -1 : layer(shown, at - ivec2(1, 0)) != me ? 1 : 0;
        if (layer(under, at - step_) != me && layer(under, at + step_) != me && woven_cover(in_, dot_, me)) {
            result.rgb = mix(here, to_light(texelFetch(behind, at, 0).rgb), 0.5);
            return;
        }
        /* or it shows between a layer's dots: half their colour, of those beside it */
        for (int k = 0; k < 2; k++) {
            int of = k == 0 ? left : right;
            if (of == me || layer(under, k == 0 ? at - step_ : at + step_) != me || !woven_cover(in_, dot_, of))
                continue;
            int dot_wide = int(float(size.x) / u.f[1].x + 0.5);
            vec3 cover = vec3(0.0);
            float n = 0.0;
            for (int j = 0; j < 4; j++) {
                ivec2 by = j == 0 ? ivec2(-1, 0) : j == 1 ? ivec2(1, 0) : j == 2 ? ivec2(0, -1) : ivec2(0, 1);
                if (covers(in_, dot_, by.x, by.y, of) > 0.5) {
                    cover += texelFetch(lines, clamp(p + by * ivec2(dot_wide, 1), ivec2(0), size - 1), 0).rgb;
                    n += 1.0;
                }
            }
            result.rgb = mix(here, cover / n, 0.5);
            return;
        }
    }
    if (left == me || right == me)
        return;
    bool under_left = layer(under, at - step_) == me, under_right = layer(under, at + step_) == me;
    bool gap = left == right && under_left && under_right;  /* this dot is what shows between two of a layer's */
    if (!gap && (under_left || under_right))
        return;
    int of = gap ? left : me;
    float mine = wave(at, dot_, 0, of), evens = clamp(gap ? -mine : mine, 0.0, 0.5);
    if (evens <= 0.0)
        return;
    float opposed = 0.0, tall = 1.0, cover = gap ? 0.0 : 1.0;
    for (int k = -2; k <= 2; k++)
        if (k != 0)
            opposed = max(opposed, -wave(at, dot_, k, of) / mine);
    if (opposed < 0.85) {
        int by = goes_on(at, dot_, -1, of, cover) || goes_on(at, dot_, 1, of, cover) ? 1 : 2;
        for (int way = -by; way <= by; way += 2 * by)
            for (int k = way; abs(k) <= TALLEST_LOOKED && goes_on(at, dot_, k, of, cover); k += way)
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
