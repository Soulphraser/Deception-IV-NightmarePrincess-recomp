// SPDX-License-Identifier: GPL-2.0-or-later
#include "deception_icons.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>
#include <mutex>
#include <string>

#include <xxhash.h>

#include "deception_settings.h"

#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#endif
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#include "imstb_truetype.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#endif

// Embedded by deception_overlay.cpp: DejaVu Sans and Cinzel Bold.
extern "C" const unsigned char deception_font_ttf[], deception_title_font_ttf[];

namespace DeceptionIcons {
namespace {

std::atomic<int> controller{PlayStation};

struct Pixel {
    float r = 0, g = 0, b = 0, a = 0; // 0-255
};
using Picture = std::vector<Pixel>;

// One symbol of a texture: the button, its centre and height in pixels, and the widest a name may be.
struct Symbol {
    Button button;
    float x, y, height, width;
};
enum Kind : int {
    OnDisc, ///< on an opaque button or plate: the symbol is painted out from what surrounds it
    Bare,   ///< the symbol alone on a transparent texture
    Black,  ///< symbols on opaque black
    Label,  ///< a title menu entry
};
struct Entry {
    u64 hash; ///< XXH3-64 of the tiled BC3 blocks
    u16 width, height;
    Kind kind;
    Symbol symbols[10];
    int count = 1;
};
constexpr Entry Entries[] = {
    // Trap menus.
    {0x19f941fc1bf8e31a, 64, 64, OnDisc, {{Square, 25.5f, 25.5f, 20, 24}}},
    {0xfe136f94c668a6cc, 32, 32, Bare, {{Cross, 11, 10.5f, 14, 20}}},
    {0xefab556fce24a6f3, 32, 32, Bare, {{Triangle, 11, 10.5f, 14, 20}}},
    {0xe9cbf9043b19a656, 32, 32, Bare, {{Square, 11, 10.5f, 14, 20}}},
    {0x6321accd81d99673, 32, 32, Bare, {{Cross, 11, 10.5f, 14, 20}}},
    {0x9eb874c80b700d26, 32, 32, Bare, {{Square, 11, 10.5f, 14, 20}}},
    {0x680388b701705100, 32, 32, Bare, {{Triangle, 11, 10.5f, 14, 20}}},
    {0xe38467a945fb7733, 32, 64, Black, {{R1, 16, 8.5f, 14, 29}, {R2, 16, 27, 14, 29}}, 2},
    {0xdfcd801e2145f1b4, 32, 64, Black, {{L1, 16, 8.5f, 14, 29}, {L2, 16, 27, 14, 29}}, 2},
    // Options.
    {0xcd395c922221527f, 64, 64, OnDisc, {{R2, 31.5f, 19, 16, 27}}},
    {0x9db2f280726537fa, 64, 64, OnDisc, {{R1, 31.5f, 22, 16, 27}}},
    {0x1b47f48324f32d3c, 64, 64, OnDisc, {{L2, 31.5f, 18.5f, 16, 27}}},
    {0x1945cfe5ff7b065b, 64, 64, OnDisc, {{L1, 31.5f, 21.5f, 16, 27}}},
    // The Options screen's strips, dark and parchment: Actions, Select Trap/Camera.
    {0x9bd7199d4288c651, 1024, 64, OnDisc, {{Triangle, 29.5f, 20.5f, 15, 18}, {Square, 280.5f, 20.5f, 15, 18}, {Cross, 530.5f, 20.5f, 15, 18}}, 3},
    {0xcee10061ab5b065f, 1024, 64, OnDisc, {{Triangle, 28.5f, 19.5f, 15, 18}, {Square, 279.5f, 19.5f, 15, 18}, {Cross, 529.5f, 19.5f, 15, 18}}, 3},
    {0x40d2d82e0ad3a227, 1024, 64, OnDisc,
     {{L1, 44.5f, 21.5f, 15, 28}, {R1, 101.5f, 21.5f, 15, 28}, {L2, 422.5f, 19.5f, 16, 28}, {R2, 473.5f, 19.5f, 16, 28}}, 4},
    {0x51256c3a8ebefadc, 1024, 64, OnDisc,
     {{L1, 44.5f, 21.5f, 15, 28}, {R1, 101.5f, 21.5f, 15, 28}, {L2, 422.5f, 19.5f, 16, 28}, {R2, 473.5f, 19.5f, 16, 28}}, 4},
    // Equipment and lists.
    {0x0e36f4122734e72d, 64, 64, OnDisc, {{Triangle, 27.5f, 27.5f, 15, 18}}},
    {0x7e21a7fa25d3ecbf, 64, 64, OnDisc, {{Cross, 27.5f, 27.5f, 15, 18}}},
    {0x69a7264b55434969, 64, 64, OnDisc, {{Square, 27.5f, 27.5f, 15, 18}}},
    {0x7cb356c6865faeb5, 64, 64, OnDisc, {{Triangle, 27.5f, 27.5f, 15, 18}}},
    {0xf72abc472a4e1c98, 64, 64, OnDisc, {{Cross, 27.5f, 27.5f, 15, 18}}},
    {0xb8f766c3f27bd5bf, 64, 64, OnDisc, {{Square, 27.5f, 27.5f, 15, 18}}},
    {0x232e24ff8fc8ff1a, 64, 64, OnDisc, {{R1, 31, 16.5f, 16, 34}}},
    {0x78c7dd5ad8c43574, 64, 64, OnDisc, {{L1, 31, 16.5f, 16, 34}}},
    {0x66bdf7113761bbb2, 64, 32, OnDisc, {{Triangle, 12.5f, 12.5f, 14, 17}}},
    {0x83e577e1a4e6b262, 64, 32, OnDisc, {{Triangle, 12.5f, 12.5f, 14, 17}}},
    {0xec983cd28673df1a, 64, 32, OnDisc, {{Triangle, 12.5f, 12.5f, 14, 17}}},
    {0x15e175804ce7bc32, 64, 32, OnDisc, {{Square, 12.5f, 12.5f, 14, 17}}},
    {0xa79f7d456dcf4b21, 128, 128, OnDisc, {{Square, 45.5f, 43.5f, 15, 18}}},
    {0x786f90e90631678b, 128, 128, OnDisc, {{Square, 41.5f, 41.5f, 15, 18}}},
    {0x89c17ded1e6a6c54, 32, 32, OnDisc, {{Circle, 11.5f, 11.5f, 12, 15}}},
    {0xcd66862df380c8df, 32, 32, OnDisc, {{Cross, 11.5f, 11.5f, 12, 15}}},
    // Conversations, in-game information, summaries.
    {0x190fbfd8b038bfba, 32, 32, OnDisc, {{Cross, 14.5f, 14.5f, 16, 19}}},
    {0x19f4a53d71986da7, 32, 32, OnDisc, {{Circle, 14.5f, 14.5f, 16, 19}}},
    {0xcddb9aa6ac7cff13, 32, 32, OnDisc, {{Cross, 14.5f, 14.5f, 16, 19}}},
    {0x893d1cdb54284f06, 32, 32, OnDisc, {{Circle, 14.5f, 14.5f, 16, 19}}},
    {0x45a94bb8f34317e7, 32, 32, OnDisc, {{Cross, 14.5f, 14.5f, 16, 19}}},
    {0x20352cf7d8fc506d, 32, 32, OnDisc, {{Circle, 14.5f, 14.5f, 16, 19}}},
    // The tutorial's large buttons.
    {0xd4250b1a3d42889a, 64, 64, OnDisc, {{Cross, 28.5f, 28.5f, 30, 38}}},
    {0x00cb248fd6dc4057, 64, 64, OnDisc, {{Circle, 28.5f, 28.5f, 30, 38}}},
    {0x5e1ab3cfeba84346, 64, 64, OnDisc, {{Triangle, 28.5f, 28.5f, 30, 38}}},
    {0xb1676d3377ed7e8e, 64, 64, OnDisc, {{Square, 28.5f, 28.5f, 30, 38}}},
    // The sheet behind every button in a line of text ("Back", "Select", the tutorials' sentences).
    {0x9fa6137a4d660c56, 512, 256, OnDisc,
     {{Square, 27.5f, 27.5f, 15, 18}, {Triangle, 83.5f, 27.5f, 15, 18}, {Circle, 139.5f, 27.5f, 15, 18},
      {Cross, 195.5f, 27.5f, 15, 18}, {L2, 253.5f, 27.5f, 16, 28}, {R2, 306.5f, 27.5f, 16, 28},
      {L1, 363.5f, 27.5f, 15, 28}, {R1, 419.5f, 27.5f, 15, 28}, {Options, 363, 179.5f, 9, 46},
      {TouchPad, 419.5f, 179.5f, 9, 50}}, 10},
    // The title menu's UPLOAD DATA and DOWNLOAD DATA: English, French, German, Japanese.
    {0xa5f7ca5e22b3bb09, 512, 64, Label, {}, 0}, {0x1edb511389bb9949, 512, 64, Label, {}, 3},
    {0xd74e779b7a300f78, 512, 64, Label, {}, 1}, {0x1b0bca6352a63893, 512, 64, Label, {}, 4},
    {0x40e0b6fdd41b07cc, 512, 64, Label, {}, 2}, {0x54a46f881072335d, 512, 64, Label, {}, 5},
    {0x4b8a9b0a31efad84, 512, 64, Label, {}, 0}, {0xaa556e39954530a3, 512, 64, Label, {}, 3},
};
std::atomic<bool> labels{false};
constexpr const char* LabelText[] = {"SETTINGS", "PARAM\xC3\x88TRES", "EINSTELLUNGEN",
                                     "EXIT GAME", "QUITTER LE JEU", "SPIEL BEENDEN"}; // by Entry::count

// --- BC3 blocks and the PS4's order for them ---

// Blocks lie in 8x8 groups, in Z order inside each (thin 1D micro tiles); groups go row by row.
size_t BlockIndex(u32 bx, u32 by, u32 blocks_wide) {
    const u32 tiles_wide = (blocks_wide + 7) / 8;
    u32 z = 0;
    for (u32 bit = 0; bit < 3; ++bit) z |= ((bx >> bit & 1) << (2 * bit)) | ((by >> bit & 1) << (2 * bit + 1));
    return (size_t(by / 8) * tiles_wide + bx / 8) * 64 + z;
}

std::array<float, 3> Rgb565(u32 c) {
    return {float(c >> 11 & 31) * 255 / 31, float(c >> 5 & 63) * 255 / 63, float(c & 31) * 255 / 31};
}

void DecodeBlock(const u8* s, Pixel out[16]) {
    float alpha[8] = {float(s[0]), float(s[1])};
    for (int i = 1; i < 7; ++i) {
        if (s[0] > s[1]) alpha[i + 1] = (float(7 - i) * s[0] + float(i) * s[1]) / 7;
        else alpha[i + 1] = i < 5 ? (float(5 - i) * s[0] + float(i) * s[1]) / 5 : i == 5 ? 0.0f : 255.0f;
    }
    u64 ai = 0;
    std::memcpy(&ai, s + 2, 6);
    u16 c0, c1;
    u32 ci;
    std::memcpy(&c0, s + 8, 2);
    std::memcpy(&c1, s + 10, 2);
    std::memcpy(&ci, s + 12, 4);
    const auto a = Rgb565(c0), b = Rgb565(c1);
    for (int i = 0; i < 16; ++i) {
        const int k = ci >> (2 * i) & 3;
        const float t = k == 0 ? 0.0f : k == 1 ? 1.0f : k == 2 ? 1.0f / 3 : 2.0f / 3;
        out[i] = {a[0] + (b[0] - a[0]) * t, a[1] + (b[1] - a[1]) * t, a[2] + (b[2] - a[2]) * t,
                  alpha[ai >> (3 * i) & 7]};
    }
}

u32 To565(const float c[3]) {
    const auto q = [](float v, float top) { return u32(std::clamp(v, 0.0f, 255.0f) * top / 255 + 0.5f); };
    return q(c[0], 31) << 11 | q(c[1], 63) << 5 | q(c[2], 31);
}

void EncodeBlock(const Pixel in[16], u8* s) {
    float lo = 255, hi = 0;
    for (int i = 0; i < 16; ++i) lo = std::min(lo, in[i].a), hi = std::max(hi, in[i].a);
    const u8 a0 = u8(hi + 0.5f), a1 = u8(lo + 0.5f);
    s[0] = a0, s[1] = a1;
    u64 ai = 0;
    if (a0 > a1) {
        for (int i = 0; i < 16; ++i) {
            const int step = std::clamp(int((float(a0) - in[i].a) / float(a0 - a1) * 7 + 0.5f), 0, 7);
            ai |= u64(step == 0 ? 0 : step == 7 ? 1 : step + 1) << (3 * i);
        }
    }
    std::memcpy(s + 2, &ai, 6);
    // The colours' main axis (power iteration on the covariance), over the pixels that show.
    float mean[3] = {}, weight = 0;
    const auto w = [&](int i) { return in[i].a / 255 + 0.001f; };
    for (int i = 0; i < 16; ++i) {
        mean[0] += in[i].r * w(i), mean[1] += in[i].g * w(i), mean[2] += in[i].b * w(i), weight += w(i);
    }
    for (float& m : mean) m /= weight;
    float axis[3] = {1, 1, 1};
    for (int pass = 0; pass < 6; ++pass) {
        float next[3] = {};
        for (int i = 0; i < 16; ++i) {
            const float d[3] = {in[i].r - mean[0], in[i].g - mean[1], in[i].b - mean[2]};
            const float along = (d[0] * axis[0] + d[1] * axis[1] + d[2] * axis[2]) * w(i);
            for (int c = 0; c < 3; ++c) next[c] += d[c] * along;
        }
        const float length = std::sqrt(next[0] * next[0] + next[1] * next[1] + next[2] * next[2]);
        if (length < 1e-3f) break;
        for (int c = 0; c < 3; ++c) axis[c] = next[c] / length;
    }
    const float norm = std::sqrt(axis[0] * axis[0] + axis[1] * axis[1] + axis[2] * axis[2]);
    for (float& c : axis) c /= norm;
    float t0 = 0, t1 = 0;
    for (int i = 0; i < 16; ++i) {
        if (in[i].a < 4 && hi >= 4) continue;
        const float t = (in[i].r - mean[0]) * axis[0] + (in[i].g - mean[1]) * axis[1] + (in[i].b - mean[2]) * axis[2];
        t0 = std::min(t0, t), t1 = std::max(t1, t);
    }
    float e0[3], e1[3];
    for (int c = 0; c < 3; ++c) e0[c] = mean[c] + axis[c] * t1, e1[c] = mean[c] + axis[c] * t0;
    u16 c0 = u16(To565(e0)), c1 = u16(To565(e1));
    if (c0 < c1) std::swap(c0, c1);
    const auto a = Rgb565(c0), b = Rgb565(c1);
    u32 ci = 0;
    for (int i = 0; i < 16; ++i) {
        float best = 1e30f;
        u32 pick = 0;
        for (u32 k = 0; k < 4; ++k) {
            const float t = k == 0 ? 0.0f : k == 1 ? 1.0f : k == 2 ? 1.0f / 3 : 2.0f / 3;
            const float dr = a[0] + (b[0] - a[0]) * t - in[i].r, dg = a[1] + (b[1] - a[1]) * t - in[i].g,
                        db = a[2] + (b[2] - a[2]) * t - in[i].b;
            const float e = dr * dr + dg * dg + db * db;
            if (e < best) best = e, pick = k;
        }
        ci |= pick << (2 * i);
    }
    std::memcpy(s + 8, &c0, 2);
    std::memcpy(s + 10, &c1, 2);
    std::memcpy(s + 12, &ci, 4);
}

// --- Text ---

// Text as distances to its outline, in pixels (positive inside), sampled over a texture.
struct Text {
    std::vector<float> distance;
    int width = 0, height = 0;
};
Text Lay(const unsigned char* ttf, const std::string& utf8, int width, int height, float cx, float cy, float cap_height,
         float max_width, float spacing) {
    Text out{std::vector<float>(size_t(width) * height, -1e3f), width, height};
    stbtt_fontinfo font;
    if (!stbtt_InitFont(&font, ttf, 0)) return out;
    std::vector<int> codes;
    for (size_t i = 0; i < utf8.size(); ++i) {
        const u8 c = u8(utf8[i]);
        if (c < 0x80) codes.push_back(c);
        else if (i + 1 < utf8.size()) codes.push_back((c & 31) << 6 | (u8(utf8[++i]) & 63)); // Latin-1 is enough
    }
    int x0, y0, x1, y1;
    stbtt_GetCodepointBox(&font, 'H', &x0, &y0, &x1, &y1);
    const float units = float(y1); // the capitals' height
    const auto advance = [&](size_t i) {
        int a, bearing;
        stbtt_GetCodepointHMetrics(&font, codes[i], &a, &bearing);
        return float(a + (i + 1 < codes.size() ? stbtt_GetCodepointKernAdvance(&font, codes[i], codes[i + 1]) : 0)) +
               spacing * units;
    };
    // From the first glyph's left edge to the last one's right edge.
    float pen = 0, left = 0, right = 0;
    for (size_t i = 0; i < codes.size(); ++i) {
        stbtt_GetCodepointBox(&font, codes[i], &x0, &y0, &x1, &y1);
        if (i == 0) left = float(x0);
        right = pen + float(x1);
        pen += advance(i);
    }
    const float scale = std::min(cap_height / units, max_width / std::max(1.0f, right - left));
    constexpr int over = 4, pad = 8 * over; // the field at 4 times the size, 8 pixels around
    float at = cx - (left + right) * 0.5f * scale;
    const float base = cy + units * scale * 0.5f;
    for (size_t i = 0; i < codes.size(); at += advance(i) * scale, ++i) {
        int w = 0, h = 0, ox = 0, oy = 0;
        constexpr float per = 127.0f / pad;
        unsigned char* sdf = stbtt_GetCodepointSDF(&font, scale * over, codes[i], pad, 128, per, &w, &h, &ox, &oy);
        if (!sdf) continue;
        for (int y = 0; y < height; ++y) {
            for (int x = 0; x < width; ++x) {
                const float sx = (float(x) + 0.5f - at) * over - float(ox) - 0.5f;
                const float sy = (float(y) + 0.5f - base) * over - float(oy) - 0.5f;
                const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
                if (ix < 0 || iy < 0 || ix + 1 >= w || iy + 1 >= h) continue;
                const float fx = sx - float(ix), fy = sy - float(iy);
                const auto v = [&](int px, int py) { return float(sdf[size_t(py) * w + px]); };
                const float s = (v(ix, iy) * (1 - fx) + v(ix + 1, iy) * fx) * (1 - fy) +
                                (v(ix, iy + 1) * (1 - fx) + v(ix + 1, iy + 1) * fx) * fy;
                float& d = out.distance[size_t(y) * width + x];
                d = std::max(d, (s - 128.0f) / per / over);
            }
        }
        stbtt_FreeSDF(sdf, nullptr);
    }
    return out;
}
float Cover(float distance) { return std::clamp(distance + 0.5f, 0.0f, 1.0f); }

void Blend(Pixel& p, const float color[3], float k) {
    p.r += (color[0] - p.r) * k, p.g += (color[1] - p.g) * k, p.b += (color[2] - p.b) * k;
}

// --- Symbols ---

float Bright(const Pixel& p) { return std::max({p.r, p.g, p.b}); }

// The old symbol's colour: the mean of its bright pixels around the centre.
std::array<float, 3> InkOf(const Picture& pic, u32 width, u32 height, const Symbol& s) {
    std::array<float, 3> sum{};
    float n = 0;
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            const Pixel& p = pic[y * width + x];
            if (std::abs(float(x) - s.x) > s.width * 0.5f || std::abs(float(y) - s.y) > s.height * 0.5f + 1) continue;
            if (p.a < 128 || Bright(p) < 125) continue;
            sum[0] += p.r, sum[1] += p.g, sum[2] += p.b, n += 1;
        }
    }
    if (n < 1) return {158, 158, 158};
    return {sum[0] / n, sum[1] / n, sum[2] / n};
}

