#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) in vec2 v_t;
layout(location = 1) in vec2 v_p;
layout(location = 0) out vec4 o;

/* the texel step from one screen row to the next at p: the shorter, by length, of the steps from the
   row above and to the row below, each by its row's own matrix. A jump of the matrix between two rows
   is then in neither row's step: each keeps its other, ordinary neighbour's. Where both agree (a
   perspective ramp) it is that step. A neighbour that is no Mode 7 (or the picture's edge) is marked
   by 1e30 in f[6] or f[7], and the step is the other's; with neither, the matrix's own */
vec2 row_step(vec2 p)
{
    vec2 b = vec2(u.f[4].y, u.f[5].y);
    float r = floor(p.y);
    bool in_up = r > float(u.i[7].z), in_down = r < float(u.i[6].w) - 1.0;
    bool has_up = in_up || u.f[6].x < 1e29, has_down = in_down || u.f[7].x < 1e29;
    vec2 up = in_up ? b : u.f[6].xy + u.f[6].zw * p.x;
    vec2 down = in_down ? b : u.f[7].xy + u.f[7].zw * p.x;
    if (!has_up)
        return has_down ? down : b;
    if (!has_down)
        return up;
    return dot(up, up) <= dot(down, down) ? up : down;
}

/* the plane's texel `cell` as the layer draws it, its colour and 1: all 0 where see-through, as the kind (i[6].x: 1 BG1, 2 and 3
   BG2's priorities) says. It gives the colour back, and the loop that asks adds it up: with the sum handed in to be added to
   (inout), an Adreno 740 lost every second texel of the loop, and the ground had a dark grid along its texels' edges */
vec4 texel_seen(ivec2 cell)
{
    int kind = u.i[6].x, prow = u.i[2].w;
    uint p = m7_texel(cell, u.i[6].y, 0, u.i[6].z);
    vec4 c = vec4(0.0);
    if (p != 0x100u) {
        if (kind == 1) {
            if (p != 0u)
                c = vec4(u.i[3].z != 0 ? direct(p, 0u) : palette(p, prow), 1.0);
        } else if ((p & 0x7Fu) != 0u && (p >> 7) == uint(kind - 2)) {
            c = vec4(palette(p & 0x7Fu, prow), 1.0);
        }
    }
    return c;
}

/* The footprint: a parallelogram of centre t and edges dx and dy, in some texture's texels, and the share of its area in each
   texel it touches, exactly. All of it is worked in coordinates from the texel the footprint starts in, so its numbers are a
   few units and carry an error of about 1e-7 of a texel (the subtraction t - i0 is exact: both are within a factor of two of
   each other), whatever the plane coordinate (up to 1024 on the console's plane, where one unit in the last place of t is
   6e-5; twice that for each doubling of a whole map's plane).
   The share is a sum over the four sides (Green's theorem): the area of the footprint inside the texel (c.x, c.y) is what lies
   right of the texel's left side and left of each side of the footprint, no further than one texel, over the rows the side
   crosses there. A side is a straight line, so that is the height it crosses times the mean of a clamped straight line, which
   has a closed form: no polygon is cut, and nothing is kept in an array read at an index known only as the shader runs, which
   the GPUs of phones keep in memory (a flight over a turned ground took 25 ms a picture of an iPhone 15 Pro Max's for it). */
ivec2 foot_from, foot_n;                        /* the first texel it touches, and how many across and down */
vec2 foot_0, foot_1, foot_2, foot_3;            /* its corners, from that texel */
vec2 foot_slope;                                /* across for each down, along dx and along dy */
float foot_area;                                /* 0: it is the one texel at its centre */

/* Seen from the side a footprint is a sliver, and one thinner than its corners' own rounding would lose its area. It is taken as
   1/256 of a texel thick at least: the shorter edge is moved off the longer one's line by what is missing */
