/* tube.glsl: the picture on the tube as light, at the window's own pixels: the lines, the slots and the glass. screen.frag shows
   it, and tube.frag keeps it for the refreshes that the beam crosses the screen in. */
#include "mask.glsl"
layout(binding = 3) uniform sampler2D high;         /* beam.frag's three: each line's light, a row a line and a column a pixel */
layout(binding = 4) uniform sampler2D across;
layout(binding = 12) uniform sampler2D most;
layout(binding = 11) uniform sampler2D phosphor;    /* and gun.frag's, filtered */

/* The slot mask, as the Fourier series of its lattice: a triad of red, green
   and blue slots, each next triad half a slot lower. Every term is a wave with
   no mean, so the light is moved and never lost; each is left out on its own
   once the pixels cannot hold it. A slot's lit part widens and lengthens as
   it is driven, but never closes on the next: the matrix between them is there at
   full white too, which gives up a hundredth or two of its light for it. On a display
   that can go brighter than that (`above`, of its white) the slots stay
   narrower and their contrast is greater: the light and the colour are the
   same, in brighter phosphor with darker matrix between. */
const float SLOTS = 2.5;            /* to a scanline of 224: a slot is about as tall as a triad is wide */
const float WIDEST = 0.76, TALLEST = 0.90;     /* the most of a slot that is lit: the matrix round it is there at any brightness */
const float DEPTH = 0.21;           /* how much of the bare mask's contrast is left at a viewer's distance */
const float GLOW_SHOWS = 2.0;       /* how much more of it, of DEPTH, is seen in the light the glass spreads */
mid3 slots(mid3 half_, float y, mid3 lit, float height, float row, float above)
{
    float fx = TRIADS / height, fy = SLOTS / row;
    mid3 drive = clamp(lit * mid(1.0 / (0.9 * min(above, 2.2))), mid(0.0), mid(1.0));
    mid3 wide = min(mid(0.30) + mid(0.70) * pow(drive, mid3(0.8)), mid(WIDEST)), tall = min(mid(0.70) + mid(0.30) * drive, mid(TALLEST));
    /* half_: the cosine of half the triads' angle here, for each gun (beam.frag). What the pixels cannot hold of it is not worked out. Every wave is a multiple of one of three angles: half the triads' (the
       guns' a sixth of a turn apart), so a sine and a cosine give them all. The others are half of each lit part's width and its
       height, whose sinc(n w) = sin(n PI w) / (n PI w) is a short polynomial in w w here, right to a part in four hundred */
    mid bar = mid(shows(fx)), bar2 = mid(shows(2.0 * fx)), end = mid(shows(length(vec2(0.5 * fx, fy)))), end3 = mid(shows(length(vec2(1.5 * fx, fy)))), bridge = mid(shows(2.0 * fy));
    if (max(bar, end) <= mid(0.0))
        return mid3(0.0);
    mid3 whole = mid(2.0) * half_ * half_ - mid(1.0), w = wide * wide;
    mid3 sum = mid(2.0) * bar * (mid(0.99632) + w * (mid(-1.59649) + w * mid(0.63870))) * whole;
    if (bar2 > mid(0.0))
        sum += mid(2.0) * bar2 * (mid(0.97487) + w * (mid(-6.12695) + w * (mid(10.31624) - w * mid(5.64699)))) * (mid(2.0) * whole * whole - mid(1.0));
    if (max(end, bridge) > mid(0.0)) {
        mid cy = mid(cos(2.0 * PI * y * fy));
        mid3 t = tall * tall;
        sum += mid(4.0) * (mid(0.96195) + t * (mid(-1.45790) + t * mid(0.50050))) * cy * (end * (mid(0.99994) + w * (mid(-0.41040) + w * mid(0.04782))) * half_
                                        + end3 * (mid(0.99685) + w * (mid(-3.64516) + w * (mid(3.78775) - w * mid(1.42280)))) * half_ * (mid(4.0) * half_ * half_ - mid(3.0)));
        sum += mid(2.0) * bridge * (mid(0.58398) + t * (mid(-3.73039) + t * (mid(5.38644) - t * mid(2.25894)))) * (mid(2.0) * cy * cy - mid(1.0));
    }
    return mid(DEPTH + 0.07 * min(above - 1.0, 2.0)) * sum;
}

