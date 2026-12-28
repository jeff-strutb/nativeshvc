#version 450
#extension GL_GOOGLE_include_directive : require
#include "tube.glsl"
layout(binding = 2) uniform sampler2D picture;
layout(binding = 3) uniform sampler2D phosphor;     /* filtered: along the line only, read at a line's middle */
layout(binding = 4) uniform sampler2D glass;        /* filtered */
layout(binding = 11) uniform sampler2D phosphor_was;    /* the picture the beam drew before this one: not filtered, so blended here */
layout(binding = 12) uniform sampler2D glass_was;

/* the normal distribution's integral (Abramowitz and Stegun 26.2.19's form of erf) */
vec3 cdf(vec3 x)
{
    vec3 t = abs(x) * 0.70710678;
    vec3 d = 1.0 + t * (0.278393 + t * (0.230389 + t * (0.000972 + t * 0.078108)));
    vec3 a = 0.5 / (d * d * d * d);
    return mix(1.0 - a, a, lessThan(x, vec3(0.0)));
}

/* how much of a pattern of `freq` cycles a pixel these pixels can show: all of it to about four pixels a
   cycle, none by two and a half, so it is gone before it could beat with them */
float shows(float freq) { return 1.0 - smoothstep(0.24, 0.42, freq); }

float sinc(float x) { return abs(x) < 0.001 ? 1.0 : sin(PI * x) / (PI * x); }
vec3 sinc(vec3 x) { return vec3(sinc(x.r), sinc(x.g), sinc(x.b)); }

/* The slot mask, as the Fourier series of its lattice: a triad of red, green
   and blue slots, each next triad half a slot lower. Every term is a wave with
   no mean, so the light is moved and never lost; each is left out on its own
   once the pixels cannot hold it. A slot's lit part widens and lengthens as
   it is driven, until at full white the glow covers the matrix and no pattern
   is left: the pixel needs no more than the window's own white. On a display
   that can go brighter than that (`above`, of its white) the slots stay
   narrower and their contrast is greater: the light and the colour are the
   same, in brighter phosphor with darker matrix between. */
const float TRIADS = 430.0;         /* to a picture height: 0.95 mm on a 27 inch set, 1.1 on a 32 */
const float SLOTS = 2.5;            /* to a scanline of 224: a slot is about as tall as a triad is wide */
const float DEPTH = 0.21;           /* how much of the bare mask's contrast is left at a viewer's distance */
vec3 slots(vec2 at, vec3 lit, float height, float row, float above)
{
    float fx = TRIADS / height, fy = SLOTS / row;
    vec3 drive = clamp(lit / (0.9 * min(above, 2.2)), 0.0, 1.0);
    vec3 wide = mix(vec3(0.30), vec3(1.0), pow(drive, vec3(0.8))), tall = mix(vec3(0.70), vec3(1.0), drive);
    vec3 x = 2.0 * PI * (at.x * fx + vec3(1.0, 0.0, -1.0) / 3.0);
    float y = 2.0 * PI * at.y * fy;
    vec3 bars = 2.0 * shows(fx) * sinc(wide) * cos(x)
              + 2.0 * shows(2.0 * fx) * sinc(2.0 * wide) * cos(2.0 * x);
    vec3 ends = 4.0 * sinc(tall) * cos(y) * (shows(length(vec2(0.5 * fx, fy))) * sinc(0.5 * wide) * cos(0.5 * x)
                                           + shows(length(vec2(1.5 * fx, fy))) * sinc(1.5 * wide) * cos(1.5 * x));
    vec3 bridges = 2.0 * shows(2.0 * fy) * sinc(2.0 * tall) * cos(2.0 * y);
    return (DEPTH + 0.07 * min(above - 1.0, 2.0)) * (bars + ends + bridges);
}

