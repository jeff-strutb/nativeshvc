#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D picture;
layout(binding = 3) uniform sampler2D phosphor;     /* filtered: along the line only, read at a line's middle */
layout(binding = 4) uniform sampler2D glass;        /* filtered */
layout(binding = 11) uniform sampler2D phosphor_was;    /* the picture the beam drew before this one: not filtered, so blended here */
layout(binding = 12) uniform sampler2D glass_was;

/* how much of a pattern of `freq` cycles a pixel these pixels can show: all of it to about four pixels a
   cycle, none by two and a half, so it is gone before it could beat with them */
float shows(float freq) { return 1.0 - smoothstep(0.24, 0.42, freq); }

/* The slot mask, as the Fourier series of its lattice: a triad of red, green
   and blue slots, each next triad half a slot lower. Every term is a wave with
   no mean, so the light is moved and never lost; each is left out on its own
   once the pixels cannot hold it. A slot's lit part widens and lengthens as
   it is driven, but never closes on the next: the matrix between them is there at
   full white too, which gives up a hundredth or two of its light for it. On a display
   that can go brighter than that (`above`, of its white) the slots stay
   narrower and their contrast is greater: the light and the colour are the
   same, in brighter phosphor with darker matrix between. */
const float TRIADS = 430.0;         /* to a picture height: 0.95 mm on a 27 inch set, 1.1 on a 32 */
const float SLOTS = 2.5;            /* to a scanline of 224: a slot is about as tall as a triad is wide */
const float WIDEST = 0.76, TALLEST = 0.90;     /* the most of a slot that is lit: the matrix round it is there at any brightness */
const float DEPTH = 0.21;           /* how much of the bare mask's contrast is left at a viewer's distance */
const float GLOW_SHOWS = 2.0;       /* how much more of it, of DEPTH, is seen in the light the glass spreads */
vec3 slots(vec2 at, vec3 lit, float height, float row, float above)
{
    float fx = TRIADS / height, fy = SLOTS / row;
    vec3 drive = clamp(lit / (0.9 * min(above, 2.2)), 0.0, 1.0);
    vec3 wide = min(mix(vec3(0.30), vec3(1.0), pow(drive, vec3(0.8))), WIDEST), tall = min(mix(vec3(0.70), vec3(1.0), drive), TALLEST);
    /* every wave here is a multiple of one of three angles, so three sines and cosines give them all: half the triads' (the
       guns' a sixth of a turn apart), and half of each lit part's width and its height, whose sinc(n w) = sin(n PI w) / (n PI w) */
    float turn = PI * at.x * fx, cy = cos(2.0 * PI * at.y * fy);
    vec3 half_ = cos(turn) * vec3(0.5, 1.0, 0.5) + sin(turn) * vec3(-0.8660254, 0.0, 0.8660254);     /* cos(x / 2) */
    vec3 whole = 2.0 * half_ * half_ - 1.0;
    vec3 s = sin(0.5 * PI * wide), c = cos(0.5 * PI * wide), ts = sin(PI * tall), tc = cos(PI * tall);
    vec3 s2 = 2.0 * s * c, over_w = 1.0 / (PI * wide), over_t = 1.0 / (PI * tall);
    vec3 bars = 2.0 * shows(fx) * s2 * over_w * whole
              + 2.0 * shows(2.0 * fx) * s2 * (1.0 - 2.0 * s * s) * over_w * (2.0 * whole * whole - 1.0);
    vec3 ends = 4.0 * ts * over_t * cy * (shows(length(vec2(0.5 * fx, fy))) * 2.0 * s * over_w * half_
                                        + shows(length(vec2(1.5 * fx, fy))) * s * (3.0 - 4.0 * s * s) * over_w / 1.5 * half_ * (4.0 * half_ * half_ - 3.0));
    vec3 bridges = 2.0 * shows(2.0 * fy) * ts * tc * over_t * (2.0 * cy * cy - 1.0);
    return (DEPTH + 0.07 * min(above - 1.0, 2.0)) * (bars + ends + bridges);
}

/* row n of what the beam left (gun.frag), at `along` it: a line's light in its even row, that light times the spot's height in the
   odd one after it */
