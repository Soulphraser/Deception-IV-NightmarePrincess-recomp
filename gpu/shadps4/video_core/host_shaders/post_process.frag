// SPDX-FileCopyrightText: Copyright 2024 shadPS4 Emulator Project
// SPDX-License-Identifier: GPL-2.0-or-later

#version 450

layout (location = 0) in vec2 uv;
layout (location = 0) out vec4 color;

layout (binding = 0) uniform sampler2D texSampler;

layout (push_constant) uniform settings {
    float gamma;
    bool hdr;
    bool srgb_input;
    bool easu; ///< deception: AMD FSR 1 EASU when the picture is enlarged (key upscaling)
    float brightness; ///< deception: 1 the game's (keys brightness, contrast, saturation)
    float contrast;
    float saturation;
} pp;

const float cutoff = 0.0031308, a = 1.055, b = 0.055, d = 12.92;
vec3 gamma(vec3 rgb) {
    return mix(
        a * pow(rgb, vec3(1.0 / (2.4 + 1.0 - pp.gamma))) - b,
        d * rgb / pp.gamma,
        lessThan(rgb, vec3(cutoff))
    );
}

// deception: the player's picture settings on the encoded (sRGB) picture. Brightness bends the
// curve, so black stays black and white stays white; contrast turns around middle grey; saturation
// mixes with the pixel's own grey. All at 1 leave the picture as it is. Not used with HDR.
vec3 adjust(vec3 c) {
    if (pp.brightness == 1.0 && pp.contrast == 1.0 && pp.saturation == 1.0) return c;
    c = pow(clamp(c, 0.0, 1.0), vec3(1.0 / pp.brightness));
    c = (c - 0.5) * pp.contrast + 0.5;
    c = mix(vec3(dot(c, vec3(0.2126, 0.7152, 0.0722))), c, pp.saturation);
    return clamp(c, 0.0, 1.0);
}

// Exact inverse of gamma() at unit gamma, for buffers that are sRGB encoded but must be sampled
// through a UNORM view because Vulkan has no sRGB variant of the 10-bit format.
vec3 degamma(vec3 rgb) {
    return mix(
        pow(max(rgb + b, 0.0) / a, vec3(2.4)),
        rgb / d,
        lessThan(rgb, vec3(d * cutoff))
    );
}

vec4 fetch(vec2 at) {
    vec4 c = texture(texSampler, at);
    if (pp.srgb_input && !pp.hdr) c.rgb = degamma(c.rgb);
    return c;
}

// deception: AMD FidelityFX FSR 1 EASU (edge-adaptive spatial upsampling), after FsrEasuF in
// ffx_fsr1.h (Copyright (c) 2021 Advanced Micro Devices, Inc., MIT). 12 texels around the pixel
// are weighed by a Lanczos-like kernel stretched along the local edge, so edges stay sharp
// without stair steps, and the result is clamped to the nearest 2x2 texels (no ringing). EASU
// wants perceptually encoded input: SDR taps are taken to a gamma 2 space (sqrt) and back, PQ (HDR)
// already is one.
vec3 easu_in(ivec2 p) {
    ivec2 size = textureSize(texSampler, 0);
    vec3 c = fetch((vec2(clamp(p, ivec2(0), size - 1)) + 0.5) / vec2(size)).rgb;
    return pp.hdr ? c : sqrt(max(c, vec3(0.0)));
}

// One of the four bilinear corners: direction and edge length from its cross of 5 lumas.
void easu_set(inout vec2 dir, inout float len, float w, float la, float lb, float lc, float ld, float le) {
    float dc = ld - lc, cb = lc - lb;
    float len_x = max(abs(dc), abs(cb));
    float dir_x = ld - lb;
    len_x = len_x > 1e-5 ? clamp(abs(dir_x) / len_x, 0.0, 1.0) : 0.0;
    len_x *= len_x;
    float ec = le - lc, ca = lc - la;
    float len_y = max(abs(ec), abs(ca));
    float dir_y = le - la;
    len_y = len_y > 1e-5 ? clamp(abs(dir_y) / len_y, 0.0, 1.0) : 0.0;
    len_y *= len_y;
    dir += vec2(dir_x, dir_y) * w;
    len += (len_x + len_y) * w;
}

void easu_tap(inout vec3 acc, inout float acc_w, vec2 off, vec2 dir, vec2 len2, float lob, float clp,
              vec3 c) {
    vec2 v = vec2(off.x * dir.x + off.y * dir.y, off.x * -dir.y + off.y * dir.x) * len2;
    float d2 = min(dot(v, v), clp);
    float wb = 2.0 / 5.0 * d2 - 1.0;
    float wa = lob * d2 - 1.0;
    wb *= wb;
    wa *= wa;
    wb = 25.0 / 16.0 * wb - (25.0 / 16.0 - 1.0);
    float w = wb * wa;
    acc += c * w;
    acc_w += w;
}

