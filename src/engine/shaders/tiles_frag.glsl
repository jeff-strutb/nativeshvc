/* tiles_frag: a tile layer's pixel: the 2 x 2 texels around the nearest texel edge, each from its own tile, mixed by how much of
   the pixel each covers; none from past the stretch of tiles drawn (tiles.vert). A texel 0 is see-through; SOLID: there is none,
   so nothing rejects a pixel (no discard, no sample mask), and the GPU can skip what a solid tile hides */
#include "common.glsl"
layout(location = 0) in vec2 v_p;
layout(location = 1) flat in ivec4 v_run;
layout(location = 0) out vec4 o;
#include "tiles_colour.glsl"

/* the layer's char column that column c of the screen shows (x), and how far down its rows are moved (y): c and 0
   but with offset-per-tile */
ivec2 moved(int c)
{
    int cc = c, down = 0;
    if (u.i[3].w != 0) {
        /* this char's column of the screen takes its scroll from BG3's map */
        int sx = u.i[5].y, sy = u.i[5].z, hires = u.i[5].w;
        int optw = hires != 0 ? 16 : 8, fine = hires != 0 ? ((sx << 1) & 7) : (sx & 7);
        float hx = float(c * 8 + 4) - u.f[4].x * float(sx);
        int col = int(floor((hx + float(fine)) / float(optw)));
        int first = (u.i[3].w & 4) != 0 ? 1 : 0;
        if (col > 0 || first != 0) {
            int w3 = u.i[4].x, h3 = u.i[4].y, x3 = u.i[4].z, y3 = u.i[4].w, bit = u.i[5].x, nsy = sy, look = -1;
            int bx = imod(((col - 1 + first) * 8 + (x3 & ~7)) >> 3, w3);
            uint hv = texelFetch(ti2, ivec2(bx, imod(y3 >> 3, h3)), 0).r;
            if ((u.i[3].w & 3) == 2) {
                if (((hv >> bit) & 1u) != 0u) {
                    if (((hv >> 21) & 1u) != 0u)
                        nsy = int(hv & 0x3FFu);
                    else
                        look = int(hv & 0x3F8u);
                }
            } else {
                uint vv = texelFetch(ti2, ivec2(bx, imod((y3 + 8) >> 3, h3)), 0).r;
                if (((hv >> bit) & 1u) != 0u)
                    look = int(hv & 0x3F8u);
                if (((vv >> bit) & 1u) != 0u)
                    nsy = int(vv & 0x3FFu);
            }
            /* the looked-up offset replaces the scroll's whole characters, as the console takes it
               (fetchNameTable: hoffset = pixel + (lookup & ~7) + (scroll & 7)): the lookup in the layer's
               own pixels (a hires layer's, not doubled), the scroll doubled where the layer is hires,
               so a character's shift is their difference in eights of a pixel; the scroll's fine part stays */
            if (look >= 0)
                cc = c + (look - ((sx * int(u.f[4].x)) & ~7)) / 8;
            down = nsy - sy;
        }
    }
    return ivec2(cc, down);
}

/* the texel (tx, ty) of char column cc, ty in the layer's texels and tx in the char's: its index, 0 none; and its map entry.
   alone: it is the pixel's only one, and is not read where its tile has the other draw's priority */
uint texel(int cc, int tx, int ty, bool alone, out uint e)
{
    int s = 8 * u.i[2].x, row = fdiv(ty, s), py = ty - row * s;
    int mw = u.i[1].x, mh = u.i[1].y, tw = u.i[1].z >> 3, th = u.i[1].w >> 3;       /* a tile in chars */
    int mx = fdiv(cc, tw), my = fdiv(row, th), subx = cc - mx * tw, suby = row - my * th;
    e = 0u;
    if (u.i[2].z != 0) {
        mx = imod(mx, mw);
        my = imod(my, mh);
    } else if (mx < 0 || my < 0 || mx >= mw || my >= mh) {
        return 0u;
    }
    e = texelFetch(ti1, ivec2(mx, my), 0).r;
    if (alone && u.i[6].x != 0 && int((e >> 19) & 1u) != u.i[6].w)
        return 0u;
    if (((e >> 20) & 1u) != 0u) {
        subx = tw - 1 - subx;
        tx = s - 1 - tx;
    }
    if (((e >> 21) & 1u) != 0u) {
        suby = th - 1 - suby;
        py = s - 1 - py;
    }
    int ti = int(e & 0xFFFFu) + subx + 16 * suby, tc = u.i[2].y, down = fdiv(ti, tc);
    if (ti >= u.i[6].z)
        return 0u;
    return texelFetch(ti0, ivec2((ti - down * tc) * s + tx, down * s + py), 0).r;
}