// Paints out the bright pixels around the symbol: each takes the mean of its settled neighbours,
// from the rim inwards, then the filled part is smoothed.
void PaintOut(Picture& pic, u32 width, u32 height, const Symbol& s) {
    const int w = int(width), h = int(height);
    std::vector<u8> hole(pic.size(), 0);
    // Above and below: the large triangle's tip stands out, the shoulder plates' rims are close.
    const float reach = s.height * 0.5f + (s.height >= 28 ? 7.0f : s.button >= L1 ? 1.0f : 2.5f);
    const auto inside = [&](int x, int y) {
        return x >= 0 && y >= 0 && x < w && y < h && std::abs(float(x) - s.x) <= s.width * 0.5f + 1.5f &&
               std::abs(float(y) - s.y) <= reach;
    };
    for (int y = 0; y < h; ++y) {
        for (int x = 0; x < w; ++x) {
            if (!inside(x, y) || Bright(pic[size_t(y) * w + x]) < 95) continue;
            for (int dy = -2; dy <= 2; ++dy) {
                for (int dx = -2; dx <= 2; ++dx) {
                    if (inside(x + dx, y + dy)) hole[size_t(y + dy) * w + x + dx] = 1;
                }
            }
        }
    }
    const std::vector<u8> filled = hole;
    for (bool left = true; left;) {
        left = false;
        std::vector<std::pair<size_t, Pixel>> settle;
        for (int y = 0; y < h; ++y) {
            for (int x = 0; x < w; ++x) {
                if (!hole[size_t(y) * w + x]) continue;
                Pixel sum;
                float n = 0;
                for (int dy = -1; dy <= 1; ++dy) {
                    for (int dx = -1; dx <= 1; ++dx) {
                        const int nx = x + dx, ny = y + dy;
                        if (nx < 0 || ny < 0 || nx >= w || ny >= h || hole[size_t(ny) * w + nx]) continue;
                        const Pixel& p = pic[size_t(ny) * w + nx];
                        sum.r += p.r, sum.g += p.g, sum.b += p.b, n += 1;
                    }
                }
                if (n > 0) settle.push_back({size_t(y) * w + x, {sum.r / n, sum.g / n, sum.b / n, 0}});
            }
        }
        for (const auto& [at, p] : settle) {
            pic[at].r = p.r, pic[at].g = p.g, pic[at].b = p.b;
            hole[at] = 0;
            left = true;
        }
    }
    for (int pass = 0; pass < 24; ++pass) {
        const Picture before = pic;
        for (int y = 1; y + 1 < h; ++y) {
            for (int x = 1; x + 1 < w; ++x) {
                const size_t at = size_t(y) * w + x;
                if (!filled[at]) continue;
                const Pixel &a = before[at - 1], &b = before[at + 1], &c = before[at - w], &d = before[at + w];
                pic[at].r = (a.r + b.r + c.r + d.r) / 4;
                pic[at].g = (a.g + b.g + c.g + d.g) / 4;
                pic[at].b = (a.b + b.b + c.b + d.b) / 4;
            }
        }
    }
}

