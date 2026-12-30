/* rr_pick.h: two renderers built into one program (Direct3D 12 and Direct3D 11 on
 * Windows), each under names of its own: a backend defines RR_PICK_AS, its
 * prefix (d3d12, d3d11), and includes this before rr.h, so its rr_open is
 * rr_d3d12_open and so on. rr_pick.c is the renderer rr.h names, and calls
 * through whichever opened. */
#ifndef RR_PICK_H
#define RR_PICK_H

#define RR_PICK_CAT2(a, n) rr_##a##_##n
#define RR_PICK_CAT(a, n) RR_PICK_CAT2(a, n)
#define RR_PICK_NAME(n) RR_PICK_CAT(RR_PICK_AS, n)

#define rr_samples RR_PICK_NAME(samples)
#define rr_samples_at_most RR_PICK_NAME(samples_at_most)
#define rr_depth_own RR_PICK_NAME(depth_own)
#define rr_depth_float RR_PICK_NAME(depth_float)
#define rr_shifts RR_PICK_NAME(shifts)
#define rr_shader_ext RR_PICK_NAME(shader_ext)
#define rr_shader_ext_source RR_PICK_NAME(shader_ext_source)
#define rr_open RR_PICK_NAME(open)
#define rr_close RR_PICK_NAME(close)
#define rr_name RR_PICK_NAME(name)
#define rr_draw RR_PICK_NAME(draw)
#define rr_window RR_PICK_NAME(window)
#define rr_read RR_PICK_NAME(read)

#endif
