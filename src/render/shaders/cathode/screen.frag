#version 450
#ifdef HALVES
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#endif
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D picture;
layout(binding = 11) uniform sampler2D tube_was;        /* the light (tube.frag) of the picture the beam drew before this one */
layout(binding = 12) uniform sampler2D tube_now;        /* and of this one: read where the beam scans, f[5].z 1.
   Each is the half of it that this draw covers, f[3].x 1 the upper and 2 the lower */
#include "tube.glsl"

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
mid3 burst(mid3 l, float most, float from)
{
    float lasts = max(max(l.r, max(l.g, l.b)) / most, 0.000001);
    return l * mid(max(min(u.f[5].y, from + lasts) - max(u.f[5].x, from), 0.0) / (lasts * (u.f[5].y - u.f[5].x)));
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
    mid3 shown;
    ivec2 half_ = ivec2(int(view.z), (int(view.w) + 1) / 2), texel = ivec2(at) - ivec2(0, u.f[3].x > 1.5 ? half_.y : 0);
    if (u.f[5].z > 0.5 && textureSize(tube_was, 0) == half_ && (u.f[5].y <= at.y / view.w || textureSize(tube_now, 0) == half_)) {
        float reached = at.y / view.w, most = float(shone(mid3(min(above, BURST))).r);
        mid3 sum = mid3(0.0);
        if (u.f[5].y > reached)
            sum = burst(mid3(texelFetch(tube_now, texel, 0).rgb), most, reached);
        if (u.f[5].x < reached) {
            /* and what the crossing before still gives; the one before that too, where this refresh began in it */
            mid3 l = mid3(texelFetch(tube_was, texel, 0).rgb);
            sum += burst(l, most, reached - 1.0) + burst(l, most, reached - 2.0);
        }
        shown = to_shine(min(sum, shone(mid3(above))));
    } else {
        /* steady; so too for the one refresh in which the window's size is new and the tube's light is still of the old */
        shown = pow(tube(at, view, above), mid3(1.0 / VIDEO_GAMMA));
    }
    /* the window's 256 steps, blended by half of one so a slow glow has no edges; black is left black */
    float grain = fract(52.9829189 * fract(dot(floor(window), vec2(0.06711056, 0.00583715)))) - 0.5;
    result = vec4(as_window(vec3(shown) + grain / 255.0 * smoothstep(0.004, 0.02, vec3(shown))), 1.0);
}
