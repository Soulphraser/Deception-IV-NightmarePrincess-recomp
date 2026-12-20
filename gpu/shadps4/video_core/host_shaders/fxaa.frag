// SPDX-License-Identifier: GPL-2.0-or-later
// deception: FXAA 3.11 quality (after Timothy Lottes' public-domain NVIDIA FXAA 3.11, quality
// preset 29's search steps) over the game's picture at its own size, before it is scaled to the
// window (key anti_aliasing). Writes linear light (or PQ with HDR) into a float image the post
// process pass then reads, so that pass sees no sRGB-encoded input.

#version 450

layout (location = 0) in vec2 uv;
layout (location = 0) out vec4 color;

layout (binding = 0) uniform sampler2D texSampler;

layout (push_constant) uniform settings {
    bool hdr;
    bool srgb_input;
} fx;

const float subpix_amount = 0.75;    ///< FXAA_QUALITY__SUBPIX: sub-pixel aliasing removal
const float edge_threshold = 0.166;  ///< FXAA_QUALITY__EDGE_THRESHOLD
const float edge_threshold_min = 0.0833; ///< FXAA_QUALITY__EDGE_THRESHOLD_MIN
const int kSteps = 8;
const float steps[kSteps] = float[](1.0, 1.5, 2.0, 2.0, 2.0, 2.0, 4.0, 8.0);

// post_process.frag's: sRGB-encoded 10-bit input sampled through a UNORM view.
vec3 degamma(vec3 rgb) {
    const float cutoff = 0.0031308, a = 1.055, b = 0.055, d = 12.92;
    return mix(pow(max(rgb + b, 0.0) / a, vec3(2.4)), rgb / d, lessThan(rgb, vec3(d * cutoff)));
}

vec3 rgb_at(vec2 at) {
    vec3 c = textureLod(texSampler, at, 0.0).rgb;
    return fx.srgb_input && !fx.hdr ? degamma(c) : c;
}

// Perceptual luma: PQ already is; linear SDR is taken to a gamma 2 space.
float luma(vec3 c) {
    float l = dot(c, vec3(0.299, 0.587, 0.114));
    return fx.hdr ? l : sqrt(max(l, 0.0));
}

float luma_at(vec2 at) {
    return luma(rgb_at(at));
}

