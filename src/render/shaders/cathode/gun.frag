#version 450
#ifdef HALVES
#extension GL_EXT_shader_explicit_arithmetic_types_float16 : require
#endif
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D dots;         /* f[4].x 1: the light of each dot, a texel a dot */
layout(binding = 3) uniform sampler2D drive;        /* else the light of each of the raster's samples; filtered: read between two it is their mean. f[3].y 1: this pass's own, as it was without any glow, and */
layout(binding = 4) uniform sampler2D near;         /* f[4].x and f[3].x 1: the dots from which what lies over them is reached (laid.frag); the raster's light has it. f[3].y 1: this pass's other */
layout(binding = 11) uniform sampler2D before;      /* this pass's own, a picture ago, */
layout(binding = 12) uniform sampler2D before_tall; /* both of them */
layout(location = 1) out vec4 height;

/* What the beam leaves along each line, straight from what the console sent: the light that landed, and in the second target that
   light times how tall the spot was that brought it (in SPOT_LEASTs), so that both can be read between two samples.
   A line is worked out once here however many of the window's pixels it is tall (beam.frag).

   Along the line two dots run together at their boundary by as much as their own light says (cathode.glsl melts).
   Across it the spot has to be tall enough for white to come near
   to filling the gap to the next line within the brightness the window has. */
mid3 edge(mid3 x)
{
    mid3 t = clamp(mid(0.5) + x * mid(1.0 / 4.472136), mid(0.0), mid(1.0));
    return t * t * (mid(3.0) - mid(2.0) * t);
}
/* what the glass (cathode.glsl NEAR, FAR) and the flare leave of it where the beam put it */
mid3 stays(mid3 e)
{
    mid c = clamp(max(e.r, max(e.g, e.b)), mid(0.0), mid(1.0));
    return e * (mid3(1.0 - NEAR - FAR) - mid(FLARE * 1.35) * c / (c + mid(0.35)));
}
/* how far two dots beside each other run together, in thousandths of the picture's height, by the brighter of them (cathode.glsl): with the focus there */
mid3 melts(mid3 most, mid focus) { return (mid(1.0) + mid(0.6) * most / (most + mid(0.10))) * focus; }
/* a spot's standard deviation for each gun driven to `drive`, in SPOT_LEASTs. Space charge widens it with current; the three share
   one supply and one focus voltage, so each also gives a little when the others are driven, and never less for it. The curve is
   current to the power 0.92 up to where it stops growing, soon after 0.5: c^0.92 / (1 + (2 c)^4)^(1/4), within a 260th of the spot */
mid3 spot(mid3 drive)
{
    mid3 c = clamp(drive + mid(0.22) * max(dot(drive, mid3(LUMA)) - drive, mid(0.0)), mid(0.0), mid(1.2));
    c *= mid(1.30875) + c * (mid(-1.01732) + c * (mid(1.70055) + c * (mid(-4.71034) + c * (mid(4.77312) - c * mid(1.56333)))));
    return mid3(1.02, 0.97, 1.03) * (mid(1.0) + mid(SPOT_GROWS / SPOT_LEAST) * c);
}

/* a light as the target holds it, in 16 bits. By its bits: a compiler may take packHalf2x16 and back for nothing at all, and
   Mesa's does */
vec3 as_kept(vec3 v)
{
    vec3 small = floor(v * 16777216.0 + 0.5) / 16777216.0, rounded = uintBitsToFloat((floatBitsToUint(v) + 0x1000u) & 0xFFFFE000u);
    return mix(rounded, small, lessThan(v, vec3(1.0 / 16384.0)));
}

/* what lands of the raster's samples, two to a read, each as much as lies between its own two edges, as of a dot (main): `reach`
   reads each way. The boundary a sample is near is with what lies most of a dot before it or after it, that many reads off too.
   A constant, so that the loops are none in the program made of them */