vec3 beam_at(bool was, float along, int n)
{
    vec2 size = vec2(textureSize(phosphor, 0));
    if (!was)
        return textureLod(phosphor, vec2(along, (float(n) + 0.5) / size.y), 0.0).rgb;
    float x = along * size.x - 0.5, left = floor(x);
    int last = int(size.x) - 1;
    return mix(texelFetch(phosphor_was, ivec2(clamp(int(left), 0, last), n), 0).rgb,
               texelFetch(phosphor_was, ivec2(clamp(int(left) + 1, 0, last), n), 0).rgb, x - left);
}

/* the glass between its texels, smooth: a cubic B-spline, in four filtered reads where it can be */
vec3 through_glass(bool was, vec2 uv)
{
    if (was) {
        vec2 at = uv * vec2(textureSize(glass_was, 0)) - 0.5, i = floor(at), f = at - i;
        ivec2 last = textureSize(glass_was, 0) - 1;
        vec4 x = vec4((1.0 - f.x) * (1.0 - f.x) * (1.0 - f.x) / 6.0, 2.0 / 3.0 - 0.5 * f.x * f.x * (2.0 - f.x), 0.0, f.x * f.x * f.x / 6.0);
        vec4 y = vec4((1.0 - f.y) * (1.0 - f.y) * (1.0 - f.y) / 6.0, 2.0 / 3.0 - 0.5 * f.y * f.y * (2.0 - f.y), 0.0, f.y * f.y * f.y / 6.0);
        x.z = 1.0 - x.x - x.y - x.w;
        y.z = 1.0 - y.x - y.y - y.w;
        vec3 sum = vec3(0.0);
        for (int k = 0; k < 4; k++)
            for (int j = 0; j < 4; j++)
                sum += x[j] * y[k] * texelFetch(glass_was, clamp(ivec2(i) + ivec2(j - 1, k - 1), ivec2(0), last), 0).rgb;
        return sum;
    }
    vec2 size = vec2(textureSize(glass, 0)), at = uv * size - 0.5, i = floor(at), f = at - i;
    vec2 w0 = (1.0 - f) * (1.0 - f) * (1.0 - f) / 6.0, w1 = 2.0 / 3.0 - 0.5 * f * f * (2.0 - f);
    vec2 w3 = f * f * f / 6.0, w2 = 1.0 - w0 - w1 - w3;
    vec2 a = w0 + w1, b = w2 + w3, low = 0.5 / size;
    vec2 p = clamp((i - 0.5 + w1 / a) / size, low, 1.0 - low), q = clamp((i + 1.5 + w3 / b) / size, low, 1.0 - low);
    return a.y * (a.x * textureLod(glass, p, 0.0).rgb + b.x * textureLod(glass, vec2(q.x, p.y), 0.0).rgb)
         + b.y * (a.x * textureLod(glass, vec2(p.x, q.y), 0.0).rgb + b.x * textureLod(glass, q, 0.0).rgb);
}

/* A voltage as the window takes it. f[6].z 0: as it is, on past 1 for light
   above white; 1: as light, sRGB's own curve undone and 1 made f[6].y (scRGB,
   where Windows puts everything else's white); 2: a test's, dimmed until the
   brightest light there can be fits a window that has none above white. */
vec3 as_window(vec3 v)
{
    if (u.f[6].z > 1.5)
        return v * pow(1.0 / u.f[6].x, 1.0 / VIDEO_GAMMA);
    if (u.f[6].z > 0.5)
        return u.f[6].y * mix(pow((v + 0.055) / 1.055, vec3(2.4)), v / 12.92, lessThanEqual(v, vec3(0.04045)));
    return v;
}

/* A line's light at d lines from its middle, for each of e, the line's own: a normal distribution of 1 / narrow. A bright line's
   middle would be brighter than the window can show. Cut off there it would be a duller line than the same one between two
   rows of dots, and white would pulse as it scrolls. So what is over goes to its shoulders: the middle is flat and the sides
   are steeper, and there is still a gap to the next line. Where the lines meet that costs white and the full colours a little:
   with the matrix (slots) they have about 250 of 255 left. */
