#version 450
layout(std140, binding = 0) uniform D { vec4 f[8]; ivec4 i[8]; } u;
layout(location = 0) out vec4 result;
layout(binding = 2) uniform sampler2D shown;    /* alpha: which layer each dot shows, in eighths */

/* For a picture shader that asks what lies behind each dot (compose.c eng_scene_behind). Covers the dots that show layer i[0].x (from 1): its stencil then keeps the layer from them, and the scene drawn
   again is what lies behind each dot. */
void main()
{
    if (int(texelFetch(shown, ivec2(gl_FragCoord.xy), 0).a * 8.0 + 0.5) != u.i[0].x)
        discard;
    result = vec4(0.0);
}
