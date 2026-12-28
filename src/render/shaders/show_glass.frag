#version 450
#extension GL_GOOGLE_include_directive : require
#include "tube.glsl"
layout(binding = 2) uniform sampler2D from;
layout(binding = 11) uniform sampler2D near;

/* One axis of a Gaussian, f[3].x its width. f[3].y: 0 along the lines, 1 down
   them; f[3].z 1 on the last pass, which adds the near spread to the
   far, or 2 where the near one comes from the dots themselves (show_tube).
   Near: light scattered in the phosphor powder and its aluminium backing.
   Far: light the faceplate's front reflects back at the phosphor, out to
   about 1.75 thicknesses of glass (a 12 mm face on a 480 mm picture: 0.04). */

void main()
{
    ivec2 size = textureSize(from, 0);
    bool down = u.f[3].y > 0.5;
    vec2 at = gl_FragCoord.xy / u.f[0].xy * vec2(size);
    float shape = u.f[7].z / u.f[7].w;
    float texel = down ? 1.0 / float(size.y) : shape / float(size.x);
    float wide = u.f[3].x / texel, stride = max(1.0, ceil(wide * 3.0 / 12.0));
    float middle = down ? at.y : at.x, weight = 0.0;
    int across = int(down ? at.x : at.y), end = (down ? size.y : size.x) - 1;
    vec3 sum = vec3(0.0);
    for (int k = -12; k <= 12; k++) {
        float place = floor(middle) + float(k) * stride, d = (place + 0.5 - middle) / wide;
        int n = clamp(int(place), 0, end);
        vec3 c = texelFetch(from, down ? ivec2(across, n) : ivec2(n, across), 0).rgb;
        float w = exp(-0.5 * d * d);
        sum += w * c;
        weight += w;
    }
    sum /= weight;
    if (u.f[3].z > 1.5)
        sum = FAR * sum;
    else if (u.f[3].z > 0.5)
        sum = FAR * sum + NEAR * texelFetch(near, ivec2(gl_FragCoord.xy), 0).rgb;
    result = vec4(sum, 1.0);
}