void thicken(inout vec2 dx, inout vec2 dy)
{
    float area = dx.x * dy.y - dx.y * dy.x, x2 = dot(dx, dx), y2 = dot(dy, dy), most = max(x2, y2);
    float lacks = sqrt(most) / 256.0 - abs(area);
    if (lacks <= 0.0 || abs(area) < 1e-9)
        return;
    lacks *= (area < 0.0 ? -1.0 : 1.0) / most;
    if (x2 >= y2)
        dy += vec2(-dx.y, dx.x) * lacks;
    else
        dx += vec2(dy.y, -dy.x) * lacks;
}

void footprint(vec2 t, vec2 dx, vec2 dy)
{
    thicken(dx, dy);
    vec2 hx = 0.5 * dx, hy = 0.5 * dy, e = abs(hx) + abs(hy);
    ivec2 last = ivec2(floor(t + e));
    foot_from = ivec2(floor(t - e));
    foot_n = min(last - foot_from + 1, ivec2(4));
    foot_area = abs(dx.x * dy.y - dx.y * dy.x);
    if (foot_from == last || foot_area < 1e-9) {
        foot_from = ivec2(floor(t));
        foot_n = ivec2(1);
        foot_area = 0.0;
        return;
    }
    vec2 c = t - vec2(foot_from);
    foot_0 = c - hx - hy;
    foot_1 = c + hx - hy;
    foot_2 = c + hx + hy;
    foot_3 = c - hx + hy;
    foot_slope = vec2(dx.y != 0.0 ? dx.x / dx.y : 0.0, dy.y != 0.0 ? dy.x / dy.y : 0.0);
}

/* the mean of clamp(x, 0, 1) as x goes evenly from a to b */
float clamped_mean(float a, float b)
{
    float d = b - a;
    if (abs(d) < 1e-3)
        return clamp(0.5 * (a + b), 0.0, 1.0);
    vec2 v = vec2(a, b), k = clamp(v, 0.0, 1.0);
    vec2 g = k * (v - 0.5 * k);                 /* the integral from 0: 0, then v * v / 2, then v - 1 / 2 */
    return (g.y - g.x) / d;
}

/* the side from corner a to corner b, its slope s: its part of the area in the texel cell */
float side_part(vec2 a, vec2 b, float s, vec2 cell)
{
    float y0 = clamp(a.y, cell.y, cell.y + 1.0), y1 = clamp(b.y, cell.y, cell.y + 1.0);
    if (y0 == y1)
        return 0.0;
    return (y1 - y0) * clamped_mean(a.x + (y0 - a.y) * s - cell.x, a.x + (y1 - a.y) * s - cell.x);
}

/* the footprint's area in the texel `cell` (from foot_from); 1 where it is one texel */
float foot_part(ivec2 cell)
{
    vec2 c = vec2(cell);
    if (foot_area == 0.0)
        return 1.0;
    return abs(side_part(foot_0, foot_1, foot_slope.x, c) + side_part(foot_1, foot_2, foot_slope.y, c) +
               side_part(foot_2, foot_3, foot_slope.x, c) + side_part(foot_3, foot_0, foot_slope.y, c));
}

/* where a pixel spans no more than a texel: the mean of the plane over the pixel's footprint (the texel steps across and down a
   pixel its edges), exactly: each texel it touches (at most 4 a side) counts by the share of its area inside it. A footprint
   inside one texel is that texel (the one fetch), and so is one with no area (a matrix that folds the plane): the texel at its
   centre. The weights are the areas over their sum, so they add to exactly 1 (to rounding) and a texel a footprint edge only
   touches, through the error of t itself, has a weight of that error: below 1e-3 for the interpolated t of any GPU, so that no
   colour (255 levels) moves by half a level. */
