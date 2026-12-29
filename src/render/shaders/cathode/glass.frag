#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D from;
layout(binding = 3) uniform sampler2D round_;   /* the same, filtered */
layout(binding = 4) uniform sampler2D before;    /* the sum's own, a picture ago: for the supply */
layout(binding = 11) uniform sampler2D near;

/* Light spread in the glass, in steps. f[3].z says which:
   2     the light of each dot's place: the raster's samples in it, averaged
   0     one axis of a Gaussian, f[3].x its width; f[3].y: 0 along the lines, 1 down them
   1     the sum, for screen.frag to read with a cubic spline
   Near: light scattered in the phosphor powder and its aluminium backing, a dot or so: the spline is as wide as that.
   Far: light the faceplate's front reflects back at the phosphor. What meets it steeply mostly leaves; some is scattered on its
   way, and is the Gaussian. What meets it flatter than the critical angle, 41 degrees for glass, all comes back, and lands no
   nearer than 1.75 thicknesses of the glass from where it left: a faint ring round a bright spot, sharp inside and
   fading outward as the way gets longer and the tinted glass takes more. */
const float THICK = 0.025;          /* a 12 mm face on a 480 mm picture */
const float RING = 0.10;             /* of the far light: no more, or the black round a page of writing turns grey, and what is coloured beside white pales */
const int TAPS = 48;

/* the supply's two numbers (cathode.glsl) for texels 0 and 1 of the first row. The load is kept as less than nothing, which no
   target that was never drawn holds: what came before is then not known, and is taken to have been the same */
float supply(int which)
{
    float load = 0.0;
    for (int y = 0; y < 48; y++)
        for (int x = 0; x < 64; x++)
            load += textureLod(round_, (vec2(x, y) + 0.5) / vec2(64.0, 48.0), 0.0).a;       /* all of the light, not what is spread */
    load /= 64.0 * 48.0;
    if (which == 1)
        return -load - 0.0625;
    if (u.f[2].y < 0.5 || u.f[2].z > 0.5)
        return 0.0;
    float was = -texelFetch(before, ivec2(1, 0), 0).a - 0.0625;
    if (was < -0.03)
        return 0.0;
    float out_ = texelFetch(before, ivec2(0, 0), 0).a * exp(-u.f[2].x / RECOVERS) + load - was;
    return abs(out_) < 0.002 ? 0.0 : clamp(out_, -1.0, 1.0);
}

void main()
{
    ivec2 size = textureSize(from, 0), p = ivec2(gl_FragCoord.xy);
    vec2 at = gl_FragCoord.xy / u.f[0].xy * vec2(size);
    float shape = u.f[7].z / u.f[7].w;
    vec3 sum = vec3(0.0);
    float weight = 0.0, load = 0.0;
    if (u.f[3].z > 1.5) {
        float half_ = 0.5 * float(size.x) / u.f[0].x;
        for (int n = int(at.x - half_); float(n) < at.x + half_ && n < size.x; n++) {
            float w = min(float(n) + 1.0, at.x + half_) - max(float(n), at.x - half_);
            vec3 c = texelFetch(from, ivec2(n, p.y), 0).rgb;
            sum += max(w, 0.0) * c;
            load += max(w, 0.0) * luminance(c) * flares(c);
            weight += max(w, 0.0);
        }
        /* and the share of it that flares: that of the samples, not of their mean */
        result = vec4(sum / weight, load / max(luminance(sum), 0.000001));
        return;
    }
    if (u.f[3].z > 0.5) {
        vec2 low = 0.5 / vec2(size), here = gl_FragCoord.xy / u.f[0].xy;
        for (int k = 0; k < TAPS; k++) {
            /* where the light that comes back lands, as often as it does: Lambert's law, the square of the way, and glass that
               passes 0.55 of what goes straight through */
            float some = -log(1.0 - (float(k) + 0.5) / float(TAPS)), far = 2.0 * THICK * (0.873 + 0.475 * some);
            float turn = 2.39996323 * float(k);
            sum += textureLod(round_, clamp(here + far * vec2(cos(turn) / shape, sin(turn)), low, 1.0 - low), 0.0).rgb;
        }
        sum = mix(texelFetch(from, p, 0).rgb, sum / float(TAPS), RING);
        result = vec4(sum + NEAR * texelFetch(near, p, 0).rgb, p.y == 0 && p.x < 2 ? supply(p.x) : 1.0);
        return;
    }
    bool down = u.f[3].y > 0.5;
    float texel = down ? 1.0 / float(size.y) : shape / float(size.x);
    float wide = u.f[3].x / texel, stride = max(1.0, ceil(wide * 3.0 / 12.0));
    float middle = down ? at.y : at.x;
    int across = int(down ? at.x : at.y), end = (down ? size.y : size.x) - 1;
    for (int k = -12; k <= 12; k++) {
        float place = floor(middle) + float(k) * stride, d = (place + 0.5 - middle) / wide;
        int n = clamp(int(place), 0, end);
        vec4 c = texelFetch(from, down ? ivec2(across, n) : ivec2(n, across), 0);
        if (!down)
            c = vec4(c.rgb * (FAR + (u.f[4].x > 0.5 ? flares(c.rgb) : c.a)), luminance(c.rgb));
        float w = exp(-0.5 * d * d);
        sum += w * c.rgb;
        load += w * c.a;
        weight += w;
    }
    result = vec4(sum, load) / weight;
}