const float STEEPER = 0.9;          /* how much, for each part of the window's most that the middle is over it */
vec3 lines_light(vec3 e, float d, vec3 narrow, vec3 above)
{
    vec3 peak = 0.39894228 * e * narrow / above, over = max(peak - 1.0, 0.0);
    vec3 steep = 1.0 + STEEPER * over, x = min(peak * steep - 1.0, 0.7);
    x = max(x, 0.0);
    /* so much higher the distribution has to be for what is left of it under the window's most to be all of the light */
    vec3 up = 1.0 + x * (0.243 + x * (1.089 + x * 1.638));
    narrow *= steep;
    vec3 light = 0.39894228 * narrow * up * exp(-0.5 * d * d * narrow * narrow);
    return min(light, above / max(e, vec3(0.000001)));
}

/* What the gaps, the lines' and the slots', cost a gun is near enough this share of its light, by how hard it is driven. A pale
   colour's strongest gun alone would lose it, and the colour some of its strength: so all three give up the strongest one's share, and it keeps it.
   cost: for a gun near its most, by what of either the pixels can show. */
vec3 one_share(vec3 e, vec3 above, float cost)
{
    vec3 near = max(e / above - 0.74, 0.0), left_ = 1.0 - cost * near * near;
    return e * min(left_.r, min(left_.g, left_.b)) / left_;
}

/* the picture on the tube at a point of it, as a voltage: the one the beam draws now, or the one before */
vec3 tube(bool was, vec2 at, vec4 view, float above)
{
    /* the raster as large as the supply has it now; the slots are the mask's, and stay */
    float out_ = supply_out(was ? texelFetch(glass_was, ivec2(0, 0), 0).a : texelFetch(glass, ivec2(0, 0), 0).a);
    vec2 on_mask = at;
    at = (at - 0.5 * view.zw) / (1.0 + RASTER_GROWS * out_) + 0.5 * view.zw;
    float count = u.f[1].z, pitch = view.w / count;     /* a scanline in pixels */
    float along = clamp(at.x / view.z, 0.5 / float(textureSize(phosphor, 0).x), 1.0 - 0.5 / float(textureSize(phosphor, 0).x));
    float line = at.y / pitch, middle = floor(line), half_pixel = 0.5 / pitch;
    vec2 off = 2.0 * at / view.zw - 1.0;
    float focus = (1.0 + 0.07 * dot(off, off)) * (1.0 + SPOT_SWELLS * max(out_, -0.3));
    /* where the lines are too fine for the pixels, a plain smooth blend of them takes the beams' place */
    float beams = shows(1.0 / pitch);
    float tight = 1.0 - 0.15 * clamp(above - 1.0, 0.0, 1.0);    /* light above white lets white itself have its lines */
    /* white's spot is under half a line of 224: a line and a half off nothing of it is left. Finer lines overlap more */
    int reach = count > 300.0 ? 3 : 1;
    /* the brightest a line can be here: what the glass brings lies on it, and has to fit under the window's most as well */
    vec3 glow = through_glass(was, at / view.zw), room = max(above - glow, 0.5 * above);
    vec3 lit = vec3(0.0);
    for (int k = -reach; k <= reach; k++) {
        float n = middle + float(k), d = line - (n + 0.5), s = abs(d);
        /* the raster runs on past the picture's edge, as a set's does behind its frame */
        int row = 2 * int(clamp(n, 0.0, count - 1.0));
        vec3 e = beam_at(was, along, row), tall = SPOT_LEAST * beam_at(was, along, row + 1) / max(e, vec3(0.000001));
        /* the spot over this pixel's own height too, its area kept: half the width is half the line and twice the peak */
        tall = clamp(tall, 0.9 * SPOT_LEAST, 3.0 * SPOT_LEAST) * focus * tight * count;
        vec3 narrow = inversesqrt(tall * tall + half_pixel * half_pixel / 3.0);
        vec3 beam = lines_light(e, d, narrow, room);
        e = one_share(e, room, 0.58 * beams + 0.30 * shows(TRIADS / view.w));
        float blend = s < 0.5 ? 0.75 - s * s : s < 1.5 ? 0.5 * (1.5 - s) * (1.5 - s) : 0.0;
        lit += e * mix(vec3(blend), beam, beams);
    }
    float row = view.w / 224.0;
    if (u.f[1].y <= 300.0)
        row = view.w / u.f[1].y;
    /* what the glass brings is seen by the phosphor it lands on, each gun's by its own; the matrix between takes it. It is dim, so
       it lights the middle of each slot alone, and nothing brighter beside it hides that */
    vec3 pattern = slots(vec2(on_mask.x - 0.5 * view.z, on_mask.y), (lit + glow) * above / (room + glow), view.w, row, above);
    vec3 light = lit * (1.0 + pattern) + glow * max(1.0 + GLOW_SHOWS * pattern, 0.0);
    return to_voltage(min(light, above));
}

