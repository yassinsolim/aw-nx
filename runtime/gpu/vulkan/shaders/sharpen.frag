#version 450
// The frame's way to the window with sharpening (sharpen.cpp): FidelityFX
// Super Resolution 1.0's RCAS (robust contrast adaptive sharpening), FsrRcasF
// of https://github.com/GPUOpen-Effects/FidelityFX-FSR (ffx-fsr/ffx_fsr1.h),
// written out without its portability macros. Its five taps are a window
// pixel apart and read through the linear sampler, so over a frame smaller
// than its place in the window it sharpens the linear picture; where the two
// are one size the taps are the texels themselves, as published.
//
// Copyright (c) 2021 Advanced Micro Devices, Inc. All rights reserved.
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
// The above copyright notice and this permission notice shall be included in
// all copies or substantial portions of the Software.
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT.  IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN
// THE SOFTWARE.

precision mediump float;
precision highp int;

layout(push_constant) uniform Push
{
    highp vec4 place;    // the frame's left and top in the window, and one over its width and height there
    highp vec4 params;   // the sharpening, 0 to 1; 1 for the edge smoothing below in its place; the rest unused
} push;
layout(set = 0, binding = 0) uniform mediump sampler2D frame;
layout(location = 0) out vec4 colour;

// This is set at the limit of providing unnatural results for sharpening.
const float kLimit = 0.25 - (1.0 / 16.0);

// Edge smoothing (MW2_FXAA, sharpen.cpp), for a title that draws its frame
// with no multisampling: fast approximate anti-aliasing as Timothy Lottes
// described it (FXAA, NVIDIA 2009-2011), in its small form -- the luma of
// four corners a frame texel away finds an edge and its direction, and two
// and then four taps along it blend across the step; the four-tap blend is
// kept unless it leaves the neighbourhood's range of luma. Its taps are in
// the frame's texels, whatever size it is drawn at in the window.
const float kEdgeThreshold = 1.0 / 8.0;
const float kEdgeThresholdMin = 1.0 / 24.0;
const float kReduceMul = 1.0 / 8.0;
const float kReduceMin = 1.0 / 128.0;
const float kSpanMax = 8.0;

float Luma(vec3 rgb) { return dot(rgb, vec3(0.299, 0.587, 0.114)); }

vec3 Smoothed(highp vec2 at)
{
    highp vec2 texel = 1.0 / vec2(textureSize(frame, 0));
    vec3 nw = textureLod(frame, at + vec2(-1.0, -1.0) * texel, 0.0).rgb;
    vec3 ne = textureLod(frame, at + vec2(1.0, -1.0) * texel, 0.0).rgb;
    vec3 sw = textureLod(frame, at + vec2(-1.0, 1.0) * texel, 0.0).rgb;
    vec3 se = textureLod(frame, at + vec2(1.0, 1.0) * texel, 0.0).rgb;
    vec3 m = textureLod(frame, at, 0.0).rgb;
    float lumaNw = Luma(nw), lumaNe = Luma(ne), lumaSw = Luma(sw), lumaSe = Luma(se), lumaM = Luma(m);
    float lumaMin = min(lumaM, min(min(lumaNw, lumaNe), min(lumaSw, lumaSe)));
    float lumaMax = max(lumaM, max(max(lumaNw, lumaNe), max(lumaSw, lumaSe)));
    // No edge worth the taps: most of the frame stops here.
    if (lumaMax - lumaMin < max(kEdgeThresholdMin, lumaMax * kEdgeThreshold)) return m;

    // Across the gradient: along the edge.
    highp vec2 direction = vec2(-((lumaNw + lumaNe) - (lumaSw + lumaSe)), (lumaNw + lumaSw) - (lumaNe + lumaSe));
    float reduce = max((lumaNw + lumaNe + lumaSw + lumaSe) * (0.25 * kReduceMul), kReduceMin);
    float scale = 1.0 / (min(abs(direction.x), abs(direction.y)) + reduce);
    direction = clamp(direction * scale, vec2(-kSpanMax), vec2(kSpanMax)) * texel;

    vec3 two = 0.5 * (textureLod(frame, at + direction * (1.0 / 3.0 - 0.5), 0.0).rgb +
                      textureLod(frame, at + direction * (2.0 / 3.0 - 0.5), 0.0).rgb);
    vec3 four = two * 0.5 + 0.25 * (textureLod(frame, at + direction * -0.5, 0.0).rgb +
                                    textureLod(frame, at + direction * 0.5, 0.0).rgb);
    float lumaFour = Luma(four);
    return (lumaFour < lumaMin || lumaFour > lumaMax) ? two : four;
}

void main()
{
    //    b
    //  d e f
    //    h
    highp vec2 pixel = push.place.zw;
    highp vec2 at = (gl_FragCoord.xy - push.place.xy) * pixel;
    if (push.params.y > 0.5)
    {
        colour = vec4(Smoothed(at), 1.0);
        return;
    }
    vec3 b = textureLod(frame, at + vec2(0.0, -pixel.y), 0.0).rgb;
    vec3 d = textureLod(frame, at + vec2(-pixel.x, 0.0), 0.0).rgb;
    vec3 e = textureLod(frame, at, 0.0).rgb;
    vec3 f = textureLod(frame, at + vec2(pixel.x, 0.0), 0.0).rgb;
    vec3 h = textureLod(frame, at + vec2(0.0, pixel.y), 0.0).rgb;

    // Min and max of ring.
    vec3 mn4 = min(min(b, d), min(f, h));
    vec3 mx4 = max(max(b, d), max(f, h));
    // Limiters.
    vec3 hitMin = min(mn4, e) / (4.0 * mx4);
    vec3 hitMax = (1.0 - max(mx4, e)) / (4.0 * mn4 - 4.0);
    vec3 lobeRGB = max(-hitMin, hitMax);
    // The published sharpness is in stops of reduction, 0 the most: none at
    // the player's most, two towards the least.
    float lobe = max(-kLimit, min(max(lobeRGB.r, max(lobeRGB.g, lobeRGB.b)), 0.0)) * exp2(-2.0 * (1.0 - push.params.x));
    colour = vec4((lobe * (b + d + h + f) + e) / (4.0 * lobe + 1.0), 1.0);
}