void samples(const int reach, vec2 size, float along, int n, float focus, float band, float shape, inout vec3 landed, inout vec3 tall)
{
    float apart = shape / size.x;
    mid3 read[17];
    for (int k = 8 - 2 * reach; k <= 8 + 2 * reach; k++)
        read[k] = mid3(textureLod(drive, vec2(clamp(along + (2.0 * float(k - 8) + 0.5) / size.x, 0.5 / size.x, 1.0 - 0.5 / size.x), (float(n) + 0.5) / size.y), 0.0).rgb);
    mid wider = mid(focus), band_ = mid(band * 1000000.0), apart_ = mid(apart * 1000.0);
    for (int k = 8 - reach; k <= 8 + reach; k++) {
        mid d = mid(2.0 * float(k - 8) + 0.5);
        mid3 e = read[k], wide = melts(max(e, max(read[k - reach], read[k + reach])), wider);
        mid3 narrow = apart_ * inversesqrt(wide * wide + band_);
        mid3 part = stays(e) * (edge((d + mid(1.0)) * narrow) - edge((d - mid(1.0)) * narrow));
        landed += part;
        tall += part * spot(e);
    }
}

void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    int n = p.y;
    float shape = u.f[7].z / u.f[7].w, along = (float(p.x) + 0.5) / u.f[0].x, off = 2.0 * along - 1.0;
    float focus = 1.0 + 0.10 * off * off;                /* a little wider toward the sides */
    float pixel = 1.0 / u.f[7].w;                        /* the window's, in heights: the spread is over its own width too */
    float band = WIDE * WIDE + pixel * pixel / 12.0;
    vec3 landed = vec3(0.0), tall = vec3(0.0);           /* tall: in SPOT_LEASTs */
    if (u.f[3].y > 0.5) {
        /* what lands is what landed a picture ago, and was kept (cathode.c scene_still) */
        landed = texelFetch(drive, p, 0).rgb;
        tall = texelFetch(near, p, 0).rgb;
    } else if (u.f[4].x > 0.5 && (u.f[3].x < 0.5 || texelFetch(near, ivec2(int(along * u.f[1].x), n), 0).a < 0.5)) {
        /* a dot is a stretch of the line at one voltage, so what lands here of it is known exactly: from its boundary with the
           dot before it to the one with the dot after. The edges as smoothstep draws them are within a hundredth or two of the
           normal distribution's integral, and end */
        float dot_wide = shape / u.f[1].x, x = along * u.f[1].x, here = floor(x);
        int last = textureSize(dots, 0).x - 1;
        int reach = int(ceil(2.236 * sqrt(0.0016 * 0.0016 * focus * focus + band) / dot_wide));     /* as far as the widest goes */
        mid wider = mid(focus), band_ = mid(band * 1000000.0), apart = mid(dot_wide * 1000.0), at = mid(x - here);      /* lengths in thousandths of the height */
        mid3 e = mid3(texelFetch(dots, ivec2(clamp(int(here) - reach, 0, last), n), 0).rgb), passed = mid3(1.0), light = mid3(0.0), high = mid3(0.0);
        for (int j = -reach; j <= reach; j++) {
            mid3 next = mid3(texelFetch(dots, ivec2(clamp(int(here) + j + 1, 0, last), n), 0).rgb), wide = melts(max(e, next), wider);
            mid3 beyond = edge((at - mid(j + 1)) * apart * inversesqrt(wide * wide + band_));
            mid3 part = stays(e) * (passed - beyond);
            light += part;
            high += part * spot(e);
            passed = beyond;
            e = next;
        }
        landed = vec3(max(light, mid(0.0)));
        tall = vec3(max(high, mid(0.0)));
    } else {
        /* the scene has edges between dots: a sample is as good as a seventh or a tenth of one. Where they are wider fewer reach as far */
        vec2 size = vec2(textureSize(drive, 0));
        if (shape / size.x > 0.00065)
            samples(3, size, along, n, focus, band, shape, landed, tall);
        else
            samples(4, size, along, n, focus, band, shape, landed, tall);
    }
    if (u.f[3].y < 0.5) {
        /* rounded here, and not first when it is kept: so a scene that stands is the same to the bit, drawn again or not */
        landed = as_kept(landed);
        tall = as_kept(tall);
    }
    /* A picture's light already holds the tail of its own glow. Only what is left of a brighter one before it is
       seen, so a still picture is steady however unevenly the pictures come. The tail ends below the least light
       the window can show. */
    if (u.f[2].y > 0.5) {
        vec3 held = texelFetch(before, p, 0).rgb;
        vec3 glow = max(left_after(held, u.f[2].x) - left_after(landed, u.f[2].x) - 0.000004, 0.0);
        landed += glow;
        tall += glow * texelFetch(before_tall, p, 0).rgb / max(held, vec3(0.000001));
    }
    result = vec4(landed, 1.0);
    height = vec4(tall, 1.0);
}
