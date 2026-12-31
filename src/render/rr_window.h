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

/* the light targets that are the picture's size in the window are given it, before anything else is done with the frame */
static inline void rr_lights_fit(rr_frame *f, float aspect, int ow, int oh)
{
    size_t p;
    int x, y, w, h;
    rr_view(aspect, ow, oh, &x, &y, &w, &h);
    for (p = 0; p < f->npasses; p++)
        if (f->passes[p].target == RR_TARGET_LIGHT && !f->passes[p].width) {
            const uint32_t parts = f->passes[p].height ? f->passes[p].height : 1;
            f->passes[p].width = (uint32_t)w;
            f->passes[p].height = f->passes[p].rows ? f->passes[p].rows : ((uint32_t)h + parts - 1) / parts;
        }
}

/* the size of a picture that goes into no window, and its shape: a frame's that is tried, else RR_SIZE's, else its own units, filled */
static inline void rr_unshown(const rr_frame *f, int *w, int *h, float *aspect)
{
    const char *e = getenv("RR_SIZE");
    *w = f->try_w ? f->try_w : f->width;
    *h = f->try_w ? f->try_h : f->height;
    if (f->try_w)
        return;
    if (e)
        sscanf(e, "%dx%d", w, h);
    else
        *aspect = 0;
}

/* whether a pass is left out for when it is run (rr_pass.when). read: the frame is run again for a game to read the picture of a window */
static inline int rr_not_now(const rr_pass *p, int read) { return p->when == (read ? RR_SHOWN : RR_READ); }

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

/* a draw's rectangle, whole pixels of its target, kept to the part of it the draw is for (rr_cmd.only); 0 when nothing is left */
static inline int rr_only(const rr_cmd *c, int *x0, int *y0, int *x1, int *y1)
{
    if (c->only[2]) {
        if (*x0 < c->only[0]) *x0 = c->only[0];
        if (*y0 < c->only[1]) *y0 = c->only[1];
        if (*x1 > c->only[2]) *x1 = c->only[2];
        if (*y1 > c->only[3]) *y1 = c->only[3];
    }
    return *x0 < *x1 && *y0 < *y1;
}

/* What the window can show of a picture shader's picture this frame. wide: the display takes light above its white, so the
   window is made of floats (its colour space `code`'s, below) while the shader is on it; any other picture's window, and one a
   game reads, is as it ever was. code, how its last program writes a colour: 0 as a voltage, 1 as scRGB with white at `white`, 2 a
   test's (RR_HDR=N with no window: a display that shows N times its white, dimmed N times to be read). curve: how that display turns
   a voltage to light, 1 sRGB's own curve, 0 a power of 2.2 */
typedef struct {
    int wide, code;
    float headroom, white;
    int curve;
} rr_glow;

static inline rr_glow rr_glow_of(const rr_frame *f, int windowed, int code)
{
    rr_glow g = { 0, 0, 1.0f, 1.0f, 0 };
    const rr_pass *last = f->npasses ? &f->passes[f->npasses - 1] : NULL;
    const char *e = getenv("RR_HDR");
    float forced = e ? (float)atof(e) : 0.0f;
    host_light l;
    if (!last || last->target != RR_TARGET_WINDOW || !last->count || !rr_picture_shader_last(f->cmds[last->first].program))
        return g;
    if (!windowed) {
        if (forced > 1.0f) {
            g.code = 2;
            g.headroom = forced;
            g.white = powf(1.0f / forced, 1.0f / 2.2f);
        }
        return g;
    }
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

/* where the picture is in the window, for the picture shaders' programs, which read the finished picture and draw over the
   whole window: f[7] the view (rr_view, the picture's orientation), i[6] the window's width and height the same way up and
   the orientation code its pixels are drawn with (rr.h f[0].w). The last, and what works out the light it shows, also
   get what the window can show: f[6]. The tube's light is kept as a share of the brightest of that, which can be another by the time
   it is shown (rr_tube_held, by rr_pass.keep): RR_CATHODE_TUBE is given its set in f[3].y, and RR_CATHODE_SCAN its two pictures' in
   f[3].y and .z, in place of which it gets what theirs was. Only a set that is neither shown nor waiting to be is ever written */
static float rr_tube_held[RR_KEEPS];

static inline void rr_place(rr_uniform *u, const rr_cmd *c, float aspect, int ow, int oh, int code, rr_glow g)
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
    if (!rr_picture_shader_program(c->program))
        return;
    rr_view(aspect, ow, oh, &x, &y, &w, &h);
    u->f[7][0] = (float)x;
    u->f[7][1] = (float)y;
    u->f[7][2] = (float)w;
    u->f[7][3] = (float)h;
    u->i[6][0] = ow;
    u->i[6][1] = oh;
    u->i[6][2] = u->i[6][3] = code;
    if (rr_picture_shader_lit(c->program)) {
        u->f[6][0] = g.headroom;
        u->f[6][1] = g.white;
        u->f[6][2] = (float)g.code;
        u->f[6][3] = (float)g.curve;
    }
    if (c->program == RR_CATHODE_TUBE)
        rr_tube_held[(int)u->f[3][1]] = g.headroom;
    if (c->program == RR_CATHODE_SCAN)
        for (k = 1; k < 3; k++)
            u->f[3][k] = rr_tube_held[(int)u->f[3][k]];
}

#endif
