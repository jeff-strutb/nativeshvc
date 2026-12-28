/* tube.glsl: what the programs of the display filter share: a slot-mask
 * television, simulated in the order a real one works.
 *
 *   show_lines   the scene, drawn on the tube's own raster and never the
 *                window's, as the console would send it: one
 *                voltage a scanline, continuous along the line
 *   show_video   the set's video amplifiers: the bandwidth of brightness and
 *                of colour, then each gun's transfer from voltage to light
 *   show_gun     each gun's spot, wider the harder it is driven, and the
 *                phosphor's last glow from the picture before
 *   show_glass   light spread inside the faceplate, one axis at a time
 *   show_tube    the lines, the slots and the glass at the window's own pixels
 *
 * The first four work on the signal: their size is the raster's, never the
 * window's, so the set is the same set in any window. Only the last knows the
 * window's pixels, and each of its patterns fades out as it nears what those
 * pixels can hold.
 *
 * Lengths are in picture heights unless they say otherwise. The physical laws
 * are the documented ones (a Gaussian spot that grows with current, first and
 * second order phosphor decay, light trapped in the faceplate by total
 * internal reflection). Where a set's video would dull a colour the picture's
 * own is kept instead (show_video). The coefficients are estimates for a
 * large, well kept consumer set: none was measured from one.
 *
 * Uniforms: f[1].xy the picture's units, f[1].z its scanlines; f[2].x
 * seconds since the picture before, f[2].y 1 when that one's phosphor is
 * there to read; f[3] the glass pass's own; f[5] this refresh's part of the
 * beam's crossing and f[6] what the window can show, on show_tube alone, and
 * f[7] and i[6] the picture's place (rr_window.h rr_tube). */
layout(std140, binding = 0) uniform D { vec4 f[8]; ivec4 i[8]; } u;
layout(location = 0) out vec4 result;

const float PI = 3.14159265;
const float VIDEO_GAMMA = 2.2;      /* the guns' and the window's alike: a flat colour comes out as it went in */
const vec3 LUMA = vec3(0.299, 0.587, 0.114);

float luminance(vec3 c) { return dot(c, LUMA); }
vec3 to_light(vec3 v) { return pow(max(v, 0.0), vec3(VIDEO_GAMMA)); }
vec3 to_voltage(vec3 l) { return pow(max(l, 0.0), vec3(1.0 / VIDEO_GAMMA)); }

/* a pixel of a window-sized target as a point of the window, upright, and
   back: code is rr.h's f[0].w (mirrored left to right first, then turned) */
void axes(int code, out vec2 x, out vec2 y)
{
    int turn = (code >> 1) & 3;
    x = turn == 0 ? vec2(1.0, 0.0) : turn == 1 ? vec2(0.0, 1.0) : turn == 2 ? vec2(-1.0, 0.0) : vec2(0.0, -1.0);
    y = vec2(-x.y, x.x);
    if ((code & 8) != 0)
        x = -x;
}
vec2 upright(vec2 at, int code)
{
    vec2 x, y, size = vec2(u.i[6].xy);
    axes(code, x, y);
    vec2 from = at - 0.5 * ((code & 2) != 0 ? size.yx : size);
    return vec2(dot(from, x), dot(from, y)) + 0.5 * size;
}
vec2 as_drawn(vec2 at, int code)
{
    vec2 x, y, size = vec2(u.i[6].xy);
    axes(code, x, y);
    vec2 from = at - 0.5 * size;
    return from.x * x + from.y * y + 0.5 * ((code & 2) != 0 ? size.yx : size);
}

/* a spot's standard deviation for each gun driven to `drive` (0 to 1). Space
   charge widens it with current; the three share one supply and one focus
   voltage, so each also gives a little when the others are driven. It opens
   slowly, so the gap between two lines is dark up to the middle greys and
   closes toward white, where a window with no light above its white has none
   to give a narrow line back what its gap takes. */
const float SPOT_LEAST = 0.00085;   /* 0.19 of a line of 224 */
const float SPOT_GROWS = 0.00118;
const float SPOT_OPENS = 0.92;
vec3 spot(vec3 drive)
{
    vec3 current = drive + 0.22 * max(vec3(luminance(drive)) - drive, 0.0);     /* wider for the others, never narrower */
    return vec3(1.02, 0.97, 1.03) * (SPOT_LEAST + SPOT_GROWS * pow(clamp(current, 0.0, 1.2), vec3(SPOT_OPENS)));
}

/* The phosphor. Its glow, n, falls as dn/dt = -n/t - k n n: europium's
   red by the first term alone, the sulphide green and blue also by the second,
   so they lose a highlight fast and its last glow slowly. This is the exact
   answer after any time, so the refresh rate does not matter. */
const vec3 HOLDS = vec3(0.0042, 0.0044, 0.0039);    /* t, seconds */
const vec3 PAIRS = vec3(0.0, 2.0, 2.0);             /* k t */
vec3 left_after(vec3 n, float seconds)
{
    vec3 r = exp(-seconds / HOLDS);
    return n * r / (1.0 + n * PAIRS * (1.0 - r));
}