/* what this display makes of a voltage, and back: a scanned picture must average, on it, to the steady one */
vec3 shone(vec3 v)
{
    if (u.f[6].w < 0.5)
        return to_light(v);
    return mix(pow((v + 0.055) / 1.055, vec3(2.4)), v / 12.92, lessThanEqual(v, vec3(0.04045)));
}
vec3 to_shine(vec3 l)
{
    if (u.f[6].w < 0.5)
        return to_voltage(l);
    return mix(1.055 * pow(max(l, 0.0), vec3(1.0 / 2.4)) - 0.055, l * 12.92, lessThanEqual(l, vec3(0.0031308)));
}

/* The beam crosses the screen from the top while the display shows several
   refreshes, so that what moves is seen for less long and stays sharp to an
   eye that follows it. A point gives all the light of its picture, as it
   would have held it, in one burst from when the beam reaches it, as bright
   as the window can: a dim point's is short, and one as bright as that never
   goes out. Nothing is lost, and the three guns' bursts are of one length,
   so the hue is the same all through. Times are in crossings, 0 when this one
   began; the refresh lasts from f[5].x to f[5].y.

   The idea of giving each point its light as early as it can be given, and
   carrying what is left into the next refresh, is Mark Rejhon's (Blur
   Busters) and Timothy Lottes's: blurbusters.com/crt. */
const float BURST = 2.0;            /* the most a burst is, of white: a display's highest is for small things, and it dims large ones */
vec3 burst(vec3 v, float most, float from)
{
    vec3 l = shone(v);
    float lasts = max(max(l.r, max(l.g, l.b)) / most, 0.000001);
    return l / lasts * max(min(u.f[5].y, from + lasts) - max(u.f[5].x, from), 0.0) / (u.f[5].y - u.f[5].x);
}

void main()
{
    vec4 view = u.f[7];
    vec2 window = upright(gl_FragCoord.xy, u.i[6].z), at = window - view.xy;
    if (any(lessThan(at, vec2(0.0))) || any(greaterThanEqual(at, view.zw))) {
        /* round the tube: what the game or the player has there, as it is */
        result = vec4(as_window(texelFetch(picture, ivec2(as_drawn(window, u.i[6].w)), 0).rgb), 1.0);
        return;
    }
    float above = max(u.f[6].x, 1.0);        /* the brightest light the window can show, of its white */
    vec3 shown;
    if (u.f[5].z < 0.5) {
        shown = tube(false, at, view, above);
    } else {
        float reached = at.y / view.w, most = shone(to_voltage(vec3(min(above, BURST)))).r;
        vec3 sum = vec3(0.0);
        if (u.f[5].y > reached)
            sum = burst(tube(false, at, view, above), most, reached);
        if (u.f[5].x < reached) {
            /* and what the crossing before still gives; the one before that too, where this refresh began in it */
            vec3 v = tube(true, at, view, above);
            sum += burst(v, most, reached - 1.0) + burst(v, most, reached - 2.0);
        }
        shown = to_shine(min(sum, shone(to_voltage(vec3(above)))));
    }
    /* the window's 256 steps, blended by half of one so a slow glow has no edges; black is left black */
    float grain = fract(52.9829189 * fract(dot(floor(window), vec2(0.06711056, 0.00583715)))) - 0.5;
    shown += grain / 255.0 * smoothstep(0.004, 0.02, shown);
    result = vec4(as_window(shown), 1.0);
}
