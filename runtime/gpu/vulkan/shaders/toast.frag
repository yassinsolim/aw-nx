#version 450
// The achievement popup's picture over its place in the window
// (toast_draw.cpp): the picture's own alpha, times how far it has faded in.
// The picture is drawn at its own size, or smaller where the window's picture
// is narrower than it; linear between its pixels either way.
layout(set = 0, binding = 0) uniform mediump sampler2D picture;
layout(push_constant) uniform Push
{
    vec4 place;   // its corners in the window: from x, from y, to x, to y
    vec4 shown;   // x: the fade, 0 to 1
} push;
layout(location = 0) out mediump vec4 colour;

void main()
{
    vec2 at = (gl_FragCoord.xy - push.place.xy) / (push.place.zw - push.place.xy);
    mediump vec4 c = texture(picture, at);
    colour = vec4(c.rgb, c.a * push.shown.x);
}
