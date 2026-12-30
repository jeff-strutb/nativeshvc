/*
 * rr_pick.c: the renderer on Windows with Direct3D 12 and Direct3D 11 both built
 * in (rr_pick.h). rr_open opens Direct3D 12, and where it cannot (no Direct3D 12
 * on this system, no device of feature level 11_0 for it, or one that does not
 * run shader model 6.0, which the programs are in) Direct3D 11; every
 * other call goes to the one that opened. NSHVC_D3D=11 opens Direct3D 11 alone,
 * NSHVC_D3D=12 Direct3D 12 alone (to try either on a computer that has both).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rr.h"

#define RR_PICK_DECLARE(p) \
    int rr_##p##_samples(void); \
    int rr_##p##_samples_at_most(int n); \
    int rr_##p##_depth_own(void); \
    int rr_##p##_depth_float(void); \
    int rr_##p##_shifts(void); \
    const char *rr_##p##_shader_ext(void); \
    const char *rr_##p##_shader_ext_source(void); \
    int rr_##p##_open(void); \
    void rr_##p##_close(void); \
    const char *rr_##p##_name(void); \
    int rr_##p##_draw(rr_frame *f); \
    void rr_##p##_window(void); \
    int rr_##p##_read(uint32_t *argb, int *w, int *h);
RR_PICK_DECLARE(d3d12)
RR_PICK_DECLARE(d3d11)

typedef struct {
    int (*samples)(void);
    int (*samples_at_most)(int n);
    int (*depth_own)(void);
    int (*depth_float)(void);
    int (*shifts)(void);
    const char *(*shader_ext)(void);
    const char *(*shader_ext_source)(void);
    int (*open)(void);
    void (*close)(void);
    const char *(*name)(void);
    int (*draw)(rr_frame *f);
    void (*window)(void);
    int (*read)(uint32_t *argb, int *w, int *h);
} Backend;

#define RR_PICK_TABLE(p) { rr_##p##_samples, rr_##p##_samples_at_most, rr_##p##_depth_own, rr_##p##_depth_float, rr_##p##_shifts, rr_##p##_shader_ext, rr_##p##_shader_ext_source, \
                           rr_##p##_open, rr_##p##_close, rr_##p##_name, rr_##p##_draw, rr_##p##_window, rr_##p##_read }
static const Backend d3d12 = RR_PICK_TABLE(d3d12);
static const Backend d3d11 = RR_PICK_TABLE(d3d11);
/* the one that opened; before rr_open, and after one that could not, Direct3D 12 (whose calls then answer as unopened) */
static const Backend *on = &d3d12;

int rr_open(void)
{
    const char *e = getenv("NSHVC_D3D");
    int want = e && *e ? atoi(e) : 0;
    if (want != 11) {
        on = &d3d12;
        if (on->open())
            return 1;
        if (want == 12)
            return 0;
        fprintf(stderr, "rr: Direct3D 12 could not start here: Direct3D 11\n");
    }
    on = &d3d11;
    if (on->open())
        return 1;
    on = &d3d12;
    return 0;
}

int rr_samples(void) { return on->samples(); }
int rr_samples_at_most(int n) { return on->samples_at_most(n); }
int rr_depth_own(void) { return on->depth_own(); }
int rr_depth_float(void) { return on->depth_float(); }
int rr_shifts(void) { return on->shifts(); }
const char *rr_shader_ext(void) { return on->shader_ext(); }
const char *rr_shader_ext_source(void) { return on->shader_ext_source(); }
void rr_close(void) { on->close(); }
const char *rr_name(void) { return on->name(); }
int rr_draw(rr_frame *f) { return on->draw(f); }
void rr_window(void) { on->window(); }
int rr_read(uint32_t *argb, int *w, int *h) { return on->read(argb, w, h); }
