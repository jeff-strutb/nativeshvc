#version 450
#ifdef HALVES
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#endif
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D picture;
layout(binding = 3) uniform sampler2D phosphor;     /* filtered: along the line only, read at a line's middle */
layout(binding = 4) uniform sampler2D glass;        /* filtered */
layout(binding = 11) uniform sampler2D phosphor_was;    /* the picture the beam drew before this one: filtered */
layout(binding = 12) uniform sampler2D glass_was;       /* and its glass, for the supply */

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
mid3 slots(vec2 at, mid3 lit, float height, float row, float above)
{
    float fx = TRIADS / height, fy = SLOTS / row;
    mid3 drive = clamp(lit * mid(1.0 / (0.9 * min(above, 2.2))), mid(0.0), mid(1.0));
    mid3 wide = min(mid(0.30) + mid(0.70) * pow(drive, mid3(0.8)), mid(WIDEST)), tall = min(mid(0.70) + mid(0.30) * drive, mid(TALLEST));
    /* what the pixels cannot hold of it is not worked out. Every wave is a multiple of one of three angles: half the triads' (the
       guns' a sixth of a turn apart), so a sine and a cosine give them all. The others are half of each lit part's width and its
       height, whose sinc(n w) = sin(n PI w) / (n PI w) is a short polynomial in w w here, right to a part in four hundred */
    mid bar = mid(shows(fx)), bar2 = mid(shows(2.0 * fx)), end = mid(shows(length(vec2(0.5 * fx, fy)))), end3 = mid(shows(length(vec2(1.5 * fx, fy)))), bridge = mid(shows(2.0 * fy));
    if (max(bar, end) <= mid(0.0))
        return mid3(0.0);
    float turn = PI * at.x * fx;
    mid3 half_ = mid(cos(turn)) * mid3(0.5, 1.0, 0.5) + mid(sin(turn)) * mid3(-0.8660254, 0.0, 0.8660254);     /* cos(x / 2) */
    mid3 whole = mid(2.0) * half_ * half_ - mid(1.0), w = wide * wide;
    mid3 sum = mid(2.0) * bar * (mid(0.99632) + w * (mid(-1.59649) + w * mid(0.63870))) * whole;
    if (bar2 > mid(0.0))
        sum += mid(2.0) * bar2 * (mid(0.97487) + w * (mid(-6.12695) + w * (mid(10.31624) - w * mid(5.64699)))) * (mid(2.0) * whole * whole - mid(1.0));
    if (max(end, bridge) > mid(0.0)) {
        mid cy = mid(cos(2.0 * PI * at.y * fy));
        mid3 t = tall * tall;
        sum += mid(4.0) * (mid(0.96195) + t * (mid(-1.45790) + t * mid(0.50050))) * cy * (end * (mid(0.99994) + w * (mid(-0.41040) + w * mid(0.04782))) * half_
                                        + end3 * (mid(0.99685) + w * (mid(-3.64516) + w * (mid(3.78775) - w * mid(1.42280)))) * half_ * (mid(4.0) * half_ * half_ - mid(3.0)));
        sum += mid(2.0) * bridge * (mid(0.58398) + t * (mid(-3.73039) + t * (mid(5.38644) - t * mid(2.25894)))) * (mid(2.0) * cy * cy - mid(1.0));
    }
    return mid(DEPTH + 0.07 * min(above - 1.0, 2.0)) * sum;
}

/* row n of what the beam left (gun.frag), at `along` it: a line's light in the first half of its rows, that light times the spot's
   height in the second */
vec3 beam_at(bool was, float along, int n)
{
    vec2 at = vec2(along, (float(n) + 0.5) / float(textureSize(phosphor, 0).y));
    return was ? textureLod(phosphor_was, at, 0.0).rgb : textureLod(phosphor, at, 0.0).rgb;
}

/* the glass between its texels, smooth: a cubic B-spline, in four filtered reads. Its glow is as good as still from one picture to
   the next, and the one now is taken for both */