vec4 magnified(vec2 t, vec2 dx, vec2 dy)
{
    vec4 acc = vec4(0.0);
    float total = 0.0;
    footprint(t, dx, dy);
    if (foot_area == 0.0)
        return texel_seen(foot_from);
    for (int cj = 0; cj < foot_n.y; cj++)
        for (int ci = 0; ci < foot_n.x; ci++) {
            float wt = foot_part(ivec2(ci, cj));
            if (wt > 1e-7) {
                total += wt;
                acc += texel_seen(foot_from + ivec2(ci, cj)) * wt;
            }
        }
    return total > 0.0 ? acc / total : acc;
}

/* Where a pixel's footprint is longer than a texel, the plane in colour is read by plain arithmetic, the same
   on every GPU: no hardware filter, no hardware choice of level. The plane's levels are each the box mean of the
   one below (premultiplied, 8 bits). The level k is the smallest at which no edge of the footprint is longer than
   a texel (a texel of level k is 2^k of the plane's), chosen from the exponent of the longest edge by integer
   operations (a footprint up to 1/64 over a texel still counts as one, so the choice does not flip on the noise of a
   derivative at a power of two); then each texel of level k the footprint touches (at most 4 a side) counts by its
   share of the area, exactly as in `magnified`. The result is the area mean over the footprint
   except that a level-k texel the footprint covers in part is read as its whole mean: the error is how far
   the plane varies inside that texel, at most one footprint (a level-k texel is at most twice the footprint's
   longer edge), and nothing where the footprint covers whole texels or the plane is flat. */
int cover_k;

/* the footprint (centre t, edges dx and dy, in the texels of a texture of side `size`, itself a power of two) in the texels of
   its level k, which is cover_k */
void cover(vec2 t, vec2 dx, vec2 dy, int size)
{
    float l = max(length(dx), length(dy)) * (64.0 / 65.0);
    int k = 0, top = findMSB(size);
    if (l > 1.0) {
        int bits = floatBitsToInt(l);
        k = ((bits >> 23) & 255) - 127 + ((bits & 0x7FFFFF) != 0 ? 1 : 0);
    }
    k = min(k, top);
    float sc = 1.0 / float(1 << k);                 /* exact: a power of two */
    cover_k = k;
    footprint(t * sc, dx * sc, dy * sc);
}

/* a texel's share of the footprint; c: the texel, in the level's own */
float cover_part(ivec2 at, out ivec2 c)
{
    c = foot_from + at;
    return foot_area == 0.0 ? 1.0 : foot_part(at) / foot_area;
}

/* the texels under the footprint that cover() set, from a 2D texture (rep: repeating, else transparent outside it) or a layer of
   an array, each at the cover's level */
vec4 gather(sampler2D tex, bool rep)
{
    vec4 acc = vec4(0.0);
    ivec2 sz = textureSize(tex, cover_k), c;
    for (int j = 0; j < foot_n.y; j++)
        for (int i = 0; i < foot_n.x; i++) {
            float w = cover_part(ivec2(i, j), c);
            if (w <= 0.0)
                continue;
            if (rep)
                c &= sz - 1;
            else if (c.x < 0 || c.y < 0 || c.x >= sz.x || c.y >= sz.y)
                continue;
            acc += texelFetch(tex, c, cover_k) * w;
        }
    return acc;
}

vec4 gather(sampler2DArray tex, int layer, bool rep)
{
    vec4 acc = vec4(0.0);
    ivec2 sz = textureSize(tex, cover_k).xy, c;
    for (int j = 0; j < foot_n.y; j++)
        for (int i = 0; i < foot_n.x; i++) {
            float w = cover_part(ivec2(i, j), c);
            if (w <= 0.0)
                continue;
            if (rep)
                c &= sz - 1;
            else if (c.x < 0 || c.y < 0 || c.x >= sz.x || c.y >= sz.y)
                continue;
            acc += texelFetch(tex, ivec3(c, layer), cover_k) * w;
        }
    return acc;
}

