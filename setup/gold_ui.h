// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// The look the setup (Linux) and the save converter share, drawn like the setup on Windows
// (setup/main.cpp) and the game's dialogs: a near-black panel in a gold frame, cream text, the ready
// action on an amber band. SDL3 and Dear ImGui, as the game uses. Included by one file per program.
#include <SDL3/SDL.h>

#include <algorithm>
#include <cmath>
#include <functional>
#include <string>

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

// The setup's fonts, embedded from gpu/third_party/fonts: Cinzel Bold (the title, like the game's
// Roman capitals) and Josefin Slab SemiBold (everything else), both SIL Open Font License.
#ifdef _WIN32
#define DECEPTION_EMBED(name, path)                                                                    \
    asm(".section .rdata,\"dr\"\n.balign 16\n.global " #name "\n" #name ":\n.incbin \"" path "\"\n"     \
        ".global " #name "_end\n" #name "_end:\n.text\n");
#else
#define DECEPTION_EMBED(name, path)                                                                    \
    asm(".section .rodata\n.balign 16\n.hidden " #name "\n.global " #name "\n" #name ":\n.incbin \"" path \
        "\"\n.hidden " #name "_end\n.global " #name "_end\n" #name "_end:\n.previous\n");
#endif
DECEPTION_EMBED(gold_title_font_ttf, DECEPTION_TITLE_FONT_PATH)
DECEPTION_EMBED(gold_text_font_ttf, DECEPTION_TEXT_FONT_PATH)
extern "C" const unsigned char gold_title_font_ttf[], gold_title_font_ttf_end[];
extern "C" const unsigned char gold_text_font_ttf[], gold_text_font_ttf_end[];

namespace gold {

// deception-setup's colours (setup/main.cpp), in sRGB.
namespace Ink {
constexpr ImU32 Rgb(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }
constexpr ImU32 Back = Rgb(0x0b, 0x08, 0x06), Panel = Rgb(0x07, 0x04, 0x03), Field = Rgb(0x14, 0x0e, 0x0a);
constexpr ImU32 GoldHi = Rgb(0xf0, 0xc0, 0x70), Gold = Rgb(0xc0, 0x8a, 0x3c), GoldDim = Rgb(0x6e, 0x4a, 0x1e);
constexpr ImU32 Hair = Rgb(0x4a, 0x32, 0x16), BandMid = Rgb(0x9a, 0x5a, 0x1c), BandEdge = Rgb(0x2c, 0x16, 0x08);
constexpr ImU32 Text = Rgb(0xf5, 0xec, 0xd8), Dim = Rgb(0xbc, 0xaa, 0x8a), Off = Rgb(0x5e, 0x52, 0x42);
constexpr ImU32 Title = Rgb(0xf2, 0xd4, 0x9c), Help = Rgb(0xe8, 0xda, 0xbd);
constexpr ImU32 Good = Rgb(0xe6, 0xc8, 0x7e), Bad = Rgb(0xe8, 0x6a, 0x48);
} // namespace Ink

inline float scale = 1.0f;
inline float S(float v) { return v * scale; }

inline ImFont* title_font = nullptr;
inline ImFont* text_font = nullptr;
constexpr float kTitleSize = 28.0f, kTextSize = 17.0f, kSmallSize = 15.0f;

// --- drawing: the setup's Canvas (frame, rule, band, ornament) on an ImGui draw list ---

inline void Diamond(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    dl->AddQuadFilled({c.x, c.y - r}, {c.x + r, c.y}, {c.x, c.y + r}, {c.x - r, c.y}, col);
}
inline void Rule(ImDrawList* dl, float x0, float x1, float y) {
    dl->AddLine({x0, y}, {x1, y}, Ink::Gold, S(1.2f));
    Diamond(dl, {x0, y}, S(3.0f), Ink::Gold);
    Diamond(dl, {x1, y}, S(3.0f), Ink::Gold);
    Diamond(dl, {(x0 + x1) * 0.5f, y}, S(4.5f), Ink::GoldHi);
}
// A scrolled flourish in a frame's corner (cx, cy), curling inward along (sx, sy).
inline void Flourish(ImDrawList* dl, float cx, float cy, float sx, float sy) {
    const float k = S(15.0f), w = S(1.4f);
    auto at = [&](float x, float y) { return ImVec2(cx + sx * x * k, cy + sy * y * k); };
    dl->AddBezierCubic(at(0.35f, 0.35f), at(1.6f, 0.2f), at(2.6f, 1.4f), at(1.7f, 1.5f), Ink::GoldHi, w);
    dl->AddBezierCubic(at(0.35f, 0.35f), at(0.2f, 1.6f), at(1.4f, 2.6f), at(1.5f, 1.7f), Ink::GoldHi, w);
    dl->AddCircle(at(1.75f, 1.25f), 0.24f * k, Ink::Gold, 12, w);
    dl->AddCircle(at(1.25f, 1.75f), 0.24f * k, Ink::Gold, 12, w);
    dl->AddBezierCubic(at(0.6f, 0.3f), at(1.8f, 0.0f), at(2.6f, 0.0f), at(3.4f, 0.3f), Ink::Gold, w);
    dl->AddBezierCubic(at(0.3f, 0.6f), at(0.0f, 1.8f), at(0.0f, 2.6f), at(0.3f, 3.4f), Ink::Gold, w);
    Diamond(dl, at(0.55f, 0.55f), 0.32f * k, Ink::GoldHi);
}
// The game's dialog frame: a bright gold line, a darker one just within it, a flourish in each corner.
inline void Frame(ImDrawList* dl, ImVec2 a, ImVec2 b) {
    const float in = S(5.0f);
    dl->AddRect(a, b, Ink::GoldHi, 0, 0, S(2.2f));
    dl->AddRect({a.x + in, a.y + in}, {b.x - in, b.y - in}, Ink::GoldDim, 0, 0, S(1.0f));
    Flourish(dl, a.x, a.y, 1, 1);
    Flourish(dl, b.x, a.y, -1, 1);
    Flourish(dl, a.x, b.y, 1, -1);
    Flourish(dl, b.x, b.y, -1, -1);
}
// The chosen answer's band: amber, brightest in the middle, between gold lines.
inline void Band(ImDrawList* dl, ImVec2 a, ImVec2 b) {
    const float mid = (a.x + b.x) * 0.5f;
    dl->AddRectFilledMultiColor(a, {mid, b.y}, Ink::BandEdge, Ink::BandMid, Ink::BandMid, Ink::BandEdge);
    dl->AddRectFilledMultiColor({mid, a.y}, b, Ink::BandMid, Ink::BandEdge, Ink::BandEdge, Ink::BandMid);
    dl->AddLine(a, {b.x, a.y}, Ink::Gold, S(1.2f));
    dl->AddLine({a.x, b.y}, b, Ink::Gold, S(1.2f));
}
// A gold lance pointing at the band (dir 1 points right), a crescent behind its tip, diamonds.
inline void Ornament(ImDrawList* dl, float tx, float ty, float size, int dir) {
    const float d = float(dir), w = S(1.4f);
    dl->AddLine({tx - d * size * 1.6f, ty}, {tx - d * size * 0.35f, ty}, Ink::GoldHi, w);
    const float cx = tx - d * size * 0.95f, r = size * 0.42f;
    const float from = dir > 0 ? 99.0f : -81.0f;
    dl->PathArcTo({cx, ty}, r, from * 3.14159265f / 180.0f, (from + 162.0f) * 3.14159265f / 180.0f, 16);
    dl->PathStroke(Ink::GoldHi, 0, w);
    Diamond(dl, {cx, ty}, size * 0.16f, Ink::GoldHi);
    Diamond(dl, {tx - d * size * 0.25f, ty}, size * 0.2f, Ink::GoldHi);
}
inline void Text(ImDrawList* dl, ImFont* font, float size, ImVec2 at, ImU32 col, const std::string& s, float wrap = 0.0f) {
    dl->AddText(font, S(size), at, col, s.c_str(), nullptr, wrap);
}
inline ImVec2 Measure(ImFont* font, float size, const std::string& s, float wrap = 0.0f) {
    return font->CalcTextSizeA(S(size), FLT_MAX, wrap, s.c_str());
}
inline void Centered(ImDrawList* dl, ImFont* font, float size, ImVec2 a, ImVec2 b, ImU32 col, const std::string& s) {
    const ImVec2 m = Measure(font, size, s);
    Text(dl, font, size, {std::floor((a.x + b.x - m.x) * 0.5f), std::floor((a.y + b.y - m.y) * 0.5f)}, col, s);
}

// --- widgets ---

// A button drawn as the setup's: `primary` on the amber band between ornaments, else a dark gold
// outline (`small`: a Browse box).
inline bool Button(const char* id, const std::string& label, ImVec2 at, ImVec2 size, bool primary, bool small, bool enabled = true) {
    ImGui::SetCursorScreenPos(at);
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, size);
    ImGui::EndDisabled();
    const bool hover = enabled && ImGui::IsItemHovered(), focus = enabled && ImGui::IsItemFocused();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 b{at.x + size.x, at.y + size.y};
    if (primary && enabled) {
        const float orn = size.y * 0.5f;
        const ImVec2 ba{at.x + orn * 1.2f, at.y + S(2)}, bb{b.x - orn * 1.2f, b.y - S(2)};
        Band(dl, ba, bb);
        Ornament(dl, ba.x + orn * 0.2f, (at.y + b.y) * 0.5f, orn, 1);
        Ornament(dl, bb.x - orn * 0.2f, (at.y + b.y) * 0.5f, orn, -1);
    } else {
        const float in = small ? 0.0f : S(10.0f);
        dl->AddRect({at.x + in, at.y + S(2)}, {b.x - in, b.y - S(2)},
                    hover || focus ? Ink::Gold : small ? Ink::GoldDim : Ink::Hair, 0, 0, hover || focus ? S(1.6f) : S(1.0f));
    }
    Centered(dl, text_font, small ? kSmallSize : kTextSize, at, b,
             !enabled ? Ink::Off : primary || hover || focus ? Ink::Text : Ink::Dim, label);
    return pressed && enabled;
}

// A gold check box with its label.
inline bool Check(const char* id, const std::string& label, bool& value, ImVec2 at, bool enabled) {
    const ImVec2 m = Measure(text_font, kTextSize, label);
    ImGui::SetCursorScreenPos(at);
    ImGui::BeginDisabled(!enabled);
    const bool pressed = ImGui::InvisibleButton(id, {S(28) + m.x, S(26)});
    ImGui::EndDisabled();
    if (pressed && enabled) value = !value;
    const bool focus = enabled && (ImGui::IsItemHovered() || ImGui::IsItemFocused());
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 a{at.x + S(2), at.y + S(4)}, b{a.x + S(18), a.y + S(18)};
    dl->AddRectFilled(a, b, Ink::Field);
    dl->AddRect(a, b, focus ? Ink::GoldHi : Ink::GoldDim, 0, 0, focus ? S(1.8f) : S(1.0f));
    if (value) {
        const ImVec2 pts[3] = {{a.x + S(4), a.y + S(9)}, {a.x + S(8), a.y + S(13)}, {a.x + S(14), a.y + S(4)}};
        dl->AddPolyline(pts, 3, enabled ? Ink::GoldHi : Ink::Off, 0, S(2.0f));
    }
    Text(dl, text_font, kTextSize, {b.x + S(10), at.y + (S(26) - m.y) * 0.5f}, enabled ? Ink::Help : Ink::Off, label);
    return pressed;
}

// A path field: the edit in a dark box with a dark gold line.
inline bool PathField(const char* id, std::string& path, ImVec2 at, float width) {
    char buffer[1024];
    std::snprintf(buffer, sizeof(buffer), "%s", path.c_str());
    ImGui::SetCursorScreenPos(at);
    ImGui::PushStyleColor(ImGuiCol_FrameBg, Ink::Field);
    ImGui::PushStyleColor(ImGuiCol_FrameBgHovered, Ink::Field);
    ImGui::PushStyleColor(ImGuiCol_FrameBgActive, Ink::Field);
    ImGui::PushStyleColor(ImGuiCol_Border, Ink::GoldDim);
    ImGui::PushStyleColor(ImGuiCol_Text, Ink::Text);
    ImGui::PushStyleColor(ImGuiCol_TextSelectedBg, Ink::BandMid);
    ImGui::PushStyleVar(ImGuiStyleVar_FrameBorderSize, S(1.0f));
    ImGui::PushStyleVar(ImGuiStyleVar_FramePadding, {S(8), S(5)});
    ImGui::PushFont(text_font, S(kSmallSize));
    ImGui::SetNextItemWidth(width);
    const bool changed = ImGui::InputText(id, buffer, sizeof(buffer));
    ImGui::PopFont();
    ImGui::PopStyleVar(2);
    ImGui::PopStyleColor(6);
    if (changed) {
        path = buffer;
        while (!path.empty() && (path.back() == ' ' || path.back() == '"')) path.pop_back();
        while (!path.empty() && (path.front() == ' ' || path.front() == '"')) path.erase(0, 1);
    }
    return changed;
}

inline void Style() {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowPadding = {0, 0};
    s.WindowBorderSize = 0;
    s.FrameRounding = 0;
    s.Colors[ImGuiCol_NavCursor] = ImGui::ColorConvertU32ToFloat4(Ink::GoldHi);
    s.Colors[ImGuiCol_Text] = ImGui::ColorConvertU32ToFloat4(Ink::Text);
}

// Opens a window of `width` x `height` (96-dpi units) and draws `page` in it until it is closed or
// `page` returns false. `event` sees every event first; `screenshot` (tests) saves a frame as a BMP
// and quits. Returns the exit code.
inline int Run(const char* title, float width, float height, const char* screenshot, const std::function<void(const SDL_Event&)>& event,
               const std::function<bool(SDL_Window*)>& page) {
    scale = std::max(1.0f, SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()));
    SDL_Window* window = SDL_CreateWindow(title, int(S(width)), int(S(height)), 0);
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!renderer) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title, SDL_GetError(), nullptr);
        return 1;
    }
    SDL_SetRenderVSync(renderer, 1);
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavEnableGamepad;
    ImFontConfig cfg;
    cfg.FontDataOwnedByAtlas = false;
    text_font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(gold_text_font_ttf),
                                               int(gold_text_font_ttf_end - gold_text_font_ttf), S(kTextSize), &cfg);
    title_font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(gold_title_font_ttf),
                                                int(gold_title_font_ttf_end - gold_title_font_ttf), S(kTitleSize), &cfg);
    io.FontDefault = text_font;
    Style();
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);
    int frames = 0;
    for (bool running = true; running;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL3_ProcessEvent(&e);
            event(e);
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
        }
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        if (!page(window)) running = false;
        ImGui::Render();
        SDL_SetRenderDrawColor(renderer, 0x0b, 0x08, 0x06, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        if (screenshot && ++frames == 4) {
            if (SDL_Surface* pixels = SDL_RenderReadPixels(renderer, nullptr)) {
                SDL_SaveBMP(pixels, screenshot);
                SDL_DestroySurface(pixels);
            }
            running = false;
        }
        SDL_RenderPresent(renderer);
    }
    ImGui_ImplSDLRenderer3_Shutdown();
    ImGui_ImplSDL3_Shutdown();
    ImGui::DestroyContext();
    SDL_DestroyRenderer(renderer);
    SDL_DestroyWindow(window);
    return 0;
}

} // namespace gold
