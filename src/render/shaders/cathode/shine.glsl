/* shine.glsl: what a light is worth on this display, for tube.frag and scan.frag */
/* what this display makes of the voltage of a light, and the voltage for it: a scanned picture must average, on it, to the
   steady one. One that has the guns' own curve makes the light itself */
mid3 shone(mid3 l)
{
    if (u.f[6].w < 0.5)
        return l;
    mid3 v = pow(l, mid3(1.0 / VIDEO_GAMMA));
    return mix(pow((v + mid(0.055)) / mid(1.055), mid3(2.4)), v / mid(12.92), lessThanEqual(v, mid3(0.04045)));
}
/* tube.frag's light as it is kept, 10 bits each: its root, of the brightest the window can show. A step of that is under a quarter of
   one of the window's 256 where they are finest, and it is half as much to read at every refresh as light itself would be */
mid3 packed(mid3 l, float above) { return sqrt(l / shone(mid3(above))); }
mid3 unpacked(vec3 kept, float above) { return mid3(kept) * mid3(kept) * shone(mid3(above)); }
mid3 to_shine(mid3 l)
{
    if (u.f[6].w < 0.5)
        return pow(l, mid3(1.0 / VIDEO_GAMMA));
    return mix(mid(1.055) * pow(l, mid3(1.0 / 2.4)) - mid(0.055), l * mid(12.92), lessThanEqual(l, mid3(0.0031308)));
}