/* the plane in colour over the footprint (centre t, edges dx, dy in plane texels), one read of it in this row's
   palette. Outside the plane (i[6].y): 0 it repeats, read repeating (tc1); 1 it is see-through, read as
   transparent outside (tc2); 2 tile 0 repeats there: tile 0 repeated everywhere (tc1, 8 x 8), plus the plane, less
   tile 0 repeated across the plane (layer i[5].z of ta2), both transparent outside, so every footprint mixes the
   plane and tile 0 by how much of it each has. Past the full-size planes: the base palette's (tc1, tc2, ta2), plus
   this palette's at a quarter's side (layer i[7].y of ta0 or ta1, as the plane is read), less the base's at that
   size (layer i[6].x - 1); tile 0 this palette's (ta0's layer i[7].y), and the plane of tile 0 repeated corrected
   the same way (layers i[5].x and i[6].x + 2 of ta1). Each texture is read at its own level for its own texels:
   the footprint in a quarter-size plane's texels is a quarter as long */
vec4 filtered(vec2 t, vec2 dx, vec2 dy)
{
    int outside = u.i[6].y, over = u.i[7].y, kind = u.i[6].x;
    vec4 c;
    if (outside == 0) {
        cover(t, dx, dy, textureSize(tc1, 0).x);
        c = gather(tc1, true);
        if (over >= 0) {
            int sz = textureSize(ta0, 0).x;
            float sc = float(sz) / float(textureSize(ti0, 0).x);
            cover(t * sc, dx * sc, dy * sc, sz);
            c.rgb += gather(ta0, over, true).rgb - gather(ta0, kind - 1, true).rgb;
        }
    } else {
        cover(t, dx, dy, textureSize(tc2, 0).x);
        c = gather(tc2, false);
        if (over >= 0) {
            int sz = textureSize(ta1, 0).x;
            float sc = float(sz) / float(textureSize(ti0, 0).x);
            cover(t * sc, dx * sc, dy * sc, sz);
            c.rgb += gather(ta1, over, false).rgb - gather(ta1, kind - 1, false).rgb;
        }
        if (outside == 2) {
            vec4 t0, r;
            if (over >= 0) {
                cover(t, dx, dy, textureSize(ta0, 0).x);
                t0 = gather(ta0, over, true);
            } else {
                cover(t, dx, dy, textureSize(tc1, 0).x);
                t0 = gather(tc1, true);
            }
            cover(t, dx, dy, textureSize(ta2, 0).x);
            r = gather(ta2, u.i[5].z, false);
            if (over >= 0 && u.i[5].x >= 0) {
                int sz = textureSize(ta1, 0).x;
                float sc = float(sz) / float(textureSize(ti0, 0).x);
                cover(t * sc, dx * sc, dy * sc, sz);
                r.rgb += gather(ta1, u.i[5].x, false).rgb - gather(ta1, kind + 2, false).rgb;
            }
            c += t0 - r;
        }
    }
    c.a = clamp(c.a, 0.0, 1.0);
    c.rgb = clamp(c.rgb, vec3(0.0), vec3(c.a));
    return c;
}

void main()
{
    vec2 hh = nshvc_half(v_p);    /* before anything discards */
    /* the footprint: across, from this row's matrix; down, by the true step between rows */
    vec2 extra = row_step(v_p) - vec2(u.f[4].y, u.f[5].y);
    vec2 dx = dFdx(v_t) + extra * dFdx(v_p.y), dy = dFdy(v_t) + extra * dFdy(v_p.y);
    float lx = length(dx), ly = length(dy);
    vec4 acc = vec4(0.0);
    /* the texel point with this row's own rounding; the span across a pixel, the matrix's */
    vec2 t = v_t + m7_line_round(int(floor(v_p.y)));
    if (u.i[7].x != 0 && max(lx, ly) > 1.0)
        acc = filtered(t, dx, dy);
    else
        acc = magnified(t, dx, dy);
    int m = cover_mask(acc.a);
    if (m == 0)
        discard;
    gl_SampleMask[0] = m;
    o = nshvc_maths(acc.rgb / acc.a, u.f[3].x, v_p, hh);
}