void main() {
    const vec2 rcp_frame = 1.0 / vec2(textureSize(texSampler, 0));
    vec2 pos_m = uv;
    const vec3 rgb_m = rgb_at(pos_m);
    float luma_m = luma(rgb_m);
    float luma_s = luma_at(pos_m + vec2(0.0, 1.0) * rcp_frame);
    float luma_e = luma_at(pos_m + vec2(1.0, 0.0) * rcp_frame);
    float luma_n = luma_at(pos_m + vec2(0.0, -1.0) * rcp_frame);
    float luma_w = luma_at(pos_m + vec2(-1.0, 0.0) * rcp_frame);

    float range_max = max(max(luma_n, luma_w), max(luma_e, max(luma_s, luma_m)));
    float range_min = min(min(luma_n, luma_w), min(luma_e, min(luma_s, luma_m)));
    float range = range_max - range_min;
    if (range < max(edge_threshold_min, range_max * edge_threshold)) {
        color = vec4(rgb_m, 1.0);
        return;
    }

    float luma_nw = luma_at(pos_m + vec2(-1.0, -1.0) * rcp_frame);
    float luma_se = luma_at(pos_m + vec2(1.0, 1.0) * rcp_frame);
    float luma_ne = luma_at(pos_m + vec2(1.0, -1.0) * rcp_frame);
    float luma_sw = luma_at(pos_m + vec2(-1.0, 1.0) * rcp_frame);

    float luma_ns = luma_n + luma_s;
    float luma_we = luma_w + luma_e;
    float subpix_rcp_range = 1.0 / range;
    float subpix_nswe = luma_ns + luma_we;
    float edge_horz1 = -2.0 * luma_m + luma_ns;
    float edge_vert1 = -2.0 * luma_m + luma_we;
    float luma_nese = luma_ne + luma_se;
    float luma_nwne = luma_nw + luma_ne;
    float edge_horz2 = -2.0 * luma_e + luma_nese;
    float edge_vert2 = -2.0 * luma_n + luma_nwne;
    float luma_nwsw = luma_nw + luma_sw;
    float luma_swse = luma_sw + luma_se;
    float edge_horz4 = abs(edge_horz1) * 2.0 + abs(edge_horz2);
    float edge_vert4 = abs(edge_vert1) * 2.0 + abs(edge_vert2);
    float edge_horz3 = -2.0 * luma_w + luma_nwsw;
    float edge_vert3 = -2.0 * luma_s + luma_swse;
    float edge_horz = abs(edge_horz3) + edge_horz4;
    float edge_vert = abs(edge_vert3) + edge_vert4;

    float subpix_nwswnese = luma_nwsw + luma_nese;
    float length_sign = rcp_frame.x;
    bool horz_span = edge_horz >= edge_vert;
    float subpix_a = subpix_nswe * 2.0 + subpix_nwswnese;
    if (!horz_span) {
        luma_n = luma_w;
        luma_s = luma_e;
    } else {
        length_sign = rcp_frame.y;
    }
    float subpix_b = subpix_a * (1.0 / 12.0) - luma_m;

    float gradient_n = luma_n - luma_m;
    float gradient_s = luma_s - luma_m;
    float luma_nn = luma_n + luma_m;
    float luma_ss = luma_s + luma_m;
    bool pair_n = abs(gradient_n) >= abs(gradient_s);
    float gradient = max(abs(gradient_n), abs(gradient_s));
    if (pair_n) length_sign = -length_sign;
    float subpix_c = clamp(abs(subpix_b) * subpix_rcp_range, 0.0, 1.0);

    vec2 pos_b = pos_m;
    vec2 off_np = horz_span ? vec2(rcp_frame.x, 0.0) : vec2(0.0, rcp_frame.y);
    if (!horz_span) pos_b.x += length_sign * 0.5;
    if (horz_span) pos_b.y += length_sign * 0.5;

    vec2 pos_n = pos_b - off_np * steps[0];
    vec2 pos_p = pos_b + off_np * steps[0];
    float subpix_d = -2.0 * subpix_c + 3.0;
    float subpix_e = subpix_c * subpix_c;
    if (!pair_n) luma_nn = luma_ss;
    float gradient_scaled = gradient * 0.25;
    float luma_mm = luma_m - luma_nn * 0.5;
    float subpix_f = subpix_d * subpix_e;
    bool luma_mm_lt_zero = luma_mm < 0.0;

    float luma_end_n = luma_at(pos_n) - luma_nn * 0.5;
    float luma_end_p = luma_at(pos_p) - luma_nn * 0.5;
    bool done_n = abs(luma_end_n) >= gradient_scaled;
    bool done_p = abs(luma_end_p) >= gradient_scaled;
    for (int i = 1; i < kSteps && !(done_n && done_p); ++i) {
        if (!done_n) {
            pos_n -= off_np * steps[i];
            luma_end_n = luma_at(pos_n) - luma_nn * 0.5;
            done_n = abs(luma_end_n) >= gradient_scaled;
        }
        if (!done_p) {
            pos_p += off_np * steps[i];
            luma_end_p = luma_at(pos_p) - luma_nn * 0.5;
            done_p = abs(luma_end_p) >= gradient_scaled;
        }
    }

    float dst_n = horz_span ? pos_m.x - pos_n.x : pos_m.y - pos_n.y;
    float dst_p = horz_span ? pos_p.x - pos_m.x : pos_p.y - pos_m.y;
    bool good_span_n = (luma_end_n < 0.0) != luma_mm_lt_zero;
    bool good_span_p = (luma_end_p < 0.0) != luma_mm_lt_zero;
    float span_length = dst_p + dst_n;
    bool direction_n = dst_n < dst_p;
    float dst = min(dst_n, dst_p);
    bool good_span = direction_n ? good_span_n : good_span_p;
    float subpix_g = subpix_f * subpix_f;
    float pixel_offset = dst * (-1.0 / max(span_length, 1e-8)) + 0.5;
    float subpix_h = subpix_g * subpix_amount;
    float pixel_offset_good = good_span ? pixel_offset : 0.0;
    float pixel_offset_subpix = max(pixel_offset_good, subpix_h);
    if (!horz_span) pos_m.x += pixel_offset_subpix * length_sign;
    if (horz_span) pos_m.y += pixel_offset_subpix * length_sign;
    color = vec4(rgb_at(pos_m), 1.0);
}
