/* rr_window.h: where a frame's units sit in a target, for the backends and
 * the engine's input alike. */
#ifndef RR_WINDOW_H
#define RR_WINDOW_H

#include "host.h"
#include "rr.h"

#include <math.h>
#include <stdlib.h>

/* where units shown at `aspect` (width over height; 0 or less: fill) sit in
   a target of w x h: centred, as large as fits, keeping their shape */
static inline void rr_view(float aspect, int w, int h, int *vx, int *vy, int *vw, int *vh)
{
    int a = w, b = h;
    if (aspect > 0.0f) {
        b = (int)((float)w / aspect + 0.5f);
        if (b > h) {
            b = h;
            a = (int)((float)h * aspect + 0.5f);
        }
    }
    *vw = a < 1 ? 1 : a;
    *vh = b < 1 ? 1 : b;
    *vx = (w - *vw) / 2;
    *vy = (h - *vh) / 2;
}

/* a rectangle in units of a uw x uh space shown in view (vx, vy, vw, vh), as
   whole target pixels: each edge at the pixel whose centre it passes */
static inline void rr_scissor(const float r[4], int uw, int uh, int vx, int vy, int vw, int vh, int *x0, int *y0, int *x1, int *y1)
{
    *x0 = vx + (int)floorf(r[0] * (float)vw / (float)uw + 0.5f);
    *y0 = vy + (int)floorf(r[1] * (float)vh / (float)uh + 0.5f);
    *x1 = vx + (int)floorf(r[2] * (float)vw / (float)uw + 0.5f);
    *y1 = vy + (int)floorf(r[3] * (float)vh / (float)uh + 0.5f);
    if (*x0 < vx) *x0 = vx;
    if (*y0 < vy) *y0 = vy;
    if (*x1 > vx + vw) *x1 = vx + vw;
    if (*y1 > vy + vh) *y1 = vy + vh;
    if (*x1 < *x0) *x1 = *x0;
    if (*y1 < *y0) *y1 = *y0;
}

/* What the window can show of the display filter's picture this frame. wide: the display takes light above its white, so the
   window is made of floats (its colour space `code`'s, below) while the filter is on it; any other picture's window, and one a
   game reads, is as it ever was. code, how show_tube writes a colour: 0 as a voltage, 1 as scRGB with white at `white`, 2 a
   test's (RR_HDR=N with no window: a display that shows N times its white, dimmed N times to be read). scans: the beam may
   cross the screen in steps (compose.c tube_picture), which a picture a game reads never shows. curve: how that display turns
   a voltage to light, 1 sRGB's own curve, 0 a power of 2.2 */
typedef struct {
    int wide, code;
    float headroom, white;
    int scans, curve;
} rr_glow;

static inline rr_glow rr_glow_of(const rr_frame *f, int windowed, int code)
{
    rr_glow g = { 0, 0, 1.0f, 1.0f, 0, 0 };
    const rr_pass *last = f->npasses ? &f->passes[f->npasses - 1] : NULL;
    const char *e = getenv("RR_HDR");
    float forced = e ? (float)atof(e) : 0.0f;
    host_light l;
    if (!last || last->target != RR_TARGET_WINDOW || !last->count || f->cmds[last->first].program != RR_TUBE_SCREEN)
        return g;
    if (!windowed) {
        if (forced > 1.0f) {
            g.code = 2;
            g.headroom = forced;
        }
        g.scans = getenv("RR_SCAN") != NULL;
        return g;
    }
    g.scans = 1;
#ifdef __APPLE__
    g.curve = 1;                    /* the layer is sRGB, and the system shows it as that on any screen */
#endif
    host_display_light(&l);
    if (l.hdr) {
        g.wide = 1;
        g.code = code;
        g.headroom = l.headroom > 1.0f ? l.headroom : 1.0f;
        g.white = l.white;
        g.curve = 1;
    }
    return g;
}

/* where the picture is in the window, for the display filter's programs, which read the finished picture and draw over the
   whole window: f[7] the view (rr_view, the picture's orientation), i[6] the window's width and height the same way up and
   the orientation code its pixels are drawn with (rr.h f[0].w). The last also gets what the window can show: f[6] */
static inline void rr_tube(rr_uniform *u, const rr_cmd *c, float aspect, int ow, int oh, int code, rr_glow g)
{
    int x, y, w, h, k;
    if (c->space == RR_SPACE_RASTER) {
        rr_view(aspect, ow, oh, &x, &y, &w, &h);
        for (k = 0; k < 3; k++) {
            float *at = &u->f[4 + k / 2][k % 2 * 2];
            at[0] = (at[0] - (float)x) * u->f[0][0] / (float)w;
            at[1] = (at[1] - (float)y) * u->f[0][1] / (float)h;
        }
        return;
    }
    if (c->program < RR_TUBE_LINES || c->program > RR_TUBE_SCREEN)
        return;
    rr_view(aspect, ow, oh, &x, &y, &w, &h);
    u->f[7][0] = (float)x;
    u->f[7][1] = (float)y;
    u->f[7][2] = (float)w;
    u->f[7][3] = (float)h;
    u->i[6][0] = ow;
    u->i[6][1] = oh;
    u->i[6][2] = u->i[6][3] = code;
    if (c->program == RR_TUBE_SCREEN) {
        u->f[6][0] = g.headroom;
        u->f[6][1] = g.white;
        u->f[6][2] = (float)g.code;
        u->f[6][3] = (float)g.curve;
        if (!g.scans)
            u->f[5][2] = 0.0f;
    }
}

#endif