// Xbox pads mark the face buttons by colour too; toned to sit with the game's own art.
std::array<float, 3> Ink(Family family, Button button, Kind kind, const std::array<float, 3>& own) {
    if (family != Xbox || kind != OnDisc) return own;
    switch (button) {
    case Cross: return {122, 200, 92};
    case Circle: return {226, 92, 80};
    case Square: return {92, 152, 232};
    case Triangle: return {238, 194, 74};
    default: return own;
    }
}

void DrawSymbol(Picture& pic, u32 width, u32 height, Family family, const Symbol& s, Kind kind) {
    const std::array<float, 3> color = Ink(family, s.button, kind, InkOf(pic, width, height, s));
    if (kind == OnDisc) {
        PaintOut(pic, width, height, s);
    } else if (kind == Black) {
        for (u32 y = 0; y < height; ++y) {
            if (std::abs(float(y) - s.y) > s.height * 0.5f + 2) continue;
            for (u32 x = 0; x < width; ++x) {
                Pixel& p = pic[y * width + x];
                p.r = p.g = p.b = 0;
            }
        }
    } else {
        for (Pixel& p : pic) p = {0, 0, 0, 0};
    }
    const Text text = Lay(deception_font_ttf, Name(family, s.button), int(width), int(height), s.x + 0.5f, s.y + 0.5f,
                          s.height, s.width, 0.04f);
    for (size_t i = 0; i < pic.size(); ++i) {
        // DejaVu Sans, a little bolder, like the game's strokes.
        const float d = text.distance[i] + s.height * 0.035f;
        if (kind == Bare) {
            const float k = Cover(d), edge = Cover(d + 1.2f) * 0.55f;
            pic[i].a = 255 * std::max(k, edge);
            const float mix = pic[i].a > 0 ? k / std::max(k, edge) : 0.0f;
            pic[i].r = color[0] * mix, pic[i].g = color[1] * mix, pic[i].b = color[2] * mix;
        } else if (const float k = Cover(d); k > 0) {
            Blend(pic[i], color.data(), k);
        }
    }
}