/* the light of the picture on the tube at a point of it, `at` in pixels.
   reach: how many lines above and below are looked at. A constant, so that the loops are none in the program made of them */
mid3 tube(const int reach, vec2 at, vec4 view, float above)
{
    ivec2 rows = textureSize(high, 0);
    /* the raster as large as the supply has it now; the slots are the mask's, and stay */
    float count = u.f[1].z, pitch = view.w / count;     /* a scanline in pixels */
    int x = int(at.x * (float(rows.x) / view.z));       /* a window just made another size has the lines of the old one for a picture */
    vec4 column = texelFetch(high, ivec2(x, 0), 0);     /* what is the same all down it */
    float line = ((at.y - 0.5 * view.w) / (1.0 + column.a) + 0.5 * view.w) / pitch, middle = floor(line), d = line - middle - 0.5;
    int row = int(middle) + BEYOND;
    /* where the lines are too fine for the pixels, a plain smooth blend of them takes the beams' place */
    float beams = shows(1.0 / pitch);
    /* what the glass brings: smooth, so that the lines' own middles say it all the way between them */
    mid3 between = mid3(0.5 * d * (d - 1.0), 1.0 - d * d, 0.5 * d * (d + 1.0));       /* not read by an index worked out: a GPU takes long over that */
    mid3 lit = mid3(0.0), glow = mid3(0.0);
    for (int k = -reach; k <= reach; k++) {
        ivec2 texel = ivec2(x, clamp(row + k, 1, rows.y - 1));
        vec4 a = texelFetch(high, texel, 0), b = texelFetch(across, texel, 0), c = texelFetch(most, texel, 0);
        mid far = mid(d) - mid(k);
        lit += min(mid3(a.rgb) * exp(-far * far * mid3(b.rgb)), mid3(c.rgb));
        if (abs(k) < 2)
            glow += (k < 0 ? between.x : k > 0 ? between.z : between.y) * mid3(a.a, b.a, c.a);
    }
    if (beams < 1.0) {
        mid3 blend = mid3(0.0), room = mid(above) - glow;
        float samples = float(textureSize(phosphor, 0).x);
        for (int k = -1; k <= 1; k++) {
            float s = abs(d - float(k));
            mid3 e = mid3(textureLod(phosphor, vec2(along_line(at.x, view.z, samples), (clamp(middle + float(k), 0.0, count - 1.0) + 0.5) / float(textureSize(phosphor, 0).y)), 0.0).rgb);
            blend += one_share(e, room) * mid(s < 0.5 ? 0.75 - s * s : s < 1.5 ? 0.5 * (1.5 - s) * (1.5 - s) : 0.0);
        }
        lit = mix(blend, lit, mid(beams));
    }
    float row_ = view.w / 224.0;
    if (u.f[1].y <= 300.0)
        row_ = view.w / u.f[1].y;
    /* what the glass brings is seen by the phosphor it lands on, each gun's by its own; the matrix between takes it. It is dim, so
       it lights the middle of each slot alone, and nothing brighter beside it hides that */
    mid3 pattern = slots(mid3(column.rgb), at.y, lit + glow, view.w, row_, above);
    return clamp(lit * (mid(1.0) + pattern) + glow * max(mid(1.0) + mid(GLOW_SHOWS) * pattern, mid(0.0)), mid(0.0), mid(above));
}
/* white's spot is under half a line of 224: a line and a half off nothing of it is left. Finer lines overlap more */
mid3 tube(vec2 at, vec4 view, float above) { return u.f[1].z > 300.0 ? tube(3, at, view, above) : tube(1, at, view, above); }