void main()
{
    vec2 hh = nshvc_half(v_p);    /* before anything discards */
    int s = 8 * u.i[2].x, prow = -1;
    float tpp = float(u.i[2].x);
    vec2 span = fwidth(v_p) * u.f[4].xy * tpp;
    vec2 at = (v_p * u.f[4].xy + u.f[4].zw) * tpp;
    vec3 rgb = vec3(0.0);
#ifndef SOLID
    int n = 0;
#endif
    bool handled = false;
    if (u.i[3].w == 0) {
        /* one texel carries the whole pixel: every pixel of a raster of single texels (common.glsl sharp), and most at a window's size */
        vec2 b = floor(at + 0.5), d = max(span, vec2(1.0 / 256.0)), g = clamp((at - b) / d + 0.5, 0.0, 1.0);
        bool point = u.i[7].y > 0;
        if (point || ((g.x == 0.0 || g.x == 1.0) && (g.y == 0.0 || g.y == 1.0))) {
            handled = true;
            ivec2 q = point ? ivec2(floor(at + 0.0004)) : ivec2(b) - 1 + ivec2(g);
            q = clamp(q, v_run.xy, v_run.zw);
            int c = fdiv(q.x, s);
            uint e, t = texel(c, q.x - c * s, q.y, true, e);
#ifdef SOLID
            rgb = colour(t, (e >> 16) & 7u, row_palette(v_p));
#else
            if (t != 0u) {
                n = cover_mask(1.0);
                rgb = colour(t, (e >> 16) & 7u, row_palette(v_p));
            }
#endif
        }
    }
    if (!handled) {
        vec4 acc = vec4(0.0);
        vec2 by = vec2(0.0);          /* what the texels of each priority cover */
        ivec2 k;
        vec2 w;
        for (int i = 0; i < 2; i++) {
            /* a column's texels, then that column's rows: offset-per-tile moves each column's on its own */
            if (u.i[7].y > 0) {
                k.x = int(floor(at.x + 0.0004));
                w.x = 1.0;
            } else {
                float b = floor(at.x + 0.5);
                w.x = clamp((at.x - b) / max(span.x, 1.0 / 256.0) + 0.5, 0.0, 1.0);
                k.x = int(b);
            }
            if ((i == 0 ? 1.0 - w.x : w.x) <= 0.0)
                continue;
            int tx = clamp(k.x - 1 + i, v_run.x, v_run.z), c = fdiv(tx, s);
            ivec2 m = moved(c);
            float ay = at.y + float(m.y) * tpp;
            if (u.i[7].y > 0) {
                k.y = int(floor(ay + 0.0004));
                w.y = 1.0;
            } else {
                float b = floor(ay + 0.5);
                w.y = clamp((ay - b) / max(span.y, 1.0 / 256.0) + 0.5, 0.0, 1.0);
                k.y = int(b);
            }
            for (int j = 0; j < 2; j++) {
                float wt = share(w, i, j);
                uint e, t;
                if (wt <= 0.0)
                    continue;
                t = texel(m.x, tx - c * s, clamp(k.y - 1 + j, v_run.y, v_run.w), wt >= 1.0, e);
                if (t == 0u)
                    continue;
                if (prow < 0)
                    prow = row_palette(v_p);
                acc += vec4(colour(t, (e >> 16) & 7u, prow) * wt, wt);
                if (((e >> 19) & 1u) != 0u)
                    by.y += wt;
                else
                    by.x += wt;
            }
        }
#ifdef SOLID
        rgb = acc.rgb / acc.a;
#else
        /* the whole rectangle: a pixel is drawn once, whole, at the depth of the priority that covers more of it */
        if (u.i[6].x == 0 || (by.y > by.x) == (u.i[6].w != 0))
            n = cover_mask(acc.a);
        if (n != 0)
            rgb = acc.rgb / acc.a;
#endif
    }
#ifndef SOLID
    if (n == 0)
        discard;
    gl_SampleMask[0] = n;
#endif
    o = nshvc_maths(rgb, u.f[3].x, v_p, hh);
}
