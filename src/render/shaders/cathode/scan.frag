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
   would have held it, in one burst, as bright as the window can: a dim
   point's is short, and one as bright as that never goes out. Nothing is
   lost, and the three guns' bursts are of one length, so the hue is the same
   all through. Times are in crossings, 0 when this one began; the refresh
   lasts from f[5].x to f[5].y.

   A burst starts with the refresh in which the beam reaches the point, not
   within it: the display shows a refresh whole. Shared out between two by
   where in the first the beam came, the same light is another pair of
   voltages, and a liquid crystal, too slow to get to either, makes more of it:
   a brighter band where the refreshes meet, which went slowly up the screen
   with the crossings' start (rr_scan.h RR_SCAN_CREEPS). So every row has the
   same refreshes, sooner or later.

   The idea of giving each point its light as early as it can be given, and
   carrying what is left into the next refresh, is Mark Rejhon's (Blur
   Busters) and Timothy Lottes's: blurbusters.com/crt. */
const float BURST = 2.0;            /* the most a burst is, of white: a display's highest is for small things, and it dims large ones */
const float HAIR = 0.001;           /* of a refresh: a point right where two meet is in the same one each time it is asked */

void main()
{
    vec2 window, at;
    if (!in_tube(window, at))
        return;
    vec4 view = u.f[7];
    /* a pixel of either; for the one refresh in which the window's size is new and the tube's light still of the old, it is that */
    vec2 half_ = vec2(view.z, ceil(0.5 * view.w));
    ivec2 texel = ivec2(vec2(at.x, u.f[3].x > 1.5 ? at.y - half_.y : at.y) * (vec2(textureSize(tube_now, 0)) / half_));
    float above = max(u.f[6].x, 1.0);       /* the brightest light the window can show, of its white */
    float crossing = 1.0 / (u.f[5].y - u.f[5].x), over = floor(crossing + 0.5);     /* in refreshes, and the whole ones a burst has */
    float since = (u.f[5].x - at.y / view.w) * crossing;        /* the refreshes from when the beam comes to this one's start */
    bool come = since > HAIR - 1.0;
    /* each picture's light is kept to the brightest the window could show when it was drawn, which a display changes as it likes */
    float held = max(come ? u.f[3].y : u.f[3].z, 1.0);
    mid3 light = unpacked(come ? texelFetch(tube_now, texel, 0).rgb : texelFetch(tube_was, texel, 0).rgb, held);
    /* the whole refreshes it has had of its burst, and the part of the burst in each */
    float had = max(ceil((come ? since : since + crossing) - HAIR), 0.0);
    float most = float(shone(mid3(min(min(above, held), BURST))).r);
    float part = max(most / max(float(max(light.r, max(light.g, light.b))), 0.000001), 1.0) / over;
    /* a crossing is a hair longer than its refreshes, so now and then a row waits for one more: that has the light as it would be held */
    if (had < over)
        light *= mid(over * (min((had + 1.0) * part, 1.0) - min(had * part, 1.0)));
    show(window, to_shine(min(light, shone(mid3(above)))));
}
