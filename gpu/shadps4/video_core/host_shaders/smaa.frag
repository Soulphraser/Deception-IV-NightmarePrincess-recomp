// SPDX-License-Identifier: GPL-2.0-or-later
// deception: SMAA 1x (Jimenez et al., Enhanced Subpixel Morphological Antialiasing, SMAA.hlsl
// under MIT in host_shaders/smaa/) over the game's picture at its own size, before it is scaled
// to the window (key anti_aliasing=smaa). One source, three passes (SMAA_PASS):
//   0: luma edges of the game's picture into an RG8 image (cleared; pixels with no edge discard),
//   1: blending weights from the edges and SMAA's area and search textures into an RGBA8 image,
//   2: the game's picture blended with its neighbours by those weights, written in linear light
//      (or PQ with HDR) into a float image the post process pass then reads, as FXAA's.
// The vertex part of each pass (texel offsets) is computed here, from the full-screen triangle's uv.

#version 450
#extension GL_GOOGLE_include_directive : require

layout (location = 0) in vec2 uv;
layout (location = 0) out vec4 color;

layout (binding = 0) uniform sampler2D tex0; // 0, 2: the game's picture; 1: edges
layout (binding = 1) uniform sampler2D tex1; // 1: area texture; 2: blending weights
layout (binding = 2) uniform sampler2D tex2; // 1: search texture (point sampled)

layout (push_constant) uniform settings {
    vec4 rt_metrics; // 1/width, 1/height, width, height
    uint hdr;
    uint srgb_input;
} fx;

#define SMAA_RT_METRICS fx.rt_metrics
#define SMAA_GLSL_4
#define SMAA_PRESET_ULTRA // long, nearly upright edges (railings) have steps of 30 pixels and more
#include "smaa/SMAA.hlsl"

// post_process.frag's: sRGB-encoded 10-bit input sampled through a UNORM view.
vec3 degamma(vec3 rgb) {
    const float cutoff = 0.0031308, a = 1.055, b = 0.055, d = 12.92;
    return mix(pow(max(rgb + b, 0.0) / a, vec3(2.4)), rgb / d, lessThan(rgb, vec3(d * cutoff)));
}

#if SMAA_PASS == 0
// SMAALumaEdgeDetectionPS on perceptual luma: sRGB-encoded input as it is, linear SDR taken to a
// gamma 2 space, PQ as it is.
float luma_at(vec2 at) {
    float l = dot(textureLod(tex0, at, 0.0).rgb, vec3(0.2126, 0.7152, 0.0722));
    return fx.hdr != 0u || fx.srgb_input != 0u ? l : sqrt(max(l, 0.0));
}
void main() {
    vec4 offset[3];
    SMAAEdgeDetectionVS(uv, offset);
    const float l = luma_at(uv);
    const float l_left = luma_at(offset[0].xy), l_top = luma_at(offset[0].zw);
    vec4 delta;
    delta.xy = abs(l - vec2(l_left, l_top));
    vec2 edges = step(SMAA_THRESHOLD, delta.xy);
    if (dot(edges, vec2(1.0)) == 0.0) discard;
    delta.zw = abs(l - vec2(luma_at(offset[1].xy), luma_at(offset[1].zw)));
    vec2 max_delta = max(delta.xy, delta.zw);
    delta.zw = abs(vec2(l_left, l_top) - vec2(luma_at(offset[2].xy), luma_at(offset[2].zw)));
    max_delta = max(max_delta.xy, delta.zw);
    const float final_delta = max(max_delta.x, max_delta.y);
    edges.xy *= step(final_delta, SMAA_LOCAL_CONTRAST_ADAPTATION_FACTOR * delta.xy);
    color = vec4(edges, 0.0, 0.0);
}
#elif SMAA_PASS == 1
void main() {
    vec2 pixcoord;
    vec4 offset[3];
    SMAABlendingWeightCalculationVS(uv, pixcoord, offset);
    color = SMAABlendingWeightCalculationPS(uv, pixcoord, offset, tex0, tex1, tex2, vec4(0.0));
}
#else
void main() {
    vec4 offset;
    SMAANeighborhoodBlendingVS(uv, offset);
    vec4 c = SMAANeighborhoodBlendingPS(uv, offset, tex0, tex1);
    if (fx.srgb_input != 0u && fx.hdr == 0u) c.rgb = degamma(c.rgb);
    color = vec4(c.rgb, 1.0);
}
#endif
