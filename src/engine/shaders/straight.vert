#version 450
#extension GL_GOOGLE_include_directive : require
/* straight: a side target of a draw list drawn into an image (6.16), resolved, copied into the image a texel for a
   texel, its colour taken back out of the share of the texel the list covers (straight alpha, as an image holds it).
   The whole target, which is the image's size. tc0: the side target */
#include "common.glsl"
void main()
{
    gl_Position = clip_at_target(corner(gl_VertexIndex) * u.f[0].xy);
}
