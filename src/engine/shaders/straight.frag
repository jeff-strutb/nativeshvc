#version 450
#extension GL_GOOGLE_include_directive : require
#include "common.glsl"
layout(location = 0) out vec4 o;
void main()
{
    /* resolved: its alpha how much of the texel the list covers, its colour that much of the list's */
    vec4 t = texelFetch(tc0, ivec2(gl_FragCoord.xy), 0);
    o = t.a > 0.0 ? vec4(t.rgb / t.a, t.a) : vec4(0.0);
}