vec3 through_glass(vec2 uv)
{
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
mid3 lines_light(mid3 e, mid d, mid3 narrow, mid3 above)
{
    mid3 peak = mid(0.39894228) * e * narrow / above, over = max(peak - mid(1.0), mid(0.0));
    mid3 steep = mid(1.0) + mid(STEEPER) * over, x = min(peak * steep - mid(1.0), mid(0.7));
    x = max(x, mid(0.0));
    /* so much higher the distribution has to be for what is left of it under the window's most to be all of the light */
    mid3 up = mid(1.0) + x * (mid(0.243) + x * (mid(1.089) + x * mid(1.638)));
    narrow *= steep;
    mid3 far = d * narrow;
    mid3 light = mid(0.39894228) * narrow * up * exp(mid(-0.5) * far * far);
    return min(light, above / max(e, mid3(0.0001)));
}

/* What the gaps, the lines' and the slots', cost a gun is near enough this share of its light, by how hard it is driven. A pale
   colour's strongest gun alone would lose it, and the colour some of its strength: so all three give up the strongest one's share, and it keeps it.
   cost: for a gun near its most, by what of either the pixels can show. */
mid3 one_share(mid3 e, mid3 above, mid cost)
{
    mid3 near = max(e / above - mid(0.74), mid(0.0)), left_ = mid(1.0) - cost * near * near;
    return e * min(left_.r, min(left_.g, left_.b)) / left_;
}

/* the picture on the tube at a point of it, as a voltage: the one the beam draws now, or the one before */
vec3 tube(bool was, vec2 at, vec4 view, float above, mid3 glow)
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
    mid3 room = max(mid(above) - glow, mid(0.5 * above));
    mid3 lit = mid3(0.0);
    mid thin = mid(half_pixel * half_pixel / 3.0), size_ = mid(focus * tight * SPOT_LEAST * count), beams_ = mid(beams), cost = mid(0.58 * beams + 0.30 * shows(TRIADS / view.w));
    for (int k = -reach; k <= reach; k++) {
        float n = middle + float(k), d = line - (n + 0.5), s = abs(d);
        /* the raster runs on past the picture's edge, as a set's does behind its frame */
        int row = int(clamp(n, 0.0, count - 1.0));
        mid3 e = mid3(beam_at(was, along, row)), tall = mid3(beam_at(was, along, row + int(count))) / max(e, mid3(0.0001));
        /* the spot over this pixel's own height too, its area kept: half the width is half the line and twice the peak */
        tall = clamp(tall, mid(0.9), mid(3.0)) * size_;
        mid3 narrow = inversesqrt(tall * tall + thin);
        mid3 beam = lines_light(e, mid(d), narrow, room);
        e = one_share(e, room, cost);
        mid blend = mid(s < 0.5 ? 0.75 - s * s : s < 1.5 ? 0.5 * (1.5 - s) * (1.5 - s) : 0.0);
        lit += e * mix(mid3(blend), beam, beams_);
    }
    float row = view.w / 224.0;
    if (u.f[1].y <= 300.0)
        row = view.w / u.f[1].y;
    /* what the glass brings is seen by the phosphor it lands on, each gun's by its own; the matrix between takes it. It is dim, so
       it lights the middle of each slot alone, and nothing brighter beside it hides that */
    mid3 pattern = slots(vec2(on_mask.x - 0.5 * view.z, on_mask.y), (lit + glow) * mid(above) / (room + glow), view.w, row, above);
    vec3 light = vec3(lit * (mid(1.0) + pattern) + glow * max(mid(1.0) + mid(GLOW_SHOWS) * pattern, mid(0.0)));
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
    mid3 glow = mid3(through_glass(at / view.zw));
    if (u.f[5].z < 0.5) {
        shown = tube(false, at, view, above, glow);
    } else {
        float reached = at.y / view.w, most = shone(to_voltage(vec3(min(above, BURST)))).r;
        vec3 sum = vec3(0.0);
        if (u.f[5].y > reached)
            sum = burst(tube(false, at, view, above, glow), most, reached);
        if (u.f[5].x < reached) {
            /* and what the crossing before still gives; the one before that too, where this refresh began in it */
            vec3 v = tube(true, at, view, above, glow);
            sum += burst(v, most, reached - 1.0) + burst(v, most, reached - 2.0);
        }
        shown = to_shine(min(sum, shone(to_voltage(vec3(above)))));
    }
    /* the window's 256 steps, blended by half of one so a slow glow has no edges; black is left black */
    float grain = fract(52.9829189 * fract(dot(floor(window), vec2(0.06711056, 0.00583715)))) - 0.5;
    shown += grain / 255.0 * smoothstep(0.004, 0.02, shown);
    result = vec4(as_window(shown), 1.0);
}