// A title menu entry like the game's (NEW GAME, CONTINUE: 18 pixels tall, thin and widely set): capitals shaded from pale to deep red, in a dark red outline
// and glow.
void DrawLabel(Picture& pic, u32 width, u32 height, const char* text) {
    const Text t = Lay(deception_title_font_ttf, text, int(width), int(height), float(width) * 0.5f, float(height) * 0.5f + 0.5f, 18.5f,
                       float(width) - 40, 0.15f);
    for (u32 y = 0; y < height; ++y) {
        for (u32 x = 0; x < width; ++x) {
            Pixel& p = pic[y * width + x];
            const float d = t.distance[y * width + x] - 0.1f, k = Cover(d), line = Cover(d + 1.6f);
            const float glow = d > -1e2f ? std::pow(std::clamp(1.0f + (d + 1.6f) / 6.5f, 0.0f, 1.0f), 2.0f) * 0.45f : 0.0f;
            const float down = std::clamp((float(y) - (float(height) * 0.5f - 10)) / 20.0f, 0.0f, 1.0f);
            const float face[3] = {250 - 34 * down, 150 - 100 * down, 150 - 100 * down}, rim[3] = {176, 8, 8};
            p = {120, 0, 0, 255 * std::max(glow, line)};
            Blend(p, rim, line);
            Blend(p, face, k);
        }
    }
}

