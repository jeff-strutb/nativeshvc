#version 450
#extension GL_GOOGLE_include_directive : require
/* blocks_flat: the pixel's block, or the blocks an edge between them crosses it with, each its one texel (blocks.vert finds a
   block's texel and blocks.frag its colour, as this does) */
#include "common.glsl"
layout(location = 0) in vec2 v_p;
layout(location = 1) flat in int v_high;
layout(location = 0) out vec4 o;

/* the texel the block at b0 shows: its value (0 none), its tile's palette, its priority */
uvec3 texel(vec2 b0)
{
    int kind = u.i[6].x;
    if (kind == 0) {
        int sxs = int(u.f[4].x), sys = int(u.f[4].y);
        int lx = sxs * int(b0.x) + int(u.f[4].z), ly = sys * int(b0.y) + int(u.f[4].w);
        if (u.i[3].w != 0) {
            int sx = u.i[5].y, sy = u.i[5].z, hires = u.i[5].w;
            int optw = hires != 0 ? 16 : 8, fine = hires != 0 ? ((sx << 1) & 7) : (sx & 7);
            int col = fdiv(lx - sxs * sx + fine, optw);
            int first = (u.i[3].w & 4) != 0 ? 1 : 0;     /* (6.15) the first offset column takes an entry too */
            if (col > 0 || first != 0) {
                int w3 = u.i[4].x, h3 = u.i[4].y, x3 = u.i[4].z, y3 = u.i[4].w, bit = u.i[5].x, nsy = sy, look = -1;
                int obx = imod(((col - 1 + first) * 8 + (x3 & ~7)) >> 3, w3);
                uint hv = texelFetch(ti2, ivec2(obx, imod(y3 >> 3, h3)), 0).r;
                if ((u.i[3].w & 3) == 2) {
                    if (((hv >> bit) & 1u) != 0u) {
                        if (((hv >> 21) & 1u) != 0u)
                            nsy = int(hv & 0x3FFu);
                        else
                            look = int(hv & 0x3F8u);
                    }
                } else {
                    uint vv = texelFetch(ti2, ivec2(obx, imod((y3 + 8) >> 3, h3)), 0).r;
                    if (((hv >> bit) & 1u) != 0u)
                        look = int(hv & 0x3F8u);
                    if (((vv >> bit) & 1u) != 0u)
                        nsy = int(vv & 0x3FFu);
                }
                if (look >= 0)
                    lx += look - ((sx * sxs) & ~7);     /* as tiles.vert: the lookup replaces the scroll's whole characters */
                ly += nsy - sy;
            }
        }
        int mw = u.i[1].x, mh = u.i[1].y, tw = u.i[1].z, th = u.i[1].w, tpp = u.i[2].x;
        if (u.i[2].z != 0) {
            lx = imod(lx, mw * tw);
            ly = imod(ly, mh * th);
        } else if (lx < 0 || ly < 0 || lx >= mw * tw || ly >= mh * th)
            return uvec3(0u);
        uint e = texelFetch(ti1, ivec2(lx / tw, ly / th), 0).r;
        int px = lx % tw, py = ly % th;
        if (((e >> 20) & 1u) != 0u)
            px = tw - 1 - px;
        if (((e >> 21) & 1u) != 0u)
            py = th - 1 - py;
        uint ch = (e & 0xFFFFu) + (px >= 8 ? 1u : 0u) + (py >= 8 ? 16u : 0u);
        uint c = tile_texel(ch, (px & 7) * tpp + tpp / 2, (py & 7) * tpp + tpp / 2, 8 * tpp, u.i[2].y);
        if (c == 0u)
            return uvec3(0u);
        return uvec3(c, (e >> 16) & 7u, (e >> 19) & 1u);
    } else {
        ivec2 t = ivec2(floor(vec2(dot(u.f[4].xyz, vec3(b0, 1.0)), dot(u.f[5].xyz, vec3(b0, 1.0))) + m7_line_round(int(floor(b0.y)))));
        uint p = m7_texel(t, u.i[6].y, 0, u.i[6].z);
        if (kind == 1) {
            if (p == 0u || p == 0x100u)
                return uvec3(0u);
            return uvec3(p, 0u, 0u);
        } else {
            if (p == 0x100u || (p & 0x7Fu) == 0u)
                return uvec3(0u);
            return uvec3(p & 0x7Fu, 0u, p >> 7);
        }
    }
}

vec3 colour(uint c, uint pal, int prow)
{
    int kind = u.i[6].x, bpp = u.i[3].x;
    if (kind == 1)
        return u.i[3].z != 0 ? direct(c, 0u) : palette(c, prow);
    else if (kind == 2)
        return palette(c, prow);
    else if (bpp == 8)
        return u.i[3].z != 0 ? direct(c, pal) : palette(c, prow);
    else if (bpp == 4)
        return palette(pal * 16u + c, prow);
    else
        return palette(uint(u.i[3].y) + pal * 4u + c, prow);
}

void main()
{
    vec2 hh = nshvc_half(v_p);    /* before anything discards */
    int prow = row_palette(v_p);
    ivec2 k;
    vec2 w;
    vec4 acc = vec4(0.0);
    vec2 by = vec2(0.0);          /* what the blocks of each priority cover */
    sharp((v_p - u.f[6].yz) / u.f[6].x, k, w);
    for (int j = 0; j < 2; j++)
        for (int i = 0; i < 2; i++) {
            float wt = share(w, i, j);
            if (wt <= 0.0)
                continue;
            uvec3 t = texel(u.f[6].yz + vec2(k - 1 + ivec2(i, j)) * u.f[6].x);
            if (t.x == 0u)
                continue;
            acc += vec4(colour(t.x, t.y, prow) * wt, wt);
            if (t.z != 0u)
                by.y += wt;
            else
                by.x += wt;
        }
    int n = cover_mask(acc.a);
    /* a pixel is drawn once, whole, at the depth of the priority that covers more of it */
    if (n == 0 || (by.y > by.x) != (v_high != 0))
        discard;
    gl_SampleMask[0] = n;
    o = nshvc_maths(acc.rgb / acc.a, u.f[3].x, v_p, hh);
}
