#version 450
#extension GL_GOOGLE_include_directive : require
#include "cathode.glsl"
layout(binding = 2) uniform sampler2D over;         /* what the game lays over the picture, premultiplied, ten rows to a line; or for the second, */
layout(binding = 3) uniform sampler2D laid;         /* the first's own, filtered */
layout(binding = 4) uniform sampler2D over_;        /* and filtered */
layout(binding = 11) uniform sampler2D drive;       /* the light of each dot, or sample (dots.frag, video.frag) */

/* What a game lays over the picture, its buttons say, is finer than the picture's dots, and none of its trap's business. It is
   put over what the trap leaves, on the tube's raster; where the lines are a texel a dot they stay so, and the beam takes the
   raster's only near what lies over them (gun.frag). f[3].x says which:
   0     the raster's light, and in alpha how much lies over it
   1     a texel a dot: whether the beam reaches any of it from there */
void main()
{
    ivec2 p = ivec2(gl_FragCoord.xy);
    if (u.f[3].x > 0.5) {
        vec2 size = vec2(textureSize(laid, 0));
        float along = gl_FragCoord.x * size.x / u.f[0].x, any = 0.0;
        for (int k = -18; k < 18; k++)
            any += textureLod(laid, vec2(clamp((along + 2.0 * float(k) + 1.0) / size.x, 0.5 / size.x, 1.0 - 0.5 / size.x), gl_FragCoord.y / size.y), 0.0).a;
        result = vec4(any > 0.0 ? 1.0 : 0.0);
        return;
    }
    vec3 e = texelFetch(drive, ivec2(int(gl_FragCoord.x * float(textureSize(drive, 0).x) / u.f[0].x), p.y), 0).rgb, v = vec3(0.0), sum = vec3(0.0);
    int rows = textureSize(over, 0).y / int(u.f[0].y);
    float most = 0.0, some = 0.0;
    vec2 size = vec2(textureSize(over_, 0));
    for (int k = 0; k < rows; k += 2)       /* two rows a read */
        some += textureLod(over_, vec2(gl_FragCoord.x, float(p.y * rows + k + 1)) / size, 0.0).a;
    if (some <= 0.0) {
        result = vec4(e, 0.0);              /* nothing does, as nearly everywhere */
        return;
    }
    for (int k = 0; k < rows; k++) {
        vec4 o = texelFetch(over, ivec2(p.x, p.y * rows + k), 0);
        if (o.a > 0.0) {
            if (most == 0.0)
                v = to_voltage(e);
            most = max(most, o.a);
            sum += to_light(v * (1.0 - o.a) + o.rgb);
        } else {
            sum += e;
        }
    }
    result = vec4(sum / float(rows), most);
}