std::vector<u8> Make(const Entry& e, const u8* data, u64 size, Family family) {
    const u32 bw = e.width / 4, bh = e.height / 4;
    Picture pic(size_t(e.width) * e.height);
    for (u32 by = 0; by < bh; ++by) {
        for (u32 bx = 0; bx < bw; ++bx) {
            Pixel block[16];
            DecodeBlock(data + BlockIndex(bx, by, bw) * 16, block);
            for (u32 i = 0; i < 16; ++i) pic[(by * 4 + i / 4) * e.width + bx * 4 + i % 4] = block[i];
        }
    }
    const Picture before = pic;
    if (e.kind == Label) {
        DrawLabel(pic, e.width, e.height, LabelText[e.count]);
    } else {
        for (int i = 0; i < e.count; ++i) {
            Symbol s = e.symbols[i];
            if (e.width < 512) {
                DrawSymbol(pic, e.width, e.height, family, s, e.kind);
                continue;
            }
            // On the sheet, one symbol's surroundings at a time.
            constexpr u32 side = 64;
            const u32 x0 = u32(std::max(s.x - 32, 0.0f)), y0 = u32(std::max(s.y - 32, 0.0f));
            Picture part(size_t(side) * side);
            for (u32 y = 0; y < side; ++y) std::copy_n(&pic[size_t(y0 + y) * e.width + x0], side, &part[size_t(y) * side]);
            s.x -= float(x0), s.y -= float(y0);
            DrawSymbol(part, side, side, family, s, e.kind);
            for (u32 y = 0; y < side; ++y) std::copy_n(&part[size_t(y) * side], side, &pic[size_t(y0 + y) * e.width + x0]);
        }
    }
    std::vector<u8> out(data, data + size);
    for (u32 by = 0; by < bh; ++by) {
        for (u32 bx = 0; bx < bw; ++bx) {
            Pixel block[16];
            bool changed = false;
            for (u32 i = 0; i < 16; ++i) {
                const size_t at = (by * 4 + i / 4) * e.width + bx * 4 + i % 4;
                block[i] = pic[at];
                changed |= std::memcmp(&pic[at], &before[at], sizeof(Pixel)) != 0;
            }
            if (changed) EncodeBlock(block, out.data() + BlockIndex(bx, by, bw) * 16);
        }
    }
    return out;
}

