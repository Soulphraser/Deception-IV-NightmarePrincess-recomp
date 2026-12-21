// SPDX-License-Identifier: GPL-2.0-or-later
// deception-saves: converts Deception IV: The Nightmare Princess saves between the PS4, PS3,
// PS Vita and the PC port (saves/convert.cpp). One window, drawn like deception-setup and the
// in-game Display Settings page (the game's dialogs): a near-black panel in a gold frame, cream
// text, the ready action on an amber band. SDL3 and Dear ImGui, as the game uses; keyboard and
// gamepad work too (a Steam Deck in Game Mode).
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "imgui.h"
#include "imgui_impl_sdl3.h"
#include "imgui_impl_sdlrenderer3.h"

#include "convert.h"

namespace fs = std::filesystem;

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
DECEPTION_EMBED(saves_title_font_ttf, DECEPTION_TITLE_FONT_PATH)
DECEPTION_EMBED(saves_text_font_ttf, DECEPTION_TEXT_FONT_PATH)
extern "C" const unsigned char saves_title_font_ttf[], saves_title_font_ttf_end[];
extern "C" const unsigned char saves_text_font_ttf[], saves_text_font_ttf_end[];

namespace {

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

// Layout in 96-dpi units, as the setup's: the window is kWidth x kHeight.
constexpr float kWidth = 640.0f, kHeight = 600.0f;

float scale = 1.0f;
float S(float v) { return v * scale; }

ImFont* title_font = nullptr;
ImFont* text_font = nullptr;
constexpr float kTitleSize = 28.0f, kTextSize = 17.0f, kSmallSize = 15.0f;

// --- drawing: the setup's Canvas (frame, rule, band, ornament) on an ImGui draw list ---

void Diamond(ImDrawList* dl, ImVec2 c, float r, ImU32 col) {
    dl->AddQuadFilled({c.x, c.y - r}, {c.x + r, c.y}, {c.x, c.y + r}, {c.x - r, c.y}, col);
}
void Rule(ImDrawList* dl, float x0, float x1, float y) {
    dl->AddLine({x0, y}, {x1, y}, Ink::Gold, S(1.2f));
    Diamond(dl, {x0, y}, S(3.0f), Ink::Gold);
    Diamond(dl, {x1, y}, S(3.0f), Ink::Gold);
    Diamond(dl, {(x0 + x1) * 0.5f, y}, S(4.5f), Ink::GoldHi);
}
// A scrolled flourish in a frame's corner (cx, cy), curling inward along (sx, sy).
void Flourish(ImDrawList* dl, float cx, float cy, float sx, float sy) {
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
void Frame(ImDrawList* dl, ImVec2 a, ImVec2 b) {
    const float in = S(5.0f);
    dl->AddRect(a, b, Ink::GoldHi, 0, 0, S(2.2f));
    dl->AddRect({a.x + in, a.y + in}, {b.x - in, b.y - in}, Ink::GoldDim, 0, 0, S(1.0f));
    Flourish(dl, a.x, a.y, 1, 1);
    Flourish(dl, b.x, a.y, -1, 1);
    Flourish(dl, a.x, b.y, 1, -1);
    Flourish(dl, b.x, b.y, -1, -1);
}
// The chosen answer's band: amber, brightest in the middle, between gold lines.
void Band(ImDrawList* dl, ImVec2 a, ImVec2 b) {
    const float mid = (a.x + b.x) * 0.5f;
    dl->AddRectFilledMultiColor(a, {mid, b.y}, Ink::BandEdge, Ink::BandMid, Ink::BandMid, Ink::BandEdge);
    dl->AddRectFilledMultiColor({mid, a.y}, b, Ink::BandMid, Ink::BandEdge, Ink::BandEdge, Ink::BandMid);
    dl->AddLine(a, {b.x, a.y}, Ink::Gold, S(1.2f));
    dl->AddLine({a.x, b.y}, b, Ink::Gold, S(1.2f));
}
// A gold lance pointing at the band (dir 1 points right), a crescent behind its tip, diamonds.
void Ornament(ImDrawList* dl, float tx, float ty, float size, int dir) {
    const float d = float(dir), w = S(1.4f);
    dl->AddLine({tx - d * size * 1.6f, ty}, {tx - d * size * 0.35f, ty}, Ink::GoldHi, w);
    const float cx = tx - d * size * 0.95f, r = size * 0.42f;
    const float from = dir > 0 ? 99.0f : -81.0f;
    dl->PathArcTo({cx, ty}, r, from * 3.14159265f / 180.0f, (from + 162.0f) * 3.14159265f / 180.0f, 16);
    dl->PathStroke(Ink::GoldHi, 0, w);
    Diamond(dl, {cx, ty}, size * 0.16f, Ink::GoldHi);
    Diamond(dl, {tx - d * size * 0.25f, ty}, size * 0.2f, Ink::GoldHi);
}
void Text(ImDrawList* dl, ImFont* font, float size, ImVec2 at, ImU32 col, const std::string& s, float wrap = 0.0f) {
    dl->AddText(font, S(size), at, col, s.c_str(), nullptr, wrap);
}
ImVec2 Measure(ImFont* font, float size, const std::string& s, float wrap = 0.0f) {
    return font->CalcTextSizeA(S(size), FLT_MAX, wrap, s.c_str());
}
void Centered(ImDrawList* dl, ImFont* font, float size, ImVec2 a, ImVec2 b, ImU32 col, const std::string& s) {
    const ImVec2 m = Measure(font, size, s);
    Text(dl, font, size, {std::floor((a.x + b.x - m.x) * 0.5f), std::floor((a.y + b.y - m.y) * 0.5f)}, col, s);
}

// --- widgets ---

// A button drawn as the setup's: `primary` on the amber band between ornaments, else a dark gold
// outline (`small`: a Browse box).
bool Button(const char* id, const std::string& label, ImVec2 at, ImVec2 size, bool primary, bool small, bool enabled = true) {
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

// One of PS4 / PS3 / PS Vita / PC port, the chosen one on the band.
bool PlatformRow(const char* id, int& value, ImVec2 at, float width) {
    bool changed = false;
    const float n = float(saves::PlatformCount), gap = S(8.0f), w = (width - gap * (n - 1.0f)) / n, h = S(30.0f);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    for (int p = 0; p < saves::PlatformCount; ++p) {
        const ImVec2 a{at.x + p * (w + gap), at.y}, b{a.x + w, a.y + h};
        ImGui::SetCursorScreenPos(a);
        ImGui::PushID(id);
        ImGui::PushID(p);
        if (ImGui::InvisibleButton("##p", {w, h})) {
            changed = value != p;
            value = p;
        }
        const bool hover = ImGui::IsItemHovered() || ImGui::IsItemFocused();
        ImGui::PopID();
        ImGui::PopID();
        if (value == p) {
            Band(dl, a, b);
        } else {
            dl->AddRectFilled(a, b, Ink::Field);
            dl->AddRect(a, b, hover ? Ink::Gold : Ink::GoldDim, 0, 0, hover ? S(1.6f) : S(1.0f));
        }
        Centered(dl, text_font, kTextSize, a, b, value == p ? Ink::Text : hover ? Ink::Text : Ink::Dim,
                 saves::PlatformNames[p]);
    }
    return changed;
}

// A gold check box with its label.
bool Check(const char* id, const std::string& label, bool& value, ImVec2 at, bool enabled) {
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
    if (value && enabled) {
        const ImVec2 pts[3] = {{a.x + S(4), a.y + S(9)}, {a.x + S(8), a.y + S(13)}, {a.x + S(14), a.y + S(4)}};
        dl->AddPolyline(pts, 3, Ink::GoldHi, 0, S(2.0f));
    }
    Text(dl, text_font, kTextSize, {b.x + S(10), at.y + (S(26) - m.y) * 0.5f}, enabled ? Ink::Help : Ink::Off, label);
    return pressed;
}

// A path field: the edit in a dark box with a dark gold line.
bool PathField(const char* id, std::string& path, ImVec2 at, float width) {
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

// --- state ---

struct State {
    int from = saves::PS3, to = saves::PC;
    std::string source, output;
    std::string release;     // the folder of this exe (the PC port's, when it sits there)
    std::string port_saves;  // the PC port's save folder from paths.ini, else empty
    std::string console_out; // where console saves go by default
    saves::Scan scan;
    bool want[saves::KindCount] = {true, true};
    std::vector<std::string> result;
    std::string status;
    bool status_bad = false;
};
State st;

// Folder dialogs answer on another thread: their choice waits here for the next frame.
std::mutex dialog_mutex;
std::string dialog_choice;
int dialog_target = 0; // 1 source, 2 output

void SDLCALL OnFolder(void* userdata, const char* const* list, int) {
    if (!list || !list[0]) return; // an error, or cancelled
    std::scoped_lock lock{dialog_mutex};
    dialog_choice = list[0];
    dialog_target = int(reinterpret_cast<intptr_t>(userdata));
}

// The Vita's settings file is laid out differently from the other three's.
bool SettingsAllowed() {
    return (st.from == saves::Vita) == (st.to == saves::Vita);
}

void Rescan() {
    st.scan = {};
    st.result.clear();
    if (!st.source.empty()) st.scan = saves::Find(saves::Platform(st.from), saves::Path(st.source));
}

void ChooseSource(const std::string& folder) {
    st.source = folder;
    if (const int found = saves::Detect(saves::Path(folder)); found >= 0) st.from = found;
    Rescan();
    st.status.clear();
}

void DefaultOutput() {
    st.output = st.to == saves::PC ? st.port_saves : st.console_out;
}

void Convert() {
    std::vector<saves::Item> items;
    for (const saves::Item& item : st.scan.items) {
        if (st.want[item.kind] && (item.kind != saves::Settings || SettingsAllowed())) items.push_back(item);
    }
    std::string error;
    st.result = saves::Write(saves::Platform(st.to), saves::Path(st.output), items, error);
    if (!error.empty()) {
        st.status = error;
        st.status_bad = true;
        return;
    }
    st.status = std::string("Done. ") + saves::HowToUse(saves::Platform(st.to));
    st.status_bad = false;
}

// --- the page ---

void Page(SDL_Window* window) {
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(vp->Pos);
    ImGui::SetNextWindowSize(vp->Size);
    ImGui::Begin("##saves", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = vp->Pos;
    auto P = [&](float x, float y) { return ImVec2(o.x + S(x), o.y + S(y)); };
    dl->AddRectFilled(o, {o.x + vp->Size.x, o.y + vp->Size.y}, Ink::Back);
    const ImVec2 pa = P(14, 14), pb = P(kWidth - 14, 478);
    dl->AddRectFilled(pa, pb, Ink::Panel);
    Frame(dl, pa, pb);
    Centered(dl, title_font, kTitleSize, P(0, 24), P(kWidth, 58), Ink::Title, "SAVE CONVERTER");
    Rule(dl, S(kWidth * 0.28f), S(kWidth * 0.72f), S(66));
    Centered(dl, text_font, kSmallSize, P(0, 70), P(kWidth, 90), Ink::Dim, "Deception IV: The Nightmare Princess");

    const float left = 44, right = kWidth - 44, field = 58, browse = 480;
    // Row 1: the saves to convert.
    dl->AddRect(P(left, 98), P(right, 238), Ink::Hair, 0, 0, S(1.0f));
    Text(dl, text_font, kTextSize, P(field, 104), Ink::Text, "CONVERT FROM");
    if (PlatformRow("from", st.from, P(field, 130), S(right - 14 - field))) Rescan();
    if (PathField("##source", st.source, P(field, 170), S(browse - field - 10))) Rescan();
    if (Button("##browse_src", "Browse...", P(browse, 170), {S(right - 14 - browse), S(28)}, false, true))
        SDL_ShowOpenFolderDialog(OnFolder, reinterpret_cast<void*>(intptr_t(1)), window,
                                 st.source.empty() ? nullptr : st.source.c_str(), false);
    {
        std::string found;
        bool ok = !st.scan.items.empty();
        if (st.source.empty()) {
            found = st.from == saves::PC ? "Your PC port save folder" : "Choose the folder with the decrypted saves, or drop it here";
            ok = true;
        } else if (!ok) {
            found = std::string("No ") + saves::PlatformNames[st.from] + " saves of the game found here";
        } else {
            for (const auto& item : st.scan.items) found += std::string(found.empty() ? "Found: " : ", ") + saves::KindNames[item.kind];
            if (!st.scan.notes.empty()) found += "  (" + std::to_string(st.scan.notes.size()) + " replay/quest files skipped)";
        }
        Text(dl, text_font, kSmallSize, P(field, 208), ok ? Ink::Good : Ink::Bad, found);
    }

    // Row 2: where they go.
    dl->AddRect(P(left, 248), P(right, 380), Ink::Hair, 0, 0, S(1.0f));
    Text(dl, text_font, kTextSize, P(field, 254), Ink::Text, "CONVERT TO");
    if (PlatformRow("to", st.to, P(field, 280), S(right - 14 - field))) {
        DefaultOutput();
        st.result.clear();
        st.status.clear();
    }
    PathField("##output", st.output, P(field, 320), S(browse - field - 10));
    if (Button("##browse_out", "Browse...", P(browse, 320), {S(right - 14 - browse), S(28)}, false, true))
        SDL_ShowOpenFolderDialog(OnFolder, reinterpret_cast<void*>(intptr_t(2)), window,
                                 st.output.empty() ? nullptr : st.output.c_str(), false);
    Text(dl, text_font, kSmallSize, P(field, 354), st.to == saves::PC && st.output.empty() ? Ink::Bad : Ink::Dim,
         st.to == saves::PC ? (st.output.empty() ? "PC port save folder not found: run deception-setup, or browse to it"
                                                 : "The PC port's save folder (backed up first)")
                            : "A folder for the converted files");

    // Row 3: what to convert.
    bool have[saves::KindCount] = {};
    for (const auto& item : st.scan.items) have[item.kind] = true;
    Check("##progress", "Game progress", st.want[saves::Progress], P(field, 392), have[saves::Progress]);
    Check("##settings", SettingsAllowed() ? "Settings" : "Settings (the PS Vita's differ)", st.want[saves::Settings],
          P(field + 200, 392), have[saves::Settings] && SettingsAllowed());

    // Help for the target, or the result.
    std::string help = st.status.empty() ? saves::HowToUse(saves::Platform(st.to)) : st.status;
    Text(dl, text_font, kSmallSize, P(field, 428), st.status_bad ? Ink::Bad : st.status.empty() ? Ink::Dim : Ink::Good,
         help, S(right - field - 14));

    // The results under the panel, then the buttons.
    float y = 486;
    for (const std::string& line : st.result) {
        if (y > 540) break;
        Centered(dl, text_font, kSmallSize, P(0, y), P(kWidth, y + 18), Ink::Help, line);
        y += 18;
    }
    if (st.result.empty()) Rule(dl, S(40), S(kWidth - 40), S(534));

    bool any = false;
    for (const auto& item : st.scan.items) any |= st.want[item.kind] && (item.kind != saves::Settings || SettingsAllowed());
    const bool ready = any && !st.output.empty();
    if (Button("##convert", "Convert", P(kWidth / 2 - 220, 550), {S(230), S(36)}, true, false, ready)) Convert();
    if (Button("##exit", "Exit", P(kWidth / 2 + 30, 550), {S(190), S(36)}, false, false)) {
        SDL_Event quit{};
        quit.type = SDL_EVENT_QUIT;
        SDL_PushEvent(&quit);
    }
    ImGui::End();
}

void Style() {
    ImGuiStyle& s = ImGui::GetStyle();
    s.WindowPadding = {0, 0};
    s.WindowBorderSize = 0;
    s.FrameRounding = 0;
    s.Colors[ImGuiCol_NavCursor] = ImGui::ColorConvertU32ToFloat4(Ink::GoldHi);
    s.Colors[ImGuiCol_Text] = ImGui::ColorConvertU32ToFloat4(Ink::Text);
}

} // namespace

int main(int argc, char** argv) {
    SDL_SetHint(SDL_HINT_VIDEO_WAYLAND_PREFER_LIBDECOR, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Save Converter", SDL_GetError(), nullptr);
        return 1;
    }
    const SDL_DisplayID display = SDL_GetPrimaryDisplay();
    scale = std::max(1.0f, SDL_GetDisplayContentScale(display));
    SDL_Window* window = SDL_CreateWindow("Deception Save Converter", int(S(kWidth)), int(S(kHeight)), 0);
    SDL_Renderer* renderer = window ? SDL_CreateRenderer(window, nullptr) : nullptr;
    if (!renderer) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Save Converter", SDL_GetError(), nullptr);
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
    text_font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(saves_text_font_ttf),
                                               int(saves_text_font_ttf_end - saves_text_font_ttf), S(kTextSize), &cfg);
    title_font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(saves_title_font_ttf),
                                                int(saves_title_font_ttf_end - saves_title_font_ttf), S(kTitleSize), &cfg);
    io.FontDefault = text_font;
    Style();
    ImGui_ImplSDL3_InitForSDLRenderer(window, renderer);
    ImGui_ImplSDLRenderer3_Init(renderer);

    // Defaults: the PC port beside this exe (its save folder), console saves into "Converted saves".
    if (const char* base = SDL_GetBasePath()) st.release = base;
    st.port_saves = saves::Utf8(saves::PortSaveFolder(saves::Path(st.release)));
    st.console_out = saves::Utf8(saves::Path(st.release) / "Converted saves");
    DefaultOutput();
    if (argc > 1) ChooseSource(argv[1]); // a folder dropped on the exe

    for (bool running = true; running;) {
        SDL_Event e;
        while (SDL_PollEvent(&e)) {
            ImGui_ImplSDL3_ProcessEvent(&e);
            if (e.type == SDL_EVENT_QUIT || e.type == SDL_EVENT_WINDOW_CLOSE_REQUESTED) running = false;
            if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) ChooseSource(e.drop.data); // a folder dropped on the window
        }
        {
            std::scoped_lock lock{dialog_mutex};
            if (dialog_target == 1) ChooseSource(dialog_choice);
            if (dialog_target == 2) st.output = dialog_choice;
            dialog_target = 0;
        }
        ImGui_ImplSDLRenderer3_NewFrame();
        ImGui_ImplSDL3_NewFrame();
        ImGui::NewFrame();
        Page(window);
        ImGui::Render();
        SDL_SetRenderDrawColor(renderer, 0x0b, 0x08, 0x06, 255);
        SDL_RenderClear(renderer);
        ImGui_ImplSDLRenderer3_RenderDrawData(ImGui::GetDrawData(), renderer);
        // DECEPTION_SAVES_SCREENSHOT=<file.bmp>: the window after a few frames, then quit (checks).
        static const char* shot = SDL_getenv("DECEPTION_SAVES_SCREENSHOT");
        static int frames = 0;
        if (shot && ++frames == 4) {
            if (SDL_Surface* pixels = SDL_RenderReadPixels(renderer, nullptr)) {
                SDL_SaveBMP(pixels, shot);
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
    SDL_Quit();
    return 0;
}