vec3 easu(vec2 at) {
    vec2 pp_ = at * vec2(textureSize(texSampler, 0)) - 0.5;
    vec2 fp = floor(pp_);
    pp_ -= fp;
    ivec2 i = ivec2(fp);
    //    b c
    //  e f g h
    //  i j k l
    //    n o
    vec3 b = easu_in(i + ivec2(0, -1)), c = easu_in(i + ivec2(1, -1));
    vec3 e = easu_in(i + ivec2(-1, 0)), f = easu_in(i), g = easu_in(i + ivec2(1, 0)), h = easu_in(i + ivec2(2, 0));
    vec3 ii = easu_in(i + ivec2(-1, 1)), j = easu_in(i + ivec2(0, 1)), k = easu_in(i + ivec2(1, 1)),
         l = easu_in(i + ivec2(2, 1));
    vec3 n = easu_in(i + ivec2(0, 2)), o = easu_in(i + ivec2(1, 2));
    // FSR's luma times 2.
    const vec3 lw = vec3(0.5, 1.0, 0.5);
    float bl = dot(b, lw), cl = dot(c, lw), el = dot(e, lw), fl = dot(f, lw), gl = dot(g, lw),
          hl = dot(h, lw), il = dot(ii, lw), jl = dot(j, lw), kl = dot(k, lw), ll = dot(l, lw),
          nl = dot(n, lw), ol = dot(o, lw);
    vec2 dir = vec2(0.0);
    float len = 0.0;
    easu_set(dir, len, (1.0 - pp_.x) * (1.0 - pp_.y), bl, el, fl, gl, jl);
    easu_set(dir, len, pp_.x * (1.0 - pp_.y), cl, fl, gl, hl, kl);
    easu_set(dir, len, (1.0 - pp_.x) * pp_.y, fl, il, jl, kl, nl);
    easu_set(dir, len, pp_.x * pp_.y, gl, jl, kl, ll, ol);
    float dir_r = dot(dir, dir);
    bool zero = dir_r < 1.0 / 32768.0;
    dir_r = zero ? 1.0 : inversesqrt(dir_r);
    dir = zero ? vec2(1.0, 0.0) : dir * dir_r;
    len = len * 0.5;
    len *= len;
    float stretch = dot(dir, dir) / max(abs(dir.x), abs(dir.y));
    vec2 len2 = vec2(1.0 + (stretch - 1.0) * len, 1.0 - 0.5 * len);
    float lob = 0.5 + ((1.0 / 4.0 - 0.04) - 0.5) * len;
    float clp = 1.0 / lob;
    vec3 mn = min(min(f, g), min(j, k));
    vec3 mx = max(max(f, g), max(j, k));
    vec3 acc = vec3(0.0);
    float acc_w = 0.0;
    easu_tap(acc, acc_w, vec2(0.0, -1.0) - pp_, dir, len2, lob, clp, b);
    easu_tap(acc, acc_w, vec2(1.0, -1.0) - pp_, dir, len2, lob, clp, c);
    easu_tap(acc, acc_w, vec2(-1.0, 1.0) - pp_, dir, len2, lob, clp, ii);
    easu_tap(acc, acc_w, vec2(0.0, 1.0) - pp_, dir, len2, lob, clp, j);
    easu_tap(acc, acc_w, vec2(0.0, 0.0) - pp_, dir, len2, lob, clp, f);
    easu_tap(acc, acc_w, vec2(-1.0, 0.0) - pp_, dir, len2, lob, clp, e);
    easu_tap(acc, acc_w, vec2(1.0, 1.0) - pp_, dir, len2, lob, clp, k);
    easu_tap(acc, acc_w, vec2(2.0, 1.0) - pp_, dir, len2, lob, clp, l);
    easu_tap(acc, acc_w, vec2(2.0, 0.0) - pp_, dir, len2, lob, clp, h);
    easu_tap(acc, acc_w, vec2(1.0, 0.0) - pp_, dir, len2, lob, clp, g);
    easu_tap(acc, acc_w, vec2(1.0, 2.0) - pp_, dir, len2, lob, clp, o);
    easu_tap(acc, acc_w, vec2(0.0, 2.0) - pp_, dir, len2, lob, clp, n);
    vec3 result = clamp(acc / max(acc_w, 1e-5), mn, mx);
    return pp.hdr ? result : result * result;
}

// deception: a frame larger than the output (render_resolution=4k on a smaller screen) is
// filtered down over each output pixel's whole footprint: a grid of up to 4x4 bilinear taps spread
// across it, averaged in linear light. One bilinear tap reads only 2x2 texels, so at 4K -> 1440p
// (1.5 texels per pixel) it skipped texels and edges shimmered. At or below 1:1 it is one tap.
void main() {
    vec2 footprint = fwidth(uv) * vec2(textureSize(texSampler, 0));
    if (pp.easu && footprint.x < 0.999 && footprint.y < 0.999) {
        vec3 up = easu(uv);
        color = pp.hdr ? vec4(up, 1.0) : vec4(adjust(gamma(up)), 1.0);
        return;
    }
    ivec2 taps = ivec2(clamp(ceil(footprint - 0.01), vec2(1.0), vec2(4.0)));
    vec2 step_uv = fwidth(uv) / vec2(taps);
    vec4 color_linear = vec4(0.0);
    for (int y = 0; y < taps.y; ++y) {
        for (int x = 0; x < taps.x; ++x) {
            color_linear += fetch(uv + (vec2(x, y) + 0.5 - vec2(taps) * 0.5) * step_uv);
        }
    }
    color_linear /= float(taps.x * taps.y);
    if (pp.hdr) {
        color = color_linear;
    } else {
        color = vec4(adjust(gamma(color_linear.rgb)), color_linear.a);
    }
}