/* scanline n's light at `along` it */
vec3 line_at(bool was, float along, float n, float count)
{
    if (!was)
        return textureLod(phosphor, vec2(along, (n + 0.5) / count), 0.0).rgb;
    float x = along * float(textureSize(phosphor_was, 0).x) - 0.5, left = floor(x);
    int last = textureSize(phosphor_was, 0).x - 1, row = int(n);
    return mix(texelFetch(phosphor_was, ivec2(clamp(int(left), 0, last), row), 0).rgb,
               texelFetch(phosphor_was, ivec2(clamp(int(left) + 1, 0, last), row), 0).rgb, x - left);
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

vec3 edge(vec3 x)
{
    vec3 t = clamp(0.5 + x * (1.0 / 4.472136), 0.0, 1.0);
    return t * t * (3.0 - 2.0 * t);
}

/* The beam, from the dots themselves (f[4].x 1). A dot is a stretch of the line at one voltage: its light lands spread along
   the line and across it by the spot its own current makes, so what a window's pixel gets of it is known exactly, at any
   size, and there is no picture in between to be enlarged. Everything a dot gives is somewhere: nothing is lost or made. */
vec3 from_dots(bool was, vec2 at, vec4 view, float focus_along, float focus, float beams)
{
    float count = u.f[1].z, pitch = view.w / count, wide = view.z / u.f[1].x;       /* a line and a dot in pixels */
    float along_in = pow(focus_along * view.w / wide, 2.0), down_in = pow(focus * count, 2.0);
    float band = (WIDE * WIDE * view.w * view.w + 0.0833) / (wide * wide), pixel = 0.0833 / (pitch * pitch);
    float reach = 2.236 * sqrt(0.00212 * 0.00212 * along_in + band);        /* as far as white's edge goes */
    float line = at.y / pitch, middle = floor(line), x = at.x / wide, here = floor(x);
    ivec2 last = textureSize(phosphor, 0) - 1;
    vec3 lit = vec3(0.0);
    /* white's spot is under half a line: a line and a half off nothing of it is left */
    for (int k = -1; k <= 1; k++) {
        float n = middle + float(k), d = line - (n + 0.5), s = abs(d);
        float blend = s < 0.5 ? 0.75 - s * s : s < 1.5 ? 0.5 * (1.5 - s) * (1.5 - s) : 0.0;
        for (int j = -1; j <= 1; j++) {
            if (abs(x - here - 0.5 - float(j)) > 0.5 + reach)
                continue;
            /* the raster runs on past the picture's edge, as a set's does behind its frame */
            ivec2 p = clamp(ivec2(int(here) + j, int(n)), ivec2(0), last);
            vec3 e = was ? texelFetch(phosphor_was, p, 0).rgb : texelFetch(phosphor, p, 0).rgb;
            if (e.r + e.g + e.b < 0.000001)
                continue;
            vec3 tall = spot(e);
            /* each spread also over the pixel's own size. The edges of a dot as smoothstep draws them, which is within a
               hundredth or two of the normal distribution's integral and ends */
            vec3 along = inversesqrt(tall * tall * along_in + band);
            vec3 across = edge((x - here - float(j)) * along) - edge((x - here - float(j) - 1.0) * along);
            vec3 down = inversesqrt(tall * tall * down_in + pixel);
            down *= 0.39894228 * exp(-0.5 * d * d * down * down);
            lit += e * across * mix(vec3(blend), down, beams);
        }
    }
    return lit;
}

/* The bloom. Light a dot makes in the powder and the glass comes out round it: near, a dot or so away, straight from the dots
   themselves, whose cubic spline is as wide as that scatter; far, by the faceplate's front, from show_glass. */
vec3 near_dots(bool was, vec2 uv)
{
    vec2 size = vec2(textureSize(phosphor, 0)), at = uv * size - 0.5, i = floor(at), f = at - i;
    vec4 x = vec4((1.0 - f.x) * (1.0 - f.x) * (1.0 - f.x) / 6.0, 2.0 / 3.0 - 0.5 * f.x * f.x * (2.0 - f.x), 0.0, f.x * f.x * f.x / 6.0);
    vec4 y = vec4((1.0 - f.y) * (1.0 - f.y) * (1.0 - f.y) / 6.0, 2.0 / 3.0 - 0.5 * f.y * f.y * (2.0 - f.y), 0.0, f.y * f.y * f.y / 6.0);
    x.z = 1.0 - x.x - x.y - x.w;
    y.z = 1.0 - y.x - y.y - y.w;
    if (was) {
        vec3 sum = vec3(0.0);
        for (int k = 0; k < 4; k++)
            for (int j = 0; j < 4; j++)
                sum += x[j] * y[k] * texelFetch(phosphor_was, clamp(ivec2(i) + ivec2(j - 1, k - 1), ivec2(0), ivec2(size) - 1), 0).rgb;
        return sum;
    }
    vec2 a = vec2(x.x + x.y, y.x + y.y), b = 1.0 - a, low = 0.5 / size;
    vec2 p = clamp((i - 0.5 + vec2(x.y, y.y) / a) / size, low, 1.0 - low), q = clamp((i + 1.5 + vec2(x.w, y.w) / b) / size, low, 1.0 - low);
    return a.y * (a.x * textureLod(phosphor, p, 0.0).rgb + b.x * textureLod(phosphor, vec2(q.x, p.y), 0.0).rgb)
         + b.y * (a.x * textureLod(phosphor, vec2(p.x, q.y), 0.0).rgb + b.x * textureLod(phosphor, q, 0.0).rgb);
}

/* the picture on the tube at a point of it, as a voltage: the one the beam draws now, or the one before */
vec3 tube(bool was, vec2 at, vec4 view, float above)
{
    float count = u.f[1].z, pitch = view.w / count;     /* a scanline in pixels */
    float along = clamp(at.x / view.z, 0.5 / float(textureSize(phosphor, 0).x), 1.0 - 0.5 / float(textureSize(phosphor, 0).x));
    float line = at.y / pitch, middle = floor(line), half_pixel = 0.5 / pitch;
    vec2 off = 2.0 * at / view.zw - 1.0;
    float focus = 1.0 + 0.07 * dot(off, off);
    /* where the lines are too fine for the pixels, a plain smooth blend of them takes the beams' place */
    float beams = shows(1.0 / pitch);
    int reach = count > 300.0 ? 3 : 2;
    float tight = 1.0 - 0.15 * clamp(above - 1.0, 0.0, 1.0);    /* light above white lets white itself have its lines */
    vec3 lit = vec3(0.0);
    if (u.f[4].x > 0.5)
        lit = from_dots(was, at, view, (1.0 + 0.10 * off.x * off.x) * ALONG, focus * tight, beams);
    else for (int k = -reach; k <= reach; k++) {
        float n = middle + float(k), d = line - (n + 0.5);
        /* the raster runs on past the picture's edge, as a set's does behind its frame */
        vec3 e = line_at(was, along, clamp(n, 0.0, count - 1.0), count);
        vec3 wide = spot(e) * focus * tight * count;
        /* the spot over this pixel's own height, its area kept: half the width is half the line and twice the peak */
        vec3 beam = (cdf((d + half_pixel) / wide) - cdf((d - half_pixel) / wide)) * pitch;
        float s = abs(d), blend = s < 0.5 ? 0.75 - s * s : s < 1.5 ? 0.5 * (1.5 - s) * (1.5 - s) : 0.0;
        lit += e * mix(vec3(blend), beam, beams);
    }
    float row = view.w / 224.0;
    if (u.f[1].y <= 300.0)
        row = view.w / u.f[1].y;
    lit *= 1.0 + slots(vec2(at.x - 0.5 * view.z, at.y), lit, view.w, row, above);
    vec3 light = lit * (1.0 - NEAR - FAR) + through_glass(was, at / view.zw);
    if (u.f[4].x > 0.5)
        light += NEAR * near_dots(was, at / view.zw);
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
