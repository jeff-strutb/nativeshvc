#version 450
#ifdef HALVES
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#endif
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
#include "window.glsl"
#include "shine.glsl"
layout(binding = 11) uniform sampler2D tube_was;        /* the light (tube.frag) of the picture the beam drew before this one */
layout(binding = 12) uniform sampler2D tube_now;        /* and of this one.
   Each is the half of it that this draw covers, f[3].x 1 the upper and 2 the lower */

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
/* how many of a point's bursts a crossing has room for */
float quick(vec3 light, float most) { return most / max(max(light.r, max(light.g, light.b)), 0.000001); }
/* how much of a point's light this refresh shows, to what it would be held at. That many bursts would fill a crossing, and the refresh lasts
   from `from` to `till`, counted from when it starts */
mid burst(float many, float from, float till) { return mid(max(min(till * many, 1.0) - max(from, 0.0) * many, 0.0)); }

void main()
{
    vec2 window, at;
    if (!in_tube(window, at))
        return;
    vec4 view = u.f[7];
    mid3 now = mid3(0.0), was = mid3(0.0);
    /* a pixel of either; for the one refresh in which the window's size is new and the tube's light still of the old, it is that */
    vec2 half_ = vec2(view.z, ceil(0.5 * view.w));
    ivec2 texel = ivec2(vec2(at.x, u.f[3].x > 1.5 ? at.y - half_.y : at.y) * (vec2(textureSize(tube_now, 0)) / half_));
    float reached = at.y / view.w;
    float above = max(u.f[6].x, 1.0);       /* the brightest light the window can show, of its white */
    float from = u.f[5].x - reached, till = u.f[5].y - reached, most = float(shone(mid3(min(above, BURST))).r);
    mid of_now = mid(0.0), of_was = mid(0.0);
    if (till > 0.0) {
        now = unpacked(texelFetch(tube_now, texel, 0).rgb, above);
        of_now = burst(quick(vec3(now), most), from, till);
    }
    if (from < 0.0) {
        /* and what the crossing before still gives; the one before that too, where this refresh began in it */
        was = unpacked(texelFetch(tube_was, texel, 0).rgb, above);
        float many = quick(vec3(was), most);
        of_was = burst(many, from + 1.0, till + 1.0) + burst(many, from + 2.0, till + 2.0);
    }
    mid3 sum = (now * of_now + was * of_was) * mid(1.0 / (u.f[5].y - u.f[5].x));
    show(window, to_shine(min(sum, shone(mid3(above)))));
}
