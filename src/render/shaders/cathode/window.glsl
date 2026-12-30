/* window.glsl: how the last of Cathode's programs, screen.frag and scan.frag, write the window */
layout(binding = 2) uniform sampler2D picture;

/* A voltage as the window takes it. f[6].z 0: as it is, on past 1 for light
   above white; 1: as light, sRGB's own curve undone and 1 made f[6].y (scRGB,
   where Windows puts everything else's white, and Metal has no part in it); 2: a
   test's, dimmed by f[6].y until the brightest light there can be fits a window
   that has none above white. */
mid3 as_window(mid3 v)
{
#ifndef HALVES
    if (u.f[6].z > 0.5 && u.f[6].z < 1.5)
        return u.f[6].y * mix(pow((v + 0.055) / 1.055, vec3(2.4)), v / 12.92, lessThanEqual(v, vec3(0.04045)));
#endif
    return v * mid(u.f[6].z > 1.5 ? u.f[6].y : 1.0);
}

/* the window's pixel upright, and where in the picture it is; 0 where it is round the tube: what the game or the player has there, as it is */
bool in_tube(out vec2 window, out vec2 at)
{
    window = upright(gl_FragCoord.xy, u.i[6].z);
    at = window - u.f[7].xy;
    if (any(lessThan(at, vec2(0.0))) || any(greaterThanEqual(at, u.f[7].zw))) {
        result = vec4(vec3(as_window(mid3(texelFetch(picture, ivec2(as_drawn(window, u.i[6].w)), 0).rgb))), 1.0);
        return false;
    }
    return true;
}
/* the window's 256 steps, blended by half of one so a slow glow has no edges; black is left black */
void show(vec2 window, mid3 shown)
{
    float grain = fract(52.9829189 * fract(dot(floor(window), vec2(0.06711056, 0.00583715)))) - 0.5;
    result = vec4(vec3(as_window(shown + mid(grain / 255.0) * clamp(shown * mid(62.5) - mid(0.25), mid(0.0), mid(1.0)))), 1.0);
}