std::mutex mutex;
std::map<std::pair<u64, int>, std::vector<u8>> made; ///< by the game's hash and the family
std::map<VAddr, u64> seen;                           ///< addresses these textures were uploaded from
int seen_family = -1;

} // namespace

void SetController(Family family) { controller.store(family, std::memory_order_relaxed); }

Family Current() {
    const int setting = DeceptionSettings::Get().button_icons.load(std::memory_order_relaxed);
    return Family(setting == DeceptionSettings::IconsAuto ? controller.load(std::memory_order_relaxed) : setting - 1);
}

const char* Name(Family family, Button button) {
    static constexpr const char* names[FamilyCount][ButtonCount] = {
        {"\xC3\x97", "O", "", "", "L1", "R1", "L2", "R2", "OPTIONS", "PAD"}, // PlayStation's are shapes, never drawn from here
        {"A", "B", "X", "Y", "LB", "RB", "LT", "RT", "MENU", "VIEW"},
        {"A", "B", "X", "Y", "L1", "R1", "L2", "R2", "MENU", "VIEW"},
        {"B", "A", "Y", "X", "L", "R", "ZL", "ZR", "PLUS", "MINUS"},
    };
    return names[family][button];
}

void EnableLabels() { labels.store(true, std::memory_order_relaxed); }

