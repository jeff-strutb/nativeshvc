/* tube.glsl: what the programs of the display filter share: a slot-mask
 * television, simulated in the order a real one works.
 *
 *   show_lines   the scene as scanlines, turned from voltage to light: a
 *                texel a dot for one of whole dots, which is not enlarged at
 *                all, or the tube's own raster for anything finer
 *   show_peel    marks the dots that show a layer, so that a scene of tiles
 *                can be drawn again for what lies behind them
 *   show_veil    evens out a layer drawn on every other dot over that
 *   show_dots    the set's trap, for whole dots;
 *   show_video   the same for the raster
 *   show_gun     the beam along each line: the light each gun's spot lands,
 *                wider the harder it is driven, how tall that spot is, and
 *                the phosphor's last glow from the picture before
 *   show_glass   light spread inside the faceplate, in steps
 *   show_tube    the lines, the slots and the glass at the window's own pixels
 *
 * All but show_tube work on the signal: their size is the raster's, the
 * dots' or the picture's shape's, never the window's, so the set is the same
 * set in any window. Only the last draws at the window's pixels, and each of
 * its patterns fades out as it nears what those pixels can hold.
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
 * there to read, f[2].z 1 for a supply without fault
 * (RR_STEADY); f[4].x 1 for a scene of whole dots; f[3] the glass pass's own; f[5] this refresh's part of the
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
   voltage, so each also gives a little when the others are driven. A well kept
   set's focus holds at its brightest: past the middle tones the spot hardly
   opens further, so white, too, has a gap between its lines, with four fifths
   of their light. It could not be deeper in a window with no light above its
   white, which has none to give a line back what its gap takes: white and the
   full colours would lose more than the fiftieth or so they do. */
const float SPOT_LEAST = 0.00085;   /* 0.19 of a line of 224 */
const float SPOT_GROWS = 0.00118;
/* current to the power 0.92, near enough, at a third of the cost; and no more, soon after MOST */
const float MOST = 0.50;
vec3 opens(vec3 c)
{
    vec3 q = c * c / (MOST * MOST);
    return c * (1.0305 + -0.0589 * c + 0.03069 / (c + 0.06)) * inversesqrt(sqrt(1.0 + q * q));
}
vec3 spot(vec3 drive)
{
    vec3 current = drive + 0.22 * max(vec3(luminance(drive)) - drive, 0.0);     /* wider for the others, never narrower */
    return vec3(1.02, 0.97, 1.03) * (SPOT_LEAST + SPOT_GROWS * opens(clamp(current, 0.0, 1.2)));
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

const float WIDE = 0.00048;             /* the video amplifiers' band, as a standard deviation along the line */
/* How far two dots beside each other run together (show_gun), a standard deviation along the line for each gun. The brighter the
   brighter of the two, the larger the spot and the further it reaches; it grows gently, and by nothing else, so that no edge
   looks unlike the one beside it. The light of the two is only moved, evenly, across their boundary. */
vec3 melts(vec3 a, vec3 b)
{
    vec3 most = max(a, b);
    return 0.0010 + 0.0006 * most / (most + 0.10);
}

/* The tube's high voltage. Its supply is regulated, but not at once: a picture suddenly brighter draws more current than it is
   ready for, and until it has made up for that the beam is slower: it bends further, so the raster grows, and it focuses worse,
   so the spot does. Suddenly darker, the other way. show_glass keeps how far the supply is out, in parts of a white screen's
   whole load, in the alpha of its first texel, and the load itself in the next one's. What a set that was well kept leaves of
   a small change is nothing. */
const float RECOVERS = 0.16;            /* seconds */
const float RASTER_GROWS = 0.009;      /* of its size, at a white screen's load from nothing */
const float SPOT_SWELLS = 0.5;         /* of its width */
float supply_out(float kept) { return kept * smoothstep(0.02, 0.12, abs(kept)); }

/* A gun driven hard has more electrons in its beam than the lens can bring to one spot: some land close round it, in a flare that
   grows with the current. So a highlight blooms and a middle tone hardly does. The share of a dot's light that does, by the
   most any of its guns is driven to: its hue goes with it. */
const float FLARE = 0.09;
float flares(vec3 e) { float c = clamp(max(e.r, max(e.g, e.b)), 0.0, 1.0); return FLARE * 1.35 * c / (c + 0.35); }

/* What of a point's light the glass puts elsewhere (show_glass) */
const vec3 NEAR = vec3(0.028, 0.0264, 0.0296), FAR = vec3(0.012, 0.0111, 0.0129);     /* no more, or the black in and round small writing turns grey */
vec3 stays(vec3 e) { return e * (1.0 - NEAR - FAR - flares(e)); }      /* and what is left where the beam put it (show_gun) */

/* The trap (show_video, show_dots, show_veil): how far along the line it looks, a standard deviation: longer is narrower.
   A picture stretched wider is the same signal: it is as much wider on the screen. */
const float RINGS = 0.016;
const float DOT = 0.00521;              /* the widest dot a set is sent, a 256-dot line's at 4:3 */
/* What the trap may take of dots that alternate. A trap by itself takes every other dot wherever it is, and small writing with
   its strokes that close is run together. A good set has a comb as well, which holds each line against those beside it: what
   changes places from line to line, as a dither's dots do, is taken, however small it is; what stands in columns stays.
   opposed: how much of the wave of every other dot has turned over on a line one or two away, of this line's own. Of two rows
   of small letters it can be half.
   tall: how many lines the column goes on for. A set with a comb shows a waterfall or lamplight drawn in columns as columns;
   here those run together, as they were meant to, being taller than a letter's strokes. */
float combed(float opposed, float tall) { return max(smoothstep(0.55, 0.85, opposed), smoothstep(8.0, 16.0, tall)); }
const int TALLEST_LOOKED = 15;
float trap_stretch() { return clamp(u.f[7].z / (u.f[7].w * u.f[1].x * DOT), 1.0, 1.5); }
