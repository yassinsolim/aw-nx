#version 450
// The finished frame drawn into the window's own image through the display's
// colour table (window_table.h): a texel a pixel. Where the table is a smooth
// curve (colour_curve.h) each channel goes through its polynomial, whose terms
// are the first entries; else its byte is looked up, and what is written is,
// to the bit, what display_table.comp's pass writes.
layout(constant_id = 0) const bool kCurve = false;
layout(set = 0, binding = 0) uniform sampler2D frame;
layout(set = 0, binding = 1, std140) uniform Table { vec4 entries[256]; } table;
layout(location = 0) out vec4 colour;

void main()
{
    const vec4 texel = texelFetch(frame, ivec2(gl_FragCoord.xy), 0);
    if (kCurve)
    {
        const vec3 s = sqrt(texel.rgb);
        vec3 sum = table.entries[4].rgb;
        sum = sum * s + table.entries[3].rgb;
        sum = sum * s + table.entries[2].rgb;
        sum = sum * s + table.entries[1].rgb;
        colour = vec4(sum * s + table.entries[0].rgb, texel.a);
        return;
    }
    const uvec3 at = uvec3(texel.rgb * 255.0 + 0.5);
    colour = vec4(table.entries[at.r].r, table.entries[at.g].g, table.entries[at.b].b, texel.a);
}