bool DecodeBc3(const u8* data, u64 size, u32 width, u32 height, DeceptionPng::Image& out) {
    const u32 bw = width / 4, bh = height / 4;
    out.width = int(width), out.height = int(height);
    out.rgba.assign(size_t(width) * height * 4, 0);
    for (u32 by = 0; by < bh; ++by) {
        for (u32 bx = 0; bx < bw; ++bx) {
            const size_t at = BlockIndex(bx, by, bw) * 16;
            if (at + 16 > size) return false;
            Pixel block[16];
            DecodeBlock(data + at, block);
            for (u32 i = 0; i < 16; ++i) {
                u8* p = &out.rgba[(size_t(by * 4 + i / 4) * width + bx * 4 + i % 4) * 4];
                p[0] = u8(block[i].r + 0.5f), p[1] = u8(block[i].g + 0.5f), p[2] = u8(block[i].b + 0.5f), p[3] = u8(block[i].a + 0.5f);
            }
        }
    }
    return true;
}

u64 Salt() { return u64(Current()) * 0x9e3779b97f4a7c15ull; }

const std::vector<u8>* Replace(const u8* data, u64 size, u32 width, u32 height, VAddr address) {
    const u64 bytes = u64(width / 4) * (height / 4) * 16;
    if (size < bytes) return nullptr;
    if (std::none_of(std::begin(Entries), std::end(Entries),
                     [&](const Entry& e) { return e.width == width && e.height == height; })) {
        return nullptr;
    }
    const u64 hash = XXH3_64bits(data, bytes);
    const Entry* entry = std::find_if(std::begin(Entries), std::end(Entries), [&](const Entry& e) {
        return e.hash == hash && e.width == width && e.height == height;
    });
    if (entry == std::end(Entries) || (entry->kind == Label && !labels.load(std::memory_order_relaxed))) return nullptr;
    std::scoped_lock lock{mutex};
    if (entry->kind != Label) seen[address] = size;
    const Family family = Current();
    if (entry->kind != Label && family == PlayStation) return nullptr;
    const std::pair key{hash, entry->kind == Label ? -1 : int(family)};
    auto it = made.find(key);
    if (it == made.end() || it->second.size() != size) {
        it = made.insert_or_assign(key, Make(*entry, data, size, family)).first;
        static bool logged = false;
        if (!logged && entry->kind != Label) {
            logged = true;
            std::printf("Icons: the game's button symbols are drawn as %s\n",
                        std::string(DeceptionSettings::ButtonIconNames[family + 1]).c_str());
        }
    }
    return &it->second;
}

std::vector<std::pair<VAddr, u64>> TakeStale() {
    const int family = Current();
    std::scoped_lock lock{mutex};
    if (family == seen_family) return {};
    const bool first = seen_family < 0;
    seen_family = family;
    std::vector<std::pair<VAddr, u64>> out;
    if (!first) out.assign(seen.begin(), seen.end());
    seen.clear();
    return out;
}

} // namespace DeceptionIcons
