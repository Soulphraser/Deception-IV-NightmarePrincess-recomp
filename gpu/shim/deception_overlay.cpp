// SPDX-License-Identifier: GPL-2.0-or-later
// The system UI the PS4 draws over a game (save list, text entry, trophy and screenshot notices) and
// the shader-cache notes, drawn with Dear ImGui by the presenter after the game frame.
#include "deception_overlay.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <cfloat>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#include "deception_graphics.h"
#include "deception_log.h"
#include "deception_settings.h"
#include "deception_update.h"
#include "imgui.h"
#include "imgui_internal.h" // RegisterUserTexture (save pictures)
#include "imgui_impl_vulkan.h"
#include "deception_art.h"
#include "deception_icons.h"
#include "video_core/renderdoc.h"
#include "../deception_gpu.h"
#include "video_core/renderer_vulkan/vk_instance.h"
#include "video_core/renderer_vulkan/vk_scheduler.h"

// The overlay's fonts, embedded from third_party/fonts: DejaVu Sans (Bitstream Vera license) for
// the PS4's system UI, and for the pages drawn like the game's menus Cinzel Bold (headings, like the
// game's Roman capitals) and Josefin Slab SemiBold (rows and sentences, like its light slab serif),
// both SIL Open Font License.
#ifdef _WIN32
#define DECEPTION_EMBED(name, path)                                                                    \
    asm(".section .rdata,\"dr\"\n.balign 16\n.global " #name "\n" #name ":\n.incbin \"" path "\"\n"     \
        ".global " #name "_end\n" #name "_end:\n.text\n");
#else
#define DECEPTION_EMBED(name, path)                                                                    \
    asm(".section .rodata\n.balign 16\n.hidden " #name "\n.global " #name "\n" #name ":\n.incbin \"" path \
        "\"\n.hidden " #name "_end\n.global " #name "_end\n" #name "_end:\n.previous\n");
#endif
DECEPTION_EMBED(deception_font_ttf, DECEPTION_FONT_PATH)
DECEPTION_EMBED(deception_title_font_ttf, DECEPTION_TITLE_FONT_PATH)
DECEPTION_EMBED(deception_text_font_ttf, DECEPTION_TEXT_FONT_PATH)
extern "C" int runtime_recorder_save(void); // src/runtime_recorder.c
extern "C" const char* runtime_file_user_dir(void);
extern "C" const unsigned char deception_font_ttf[], deception_font_ttf_end[];
extern "C" const unsigned char deception_title_font_ttf[], deception_title_font_ttf_end[];
extern "C" const unsigned char deception_text_font_ttf[], deception_text_font_ttf_end[];

namespace DeceptionOverlay {

namespace {

std::mutex imgui_mutex; // the ImGui context: window thread (input) and present thread
bool initialized = false;
float base_scale = 1.0f;

namespace Ink {
constexpr ImVec4 Rgb(int r, int g, int b, float a = 1.0f) { return ImVec4(r / 255.0f, g / 255.0f, b / 255.0f, a); }
constexpr ImVec4 Bg = Rgb(0x10, 0x12, 0x16), Panel = Rgb(0x18, 0x1b, 0x21), Card = Rgb(0x1f, 0x23, 0x2b);
constexpr ImVec4 Line = Rgb(0x2e, 0x34, 0x3f), Text = Rgb(0xe8, 0xea, 0xee), Muted = Rgb(0x8c, 0x93, 0xa0);
constexpr ImVec4 Accent = Rgb(0x3d, 0x7c, 0xd9), AccentDeep = Rgb(0x1c, 0x33, 0x55);
} // namespace Ink

std::atomic<bool> loading{false};
std::atomic<u32> loading_done{0}, loading_total{0};
std::atomic<u32> background_done{0}, background_total{0};
std::atomic<u32> prefetch_done{0}, prefetch_total{0};
std::atomic<s64> prefetch_until{0}; // "ready" stays this long after the last program
// Shader translations: in progress, and started since the note last appeared.
std::atomic<u32> compile_pending{0}, compile_count{0}, compile_waits{0};
std::atomic<s64> compile_until{0};
// A short message in the lower right corner (trophy, screenshot), shown until notice_until.
std::mutex notice_mutex;
std::string notice_text;
std::atomic<s64> notice_until{0}; // steady_clock milliseconds
// The game's text dialog (SetTextEntry), guarded by imgui_mutex.
bool text_entry_active = false;
std::string text_entry_prompt, text_entry_text;
// The game's save list (sceSaveDataDialog): a choice made with the arrows/D-pad.
std::atomic<bool> choice_active{false};
std::string choice_title;
std::string choice_preview_label;
std::vector<std::string> choice_items;
int choice_index = 0;
std::atomic<int> choice_result{-1}; // -1 open, -2 cancelled, else the chosen index
// Save pictures: decoded by BeginChoice, made textures on the present thread (null = none).
// Closed lists' textures wait in choice_retired until the backend has destroyed them.
std::vector<DeceptionPng::Image> choice_pictures;
std::vector<ImTextureData*> choice_textures, choice_retired;
std::atomic<bool> choice_retiring{false};
// The start-up picture (SetSplash): decoded at start, made a texture on the present thread (both
// guarded by imgui_mutex), retired through choice_retired once faded out.
enum SplashState : int { SplashNone, SplashShown, SplashFading, SplashDone };
constexpr s64 kSplashFadeMs = 400, kSplashMaxMs = 60000;
DeceptionPng::Image splash_picture;
ImTextureData* splash_texture = nullptr;
std::atomic<int> splash_state{SplashNone}, splash_lit_frames{0};
std::atomic<s64> splash_since{0}, splash_fade_from{0};
std::chrono::steady_clock::time_point last_present{};
// The Display Settings panel (Esc or F10, or Select or Start held for 1.5 s: src/runtime_pad.c). The
// row and dirty flag are guarded by imgui_mutex; the values live in DeceptionSettings.
std::atomic<bool> display_open{false};

int display_row = 0;
// Where the panel drew its rows (viewport pixels), for the mouse; imgui_mutex held. value_x: where
// each row's value starts (its left arrow is just before it).
struct DisplayHit {
    float x0 = 0, x1 = 0, panel_y0 = 0, panel_y1 = 0, panel_x0 = 0, panel_x1 = 0;
    float y0[32] = {}, y1[32] = {}, value_x[32] = {};
    int rows = 0;
    float tab_y0 = 0, tab_y1 = 0, tab_x0[8] = {}, tab_x1[8] = {};
} display_hit;
bool display_dirty = false;
// A window size being chosen on the panel: the window takes it once the row has rested for a
// second (or the panel closes), not at each step. {0, 0} when none.
std::pair<int, int> pending_resolution{0, 0};
std::chrono::steady_clock::time_point pending_since{};
// The same for VSync (0 on, 1 off, 2 off with tearing; -1 none): each change rebuilds the swapchain,
// and many of them in quick succession (the mouse wheel over the row) lost the GPU device.
int pending_vsync = -1;
std::chrono::steady_clock::time_point pending_vsync_since{};
constexpr auto kResolutionSettle = std::chrono::seconds(1);
// The exit prompt (F4, or Select+Start: src/runtime_pad.c); its focus (0 No, 1 Yes) is
// guarded by imgui_mutex.
std::atomic<bool> exit_open{false};
int exit_focus = 0;
// The same prompt asks to restart when the settings page closes with a change that only a start
// applies: `exit_restart` lists what (empty: the exit question). A declined list isn't asked again
// until it changes. Guarded by imgui_mutex too.
std::string exit_restart, restart_declined;
bool exit_sixty = false; ///< or it asks before the experimental 60 FPS is turned on
std::atomic<bool> restart_wanted{false};
float exit_hit_x0 = 0, exit_hit_x1 = 0, exit_hit_y[3] = {}; ///< its answers, for the mouse (viewport pixels)
// Trophies (src/runtime_services.c, deception_gpu_set_trophy): the game's list for the Trophies
// page (F2, or the Display Settings row) and the unlock cards, guarded by trophy_mutex.
struct Trophy {
    int id = 0, grade = 3; ///< 0 platinum, 1 gold, 2 silver, 3 bronze
    std::string title, detail;
    bool unlocked = false;
};
std::mutex trophy_mutex;
std::vector<Trophy> trophies;          ///< by id
std::vector<int> trophy_cards;         ///< ids of unlock cards still to show, the first on screen
std::atomic<s64> trophy_card_since{0}; ///< when the first card appeared (0: not yet)
constexpr s64 kTrophyCardMs = 6000;
std::atomic<bool> trophies_open{false};
// The Software Manual page (sceWebBrowserDialogOpenForPredeterminedContent): the manual is open in
// the web browser; the game waits until the player backs out. manual_url guarded by imgui_mutex.
std::atomic<bool> manual_open{false};
std::string manual_url;
int trophy_focus = 0; ///< imgui_mutex held
enum DisplayRow : int {
    RowMode, RowResolution, RowMonitor, RowVsync, RowGameFps, RowInternal, RowUpscale, RowAntiAliasing, RowAnisotropy, RowShadows, RowFps,
    RowSharpen, RowBrightness, RowContrast, RowSaturation, RowPictureReset,
    RowVolume, RowMute, RowSpeakers, RowTrophySound,
    RowIcons, RowDeadzone, RowVibration,
    RowBackups, RowScreenshot, RowTrophies, RowUpdate, RowUpdateCheck, RowRecorder, RowRecorderSave, RowCount
};
// The settings page's tabs (L1/R1, Q/E or the mouse) and the rows of each; display_row counts within
// the tab shown. Both are guarded by imgui_mutex.
struct DisplayTab {
    const char* name;
    std::vector<int> rows;
    int split = 0; ///< the row a second part starts at, under a heading of its own; 0 none
    const char* part = "";
};
const std::array<DisplayTab, 5> DisplayTabs{{
    {"Display", {RowMode, RowResolution, RowMonitor, RowVsync, RowFps}},
    {"Graphics", {RowInternal, RowUpscale, RowAntiAliasing, RowAnisotropy, RowShadows,
                  RowBrightness, RowContrast, RowSaturation, RowSharpen, RowPictureReset}, 5, "Picture"},
    {"Audio", {RowVolume, RowMute, RowSpeakers, RowTrophySound}},
    {"Controls", {RowIcons, RowDeadzone, RowVibration}},
    {"Extras", {RowTrophies, RowScreenshot, RowBackups, RowUpdate, RowUpdateCheck, RowRecorder, RowRecorderSave, RowGameFps}, 7, "Experimental"},
}};
int display_tab = 0;
void OpenPrompt(std::string restart = {}, bool sixty = false);
// The problem recorder's last 30 seconds, with a screenshot; false when it is off.
bool SaveRecording() {
    if (!runtime_recorder_save()) return false;
    VideoCore::RequestScreenshot(VideoCore::ScreenshotRequest::GameOnly);
    return true;
}
const std::vector<int>& TabRows() { return DisplayTabs[size_t(display_tab)].rows; }
int startup_audio_channels = -1; ///< the speakers the game opened its sound with
// The pages' fonts (InitImGui): headings, and rows and sentences.
ImFont* title_font = nullptr;
ImFont* text_font = nullptr;

// The colours of the game's dialogs ("You will lose your current save data. Continue?"), as measured in them:
// grey text on black, in a gold frame, the chosen answer amber between two gold ornaments.
namespace PageInk {
constexpr ImU32 Rgb(int r, int g, int b, int a = 255) { return IM_COL32(r, g, b, a); }
constexpr ImU32 Shade = Rgb(0x00, 0x00, 0x00, 0xb4), Panel = Rgb(0x00, 0x00, 0x00, 0xf4);
constexpr ImU32 GoldHi = Rgb(0xd6, 0x9c, 0x4c), Gold = Rgb(0x8e, 0x62, 0x2a), GoldDim = Rgb(0x31, 0x1c, 0x0b);
constexpr ImU32 Hair = Rgb(0x31, 0x1c, 0x0b, 0xd0), BarMid = Rgb(0x26, 0x16, 0x08, 0xf0), BarEdge = Rgb(0x4a, 0x26, 0x0a, 0xf0);
constexpr ImU32 Text = Rgb(0xdc, 0xd8, 0xd0), TextDim = Rgb(0x9a, 0x98, 0x94), Title = Rgb(0xd6, 0xac, 0x66);
constexpr ImU32 Help = Rgb(0xb5, 0xb5, 0xb5), Shadow = Rgb(0x00, 0x00, 0x00, 0xd0), IconFill = Rgb(0x02, 0x02, 0x02, 0xff);
constexpr ImU32 IconRing = Rgb(0x4e, 0x36, 0x1e);
// A setting that does not apply in the current mode: greyed out and passed over by Up/Down.
constexpr ImU32 TextOff = Rgb(0x4c, 0x4a, 0x47);
} // namespace PageInk

s64 NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

// The game's text dialog: what is typed, and how to finish (keyboard or controller).
void TextEntryBox() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.42f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSizeConstraints(ImVec2(viewport->WorkSize.x * 0.32f, 0.0f),
                                        ImVec2(viewport->WorkSize.x * 0.8f, FLT_MAX));
    ImGui::SetNextWindowBgAlpha(0.92f);
    ImGui::Begin("##text_entry", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::TextColored(Ink::Accent, "%s", text_entry_prompt.c_str());
    ImGui::Separator();
    ImGui::SetWindowFontScale(1.4f);
    ImGui::Text("%s_", text_entry_text.c_str());
    ImGui::SetWindowFontScale(1.0f);
    ImGui::Separator();
    ImGui::TextDisabled("Keyboard: type, Backspace to erase, Enter = OK, Esc = cancel");
    ImGui::TextDisabled("Controller: Cross (A) = OK, Circle (B) = cancel");
    ImGui::End();
}

// One save (or one answer) of the game's save list as a card: its picture on the left when the list
// has pictures, then its lines: the first is the name, the rest in grey. `draw` false only
// measures. Returns the card's height.
float SaveCard(ImVec2 at, float width, const std::string& text, ImTextureData* picture, bool pictures, bool selected,
               bool draw) {
    const float px = base_scale;
    const float pad = 12.0f * px, gap = 16.0f * px;
    const ImVec2 picture_size(192.0f * px, 108.0f * px);
    ImFont* font = ImGui::GetFont();
    const float size = ImGui::GetFontSize(), name_size = size * 1.15f;
    const float text_x = pad + (pictures ? picture_size.x + gap : 0.0f);
    const float wrap = std::max(width - text_x - pad, 40.0f * px);
    std::vector<std::string_view> lines;
    for (size_t start = 0; start <= text.size();) {
        const size_t end = std::min(text.find('\n', start), text.size());
        lines.emplace_back(text.data() + start, end - start);
        start = end + 1;
    }
    const auto line_gap = [&](size_t i) { return i == 0 && lines.size() > 1 ? 4.0f * px : 1.0f * px; };
    float text_h = 0.0f;
    for (size_t i = 0; i < lines.size(); ++i) {
        const char* begin = lines[i].data();
        text_h += font->CalcTextSizeA(i == 0 ? name_size : size, FLT_MAX, wrap, begin, begin + lines[i].size()).y +
                  line_gap(i);
    }
    const float height = std::max(pictures ? picture_size.y : 0.0f, text_h) + pad * 2.0f;
    if (!draw) {
        return height;
    }
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 max(at.x + width, at.y + height);
    const float rounding = 6.0f * px;
    dl->AddRectFilled(at, max, ImGui::GetColorU32(selected ? Ink::AccentDeep : Ink::Card), rounding);
    dl->AddRect(at, max, ImGui::GetColorU32(selected ? Ink::Accent : Ink::Line), rounding, 0,
                (selected ? 2.0f : 1.0f) * px);
    if (pictures) {
        const ImVec2 p0(at.x + pad, at.y + (height - picture_size.y) * 0.5f);
        const ImVec2 p1(p0.x + picture_size.x, p0.y + picture_size.y);
        if (picture) {
            dl->AddImage(picture->GetTexRef(), p0, p1);
        } else { // the new save: no picture yet
            dl->AddRectFilled(p0, p1, ImGui::GetColorU32(Ink::Panel), 4.0f * px);
        }
        dl->AddRect(p0, p1, ImGui::GetColorU32(Ink::Line), 4.0f * px, 0, 1.0f * px);
    }
    float y = at.y + (height - text_h) * 0.5f;
    for (size_t i = 0; i < lines.size(); ++i) {
        const float s = i == 0 ? name_size : size;
        const char* begin = lines[i].data();
        const char* end = begin + lines[i].size();
        dl->AddText(font, s, ImVec2(at.x + text_x, y), ImGui::GetColorU32(i == 0 ? Ink::Text : Ink::Muted), begin,
                    end, wrap);
        y += font->CalcTextSizeA(s, FLT_MAX, wrap, begin, end).y + line_gap(i);
    }
    return height;
}

// The game's save list (sceSaveDataDialog): the action as the heading, then a card per save.
// Asked to overwrite, the new save is shown first (its picture and the details of the one it
// replaces), then the answers.
void ChoiceBox() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float px = base_scale;
    const float width = std::min(760.0f * px, viewport->WorkSize.x * 0.92f);
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(width, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.97f);
    ImGui::Begin("##choice", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    const bool confirm = !choice_preview_label.empty();
    const size_t details = confirm ? choice_title.find("\n\n") : std::string::npos;
    ImGui::PushTextWrapPos(0.0f);
    ImGui::SetWindowFontScale(1.5f);
    ImGui::TextColored(Ink::Text, "%s", choice_title.substr(0, details).c_str());
    ImGui::SetWindowFontScale(1.0f);
    ImGui::PopTextWrapPos();
    ImGui::Separator();
    const float inner = ImGui::GetContentRegionAvail().x;
    const float card_gap = 8.0f * px;
    if (confirm) {
        std::string text = choice_preview_label;
        if (details != std::string::npos) text += "\n" + choice_title.substr(details + 2);
        ImTextureData* preview = choice_textures.size() > choice_items.size() ? choice_textures.back() : nullptr;
        const float h = SaveCard(ImGui::GetCursorScreenPos(), inner, text, preview, true, false, true);
        ImGui::Dummy(ImVec2(inner, h + card_gap));
    }
    const int count = int(choice_items.size());
    const size_t listed = std::min(choice_textures.size(), choice_items.size());
    const bool pictures = !confirm && std::any_of(choice_textures.begin(), choice_textures.begin() + listed,
                                                  [](ImTextureData* tex) { return tex != nullptr; });
    const auto picture_of = [&](int i) { return pictures && i < int(listed) ? choice_textures[i] : nullptr; };
    float total = 0.0f;
    for (int i = 0; i < count; ++i) {
        total += SaveCard(ImVec2(), inner, choice_items[i], picture_of(i), pictures, false, false) +
                 (i + 1 < count ? card_gap : 0.0f);
    }
    // A long list scrolls in its own area, between the heading and the keys.
    const float most = viewport->WorkSize.y * 0.86f - ImGui::GetCursorPosY() - ImGui::GetFrameHeightWithSpacing() * 2.0f;
    ImGui::BeginChild("##saves", ImVec2(inner, std::min(total, std::max(most, 120.0f * px))), ImGuiChildFlags_None,
                      ImGuiWindowFlags_NoScrollbar | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav);
    ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ImVec2(ImGui::GetStyle().ItemSpacing.x, 0.0f));
    for (int i = 0; i < count; ++i) {
        const bool selected = i == choice_index;
        const float h = SaveCard(ImGui::GetCursorScreenPos(), inner, choice_items[i], picture_of(i), pictures,
                                 selected, true);
        ImGui::Dummy(ImVec2(inner, h));
        if (selected) {
            ImGui::SetScrollHereY(0.5f);
        }
        if (i + 1 < count) {
            ImGui::Dummy(ImVec2(inner, card_gap));
        }
    }
    ImGui::PopStyleVar();
    ImGui::EndChild();
    ImGui::Spacing();
    ImGui::TextDisabled("Up/Down or D-pad: choose   Enter or Cross (A): OK   Esc or Circle (B): cancel");
    ImGui::End();
}

template <typename T, std::size_t N>
int StepValue(const std::array<T, N>& values, int current, int delta) {
    const int i = DeceptionGraphics::IndexOf(values, current, 0);
    return values[(i + delta + int(N)) % int(N)];
}

// imgui_mutex held: the resolution the panel shows, the one being chosen or the window's.
std::pair<int, int> ShownResolution() {
    const auto& s = DeceptionSettings::Get();
    return pending_resolution.first ? pending_resolution
                                    : std::pair<int, int>{s.window_width.load(), s.window_height.load()};
}

// imgui_mutex held: hands the chosen window size to the window (which follows window_width and
// window_height) once it has rested for kResolutionSettle, or at once with `now`.
void SettleResolution(bool now) {
    if (pending_vsync >= 0 &&
        (now || std::chrono::steady_clock::now() - pending_vsync_since >= kResolutionSettle)) {
        auto& s = DeceptionSettings::Get();
        s.vsync = pending_vsync == 0;
        s.tearing = pending_vsync == 2;
        pending_vsync = -1;
    }
    if (!pending_resolution.first ||
        (!now && std::chrono::steady_clock::now() - pending_since < kResolutionSettle)) {
        return;
    }
    auto& s = DeceptionSettings::Get();
    s.window_width = pending_resolution.first;
    s.window_height = pending_resolution.second;
    pending_resolution = {0, 0};
}

// imgui_mutex held: the size the fullscreen modes show.
std::pair<int, int> ShownFullscreen() {
    const auto& s = DeceptionSettings::Get();
    if (s.fullscreen_width > 0) return {s.fullscreen_width.load(), s.fullscreen_height.load()};
    return DeceptionSettings::PickFullscreen(s.display_mode == DeceptionGraphics::Fullscreen, DeceptionSettings::Aspect16x9,
                                           {s.desktop_width, s.desktop_height}, s.modes)
        .picture;
}

// imgui_mutex held: the focused row's value one step forward (delta 1) or back (-1).
void ChangeDisplayRow(int row, int delta) {
    namespace G = DeceptionGraphics;
    auto& s = DeceptionSettings::Get();
    switch (row) {
    case RowMode: s.display_mode = (s.display_mode + delta + G::DisplayModeCount) % G::DisplayModeCount; break;
    case RowResolution: { // windowed only, listed largest first: right steps up to a larger size
        const auto& sizes = s.resolutions[DeceptionSettings::Aspect16x9];
        if (sizes.empty() || s.display_mode != G::Windowed) return;
        const std::pair<int, int> now = ShownResolution();
        int at = 0;
        while (at + 1 < int(sizes.size()) && sizes[at] > now) ++at;
        at = std::clamp(at - delta, 0, int(sizes.size()) - 1);
        pending_resolution = sizes[at];
        pending_since = std::chrono::steady_clock::now();
        break;
    }
    case RowMonitor: { // the primary, then each listed display
        const int count = int(s.monitors.size()) + 1;
        int at = 0;
        for (int i = 0; i < int(s.monitors.size()); ++i) {
            if (s.monitors[i] == s.monitor) at = i + 1;
        }
        at = (at + delta + count) % count;
        s.monitor = at == 0 ? G::PrimaryMonitor : s.monitors[at - 1];
        break;
    }
    case RowVsync: { // On, Off, Off with tearing; the swapchain takes it once the row rests
        const int shown = pending_vsync >= 0 ? pending_vsync : s.vsync ? 0 : s.tearing ? 2 : 1;
        pending_vsync = (shown + delta + 3) % 3;
        pending_vsync_since = std::chrono::steady_clock::now();
        break;
    }
    case RowSharpen: { // Off, then 10% to 100%
        const int next = std::clamp((s.sharpening ? (s.sharpness + 5) / 10 : 0) + delta, 0, 10);
        s.sharpening = next > 0;
        if (next > 0) s.sharpness = next * 10;
        break;
    }
    case RowBrightness: s.brightness = std::clamp(s.brightness + delta * 5, 50, 150); break;
    case RowContrast: s.contrast = std::clamp(s.contrast + delta * 5, 50, 150); break;
    case RowSaturation: s.saturation = std::clamp(s.saturation + delta * 10, 0, 200); break;
    case RowPictureReset:
        if (delta <= 0) return;
        s.brightness = s.contrast = s.saturation = 100;
        s.sharpening = true;
        s.sharpness = 85;
        break;
    case RowVolume: s.volume = std::clamp(s.volume + delta * 5, 0, 100); break;
    case RowMute: s.mute_unfocused = !s.mute_unfocused; break;
    case RowSpeakers: {
        constexpr int n = DeceptionSettings::AudioChannelsCount;
        s.audio_channels = (s.audio_channels + delta + n) % n;
        break;
    }
    case RowIcons: {
        constexpr int n = DeceptionSettings::ButtonIconsCount;
        s.button_icons = (s.button_icons + delta + n) % n;
        break;
    }
    case RowDeadzone: s.stick_deadzone = std::clamp(s.stick_deadzone + delta * 5, 0, 40); break;
    case RowVibration: s.vibration = std::clamp(s.vibration + delta * 10, 0, 100); break;
    case RowBackups: s.save_backups = !s.save_backups; break;
    case RowScreenshot: // Right, Enter or Cross takes one: the game's picture, without this page
        if (delta > 0) VideoCore::RequestScreenshot(VideoCore::ScreenshotRequest::GameOnly);
        return;
    case RowUpscale:
        s.upscaling = (s.upscaling + delta + DeceptionSettings::UpscalingCount) % DeceptionSettings::UpscalingCount;
        break;
    case RowInternal: { // 1080p, 1440p, 4K; the renderer switches at the next pass
        constexpr int n = DeceptionSettings::InternalResolutionCount;
        int at = 0;
        for (int i = 0; i < n; ++i) {
            if (DeceptionSettings::InternalResolutions[i] == s.internal_resolution) at = i;
        }
        s.internal_resolution = DeceptionSettings::InternalResolutions[(at + delta + n) % n];
        break;
    }
    case RowAntiAliasing:
        s.anti_aliasing =
            (s.anti_aliasing + delta + DeceptionSettings::AntiAliasingCount) % DeceptionSettings::AntiAliasingCount;
        break;
    case RowAnisotropy: { // the game's, 2x, 4x, 8x, 16x; used from the next start
        constexpr int n = DeceptionSettings::AnisotropyLevelCount;
        int at = 0;
        for (int i = 0; i < n; ++i) {
            if (DeceptionSettings::AnisotropyLevels[i] == s.anisotropy) at = i;
        }
        s.anisotropy = DeceptionSettings::AnisotropyLevels[(at + delta + n) % n];
        break;
    }
    case RowGameFps: // used from the next start; 60 only after its warning
        if (s.game_fps != 60) {
            OpenPrompt({}, true);
            return;
        }
        s.game_fps = 30;
        break;
    case RowFps: s.fps_counter = !s.fps_counter; break;
    case RowShadows: // the renderer switches at the next shadow pass
        s.shadow_quality = 1 + (s.shadow_quality - 1 + delta + DeceptionSettings::ShadowQualityCount) % DeceptionSettings::ShadowQualityCount;
        break;
    case RowTrophySound: s.trophy_sound = !s.trophy_sound; break;
    case RowUpdateCheck: s.update_check = !s.update_check; break;
    case RowRecorder: s.recorder = !s.recorder; break;
    case RowRecorderSave: // Right, Enter or Cross
        if (delta > 0) SaveRecording();
        return;
    case RowUpdate: // Right, Enter or Cross: the newer release's page in the web browser, else checks now
        if (delta <= 0) return;
        if (DeceptionUpdate::Now() == DeceptionUpdate::Available) {
            if (!SDL_OpenURL(DeceptionUpdate::Page().c_str())) std::printf("Overlay: could not open the browser: %s\n", SDL_GetError());
        } else {
            DeceptionUpdate::Check();
        }
        return;
    case RowTrophies: // Right, Enter or Cross opens the Trophies page over this one
        if (delta > 0) {
            trophy_focus = 0;
            trophies_open = true;
        }
        return;
    default: return;
    }
    display_dirty = true;
}

// imgui_mutex held. Saving happens once, on close.
void OpenPrompt(std::string restart, bool sixty) {
    exit_restart = std::move(restart);
    exit_sixty = sixty;
    exit_focus = 0;
    exit_hit_y[2] = 0; // until it is drawn
    exit_open = true;
}

// imgui_mutex held. The changed settings that only a start applies, each with its new value, as the
// page shows them; empty when there are none.
std::string RestartChanges();

void CloseDisplaySettings() {
    SettleResolution(true);
    display_open = false;
    if (display_dirty) {
        display_dirty = false;
        DeceptionSettings::SaveDisplay();
    }
    const std::string changes = RestartChanges();
    if (changes.empty()) {
        restart_declined.clear();
    } else if (changes != restart_declined) {
        OpenPrompt(changes);
    }
}

// Where the log and the recordings are, for a page: the whole path, or the end of a long one.
std::string LogFolder() {
    const char* user = runtime_file_user_dir(); // where src/runtime_recorder.c writes them
    std::error_code error;
    const std::filesystem::path folder = std::filesystem::absolute(user && user[0] ? user : ".", error) / "log";
    std::string text = folder.lexically_normal().make_preferred().string();
    constexpr size_t most = 60;
    if (text.size() > most) {
        const size_t cut = text.find_first_of("/\\", text.size() - most);
        text = "..." + text.substr(cut == std::string::npos ? text.size() - most : cut);
    }
    return text;
}

struct DisplayRowText {
    const char* label;
    std::string value;
    std::string help;
    bool changes = true; ///< Left/Right change it (arrows around the value)
    bool enabled = true; ///< applies in the current window mode; else greyed out and skipped
};

std::string Percent(int value) { return std::to_string(value) + "%"; }

DisplayRowText DisplayRowAt(int row) {
    auto& s = DeceptionSettings::Get();
    switch (row) {
    case RowMode: {
        static const char* const names[] = {"Windowed", "Borderless windowed", "Fullscreen"};
        std::string help = "Windowed, a borderless window covering the screen, or exclusive fullscreen.";
        if (s.display_mode != DeceptionGraphics::Windowed) {
            const auto [fw, fh] = ShownFullscreen();
            help += " Fullscreen picks its size from the screen, now " + std::to_string(fw) + " x " +
                    std::to_string(fh) + ", with black bars when the screen is not 16:9.";
        }
        return {"Window mode", names[std::clamp(s.display_mode.load(), 0, 2)], help};
    }
    case RowResolution: {
        const auto [w, h] = ShownResolution();
        const bool windowed = s.display_mode == DeceptionGraphics::Windowed;
        return {"Windowed resolution", std::to_string(w) + " x " + std::to_string(h),
                "The window's size, among the 16:9 sizes that fit the screen.", windowed, windowed};
    }
    case RowMonitor: {
        std::string name = "Primary display";
        for (size_t i = 0; i < s.monitors.size() && i < s.monitor_names.size(); ++i) {
            if (s.monitors[i] == s.monitor) name = std::to_string(s.monitors[i] + 1) + ": " + s.monitor_names[i];
        }
        return {"Monitor", name, "The display the game window is on."};
    }
    case RowVsync: {
        const int shown = pending_vsync >= 0 ? pending_vsync : s.vsync ? 0 : s.tearing ? 2 : 1;
        return {"VSync", shown == 0 ? "On" : shown == 2 ? "Off, tearing allowed" : "Off",
                "On waits for the monitor: no tearing, slightly more input delay. Off shows the newest frame "
                "at each refresh, still without tearing. Off, tearing allowed shows each frame at once: the "
                "least delay."};
    }
    case RowSharpen:
        return {"Sharpening", s.sharpening ? Percent(s.sharpness) : "Off",
                "AMD FSR 1 RCAS sharpening: crisper edges and detail, without halos."};
    case RowBrightness:
        return {"Brightness", Percent(s.brightness),
                "Higher lifts the dark rooms; black stays black and white stays white. 100% is the game's own."};
    case RowContrast:
        return {"Contrast", Percent(s.contrast), "The difference between light and dark. 100% is the game's own."};
    case RowSaturation:
        return {"Saturation", Percent(s.saturation),
                "How strong the colours are, from 0% (black and white) to 200%. 100% is the game's own."};
    case RowPictureReset:
        return {"Reset the picture", "", "Sets brightness, contrast, saturation and sharpening back to normal.", false};
    case RowVolume: return {"Volume", Percent(s.volume), "The game's music, voices and sounds together."};
    case RowMute:
        return {"Mute in the background", s.mute_unfocused ? "On" : "Off",
                "Silences the game while another window is in front."};
    case RowSpeakers: {
        static const char* const names[] = {"Automatic", "Stereo", "5.1", "7.1"};
        std::string help = "The speakers the game's sound is mixed for. Automatic follows your sound device. "
                           "Applies the next time the game starts.";
        if (startup_audio_channels >= 0 && s.audio_channels != startup_audio_channels) help += " Restart the game to hear this change.";
        return {"Speakers", names[std::clamp(s.audio_channels.load(), 0, 3)], help};
    }
    case RowIcons: {
        const int now = s.button_icons;
        std::string value{DeceptionSettings::ButtonIconNames[std::clamp(now, 0, DeceptionSettings::ButtonIconsCount - 1)]};
        if (now == DeceptionSettings::IconsAuto) {
            value += " (" + std::string(DeceptionSettings::ButtonIconNames[DeceptionIcons::Current() + 1]) + ")";
        }
        return {"Button symbols", value,
                "The buttons the game shows. Automatic follows the controller you are using. The buttons "
                "themselves keep their places."};
    }
    case RowDeadzone:
        return {"Stick deadzone", s.stick_deadzone ? Percent(s.stick_deadzone) : "Off",
                "Ignores small stick movements. Raise it if the camera or your character drifts by itself."};
    case RowVibration:
        return {"Vibration", s.vibration ? Percent(s.vibration) : "Off", "How strongly the controller vibrates."};
    case RowBackups:
        return {"Save backups", s.save_backups ? "On" : "Off",
                "Keeps a copy of your saves each time the game starts with new ones: the last 10, in the "
                "backups folder beside your saves."};
    case RowScreenshot:
        return {"Take a screenshot", "F12",
                "Saves the game's picture, at the internal resolution, to the screenshots folder beside your saves. F12 does it at any time.", false};
    case RowInternal: {
        int at = 0;
        for (int i = 0; i < DeceptionSettings::InternalResolutionCount; ++i) {
            if (DeceptionSettings::InternalResolutions[i] == s.internal_resolution) at = i;
        }
        return {"Internal resolution", std::string(DeceptionSettings::InternalResolutionNames[at]),
                "The size the game itself is drawn at. Higher is sharper with fewer jagged edges, even on a 1080p "
                "screen, and needs a stronger graphics card: 4K draws four times the pixels. Applies at once."};
    }
    case RowUpscale:
        return {"Upscaling", s.upscaling == DeceptionSettings::UpscaleFsr1 ? "AMD FSR 1" : "Bilinear",
                "How the game's picture is enlarged to a window or screen bigger than its internal resolution. AMD FSR 1 keeps edges "
                "clean and sharp instead of soft. Applies at once."};
    case RowAntiAliasing:
        return {"Anti-aliasing",
                std::string(DeceptionSettings::AntiAliasingNames[std::clamp(s.anti_aliasing.load(), 0,
                                                                            DeceptionSettings::AntiAliasingCount - 1)]),
                "Smooths jagged edges on the game's picture before it is scaled. SMAA finds and blends edges "
                "more accurately than FXAA and blurs textures and text less. Applies at once."};
    case RowAnisotropy: {
        const int level = s.anisotropy;
        std::string help = "Keeps textures on floors and walls sharp when seen at an angle. Off keeps the "
                           "game's own. Applies the next time the game starts.";
        if (level != s.startup_anisotropy) help += " Restart the game to see this change.";
        return {"Anisotropic filtering", level ? std::to_string(level) + "x" : "Off (game's)", help};
    }
    case RowGameFps: {
        std::string help = "EXPERIMENTAL. The game was made for 30 FPS, so things will break at 60. If your PC cannot hold 60, "
                           "the game slows down. When you report a bug, say that you use 60 FPS.";
        if (s.game_fps != s.startup_game_fps) help += " Restart the game to see this change.";
        return {"Frame rate", s.game_fps == 60 ? "60 FPS (experimental)" : "30 FPS (game's)", help};
    }
    case RowShadows:
        return {"Shadows", std::string(DeceptionSettings::ShadowQualityNames[std::clamp(s.shadow_quality.load(), 1, DeceptionSettings::ShadowQualityCount) - 1]),
                "High draws the shadows at twice the detail in each direction, for cleaner outlines with fewer blocks. "
                "Needs a little more from the graphics card. Applies at once."};
    case RowTrophySound:
        return {"Trophy sound", s.trophy_sound ? "On" : "Off",
                "A soft chime when a trophy unlocks, with its card in the upper right corner."};
    case RowUpdate:
        switch (DeceptionUpdate::Now()) {
        case DeceptionUpdate::Available:
            return {"Update", DeceptionUpdate::Newer() + " available",
                    "Opens the download page in your web browser. Unpack the new version over this folder and run the "
                    "setup again: your saves and settings stay.", false};
        case DeceptionUpdate::Checking: return {"Update", "Checking...", "Asking GitHub for the newest version.", false};
        case DeceptionUpdate::UpToDate: return {"Update", "Up to date", "You have the newest version. Choose it to check again.", false};
        case DeceptionUpdate::Failed:
            return {"Update", "Could not check", "GitHub did not answer. Check your connection and choose it to try again.", false};
        default: return {"Update", "Check now", "Asks GitHub whether there is a newer version.", false};
        }
    case RowRecorder:
        return {"Problem recorder", s.recorder ? "On" : "Off",
                "For better bug reports. When something looks wrong, press F9 to save the last 30 seconds of the game to " +
                    LogFolder()};
    case RowRecorderSave: {
        DisplayRowText text{"Save the last 30 seconds", "F9",
                            s.recorder ? "Saves a recording and a screenshot. Attach the recording to your bug report. It goes to " + LogFolder()
                                       : std::string("Turn on the problem recorder first."),
                            false};
        text.enabled = s.recorder;
        return text;
    }
    case RowUpdateCheck:
        return {"Check at start", s.update_check ? "On" : "Off",
                "Looks for a newer version on GitHub each time the game starts and tells you when there is one. Nothing "
                "is downloaded by itself."};
    case RowTrophies: {
        int got = 0, total = 0;
        {
            std::scoped_lock lock{trophy_mutex};
            for (const Trophy& t : trophies) {
                total += !t.title.empty();
                got += t.unlocked;
            }
        }
        return {"Trophies", total ? std::to_string(got) + " / " + std::to_string(total) : "Open",
                "Every trophy of the game, what it takes to get it and which you have. F2 also opens it.", false};
    }
    case RowFps:
        return {"FPS counter", s.fps_counter ? "On" : "Off",
                "Shows the game's frames per second and frame time in the top-left corner. F3 also "
                "switches it."};
    default: return {"", "", ""};
    }
}

// --- The game's own window pieces (deception_art.h), once they are there ---

std::array<ImTextureData*, DeceptionArt::PieceCount> art{};
std::array<DeceptionArt::Letter, 128> letters{};
bool HaveArt() { return art[0] != nullptr; }

// imgui_mutex held, before NewFrame: the pictures become textures, kept to the end.
void UpdateArt() {
    if (HaveArt()) return;
    std::array<DeceptionPng::Image, DeceptionArt::PieceCount> pieces;
    if (!DeceptionArt::Take(pieces, letters)) return;
    for (size_t i = 0; i < pieces.size(); ++i) {
        art[i] = IM_NEW(ImTextureData)();
        art[i]->Create(ImTextureFormat_RGBA32, pieces[i].width, pieces[i].height);
        std::memcpy(art[i]->GetPixels(), pieces[i].rgba.data(), pieces[i].rgba.size());
        ImGui::RegisterUserTexture(art[i]);
    }
}

// The part `from`..`to` (in its pixels) of a piece, on `a`..`b`; `from` right of `to` mirrors it.
void ArtPart(ImDrawList* dl, DeceptionArt::Piece piece, ImVec2 a, ImVec2 b, ImVec2 from, ImVec2 to, ImU32 tint = IM_COL32_WHITE) {
    const ImTextureData* t = art[size_t(piece)];
    const float w = 1.0f / float(t->Width), h = 1.0f / float(t->Height);
    dl->AddImage(art[size_t(piece)]->GetTexRef(), a, b, ImVec2(from.x * w, from.y * h), ImVec2(to.x * w, to.y * h), tint);
}

// The game's text: its size is given as for text_font, which is a little taller and narrower.
constexpr float LetterScale = 1.0f / 45.0f;
bool InLetters(ImFont* font, const char* text) {
    if (font != text_font || !HaveArt()) return false;
    for (const char* c = text; *c; ++c) {
        if (*c != ' ' && *c != '\n' && (u8(*c) > 127 || !letters[u8(*c)].width)) return false;
    }
    return true;
}
float LettersWidth(float size, const char* text, const char* end = nullptr) {
    float w = 0;
    for (const char* c = text; *c && c != end; ++c) {
        w += *c == ' ' ? DeceptionArt::LetterSpace : float(letters[u8(*c)].width) + DeceptionArt::LetterGap;
    }
    return w * size * LetterScale;
}
void DrawLetters(ImDrawList* dl, float size, ImVec2 at, const char* text, ImU32 color, const char* end = nullptr) {
    constexpr float cell = DeceptionArt::LetterCell, middle = (DeceptionArt::LetterTop + DeceptionArt::LetterBase) * 0.5f;
    const float k = size * LetterScale;
    const float y = std::round(at.y + size * 0.55f - middle * k);
    float x = at.x;
    for (const char* c = text; *c && c != end; ++c) {
        if (*c == ' ') {
            x += DeceptionArt::LetterSpace * k;
            continue;
        }
        const DeceptionArt::Letter& l = letters[u8(*c)];
        const float u = float(l.column) * cell, v = float(l.row) * cell, w = float(l.width);
        ArtPart(dl, DeceptionArt::Letters, ImVec2(x, y), ImVec2(x + w * k, y + (cell - 1) * k), ImVec2(u, v), ImVec2(u + w, v + cell - 1), color);
        x += (w + DeceptionArt::LetterGap) * k;
    }
}

// Text as the game's dialogs draw it, over a dark shadow.
void PageText(ImDrawList* dl, ImFont* font, float size, ImVec2 at, const char* text, ImU32 color = PageInk::Text) {
    const float d = std::max(1.0f, size * 0.06f);
    if (InLetters(font, text)) {
        DrawLetters(dl, size, ImVec2(at.x + d, at.y + d), text, PageInk::Shadow);
        DrawLetters(dl, size, at, text, color);
        return;
    }
    dl->AddText(font, size, ImVec2(at.x + d, at.y + d), PageInk::Shadow, text);
    dl->AddText(font, size, at, color, text);
}
float TextWidth(ImFont* font, float size, const char* text) {
    return InLetters(font, text) ? LettersWidth(size, text) : font->CalcTextSizeA(size, FLT_MAX, 0.0f, text).x;
}

// The font of a page's heading: the game's letters, else capitals like its titles'.
ImFont* HeadingFont() { return HaveArt() ? text_font : title_font; }

// A sentence in centred lines of at most `wrap`.
std::vector<std::string> WrapText(const std::string& text, float size, float wrap) {
    std::vector<std::string> lines;
    std::string line, word;
    for (size_t i = 0; i <= text.size(); ++i) {
        if (i < text.size() && text[i] != ' ') {
            word += text[i];
            continue;
        }
        const std::string longer = line.empty() ? word : line + ' ' + word;
        if (!line.empty() && TextWidth(text_font, size, longer.c_str()) > wrap) {
            lines.push_back(line);
            line = word;
        } else {
            line = longer;
        }
        word.clear();
    }
    if (!line.empty()) lines.push_back(line);
    return lines;
}

// A small gold diamond (the game's frames end their lines with one).
void Diamond(ImDrawList* dl, ImVec2 at, float r, ImU32 color) {
    dl->AddQuadFilled(ImVec2(at.x, at.y - r), ImVec2(at.x + r, at.y), ImVec2(at.x, at.y + r), ImVec2(at.x - r, at.y), color);
}

// An arrow ("<" for dir -1, ">" for 1) as one stroke, centred on `at`.
void Chevron(ImDrawList* dl, ImVec2 at, float size, int dir, ImU32 color, float thickness) {
    if (HaveArt()) { // the game's double arrow
        const float h = size * 1.7f, w = h * 0.75f;
        ArtPart(dl, DeceptionArt::Arrow, ImVec2(at.x - w * 0.5f, at.y - h * 0.5f), ImVec2(at.x + w * 0.5f, at.y + h * 0.5f),
                dir < 0 ? ImVec2(0, 0) : ImVec2(30, 0), dir < 0 ? ImVec2(30, 40) : ImVec2(0, 40));
        return;
    }
    const float w = size * 0.28f * float(dir), h = size * 0.5f;
    const ImVec2 points[3] = {ImVec2(at.x - w, at.y - h), ImVec2(at.x + w, at.y), ImVec2(at.x - w, at.y + h)};
    dl->AddPolyline(points, 3, color, ImDrawFlags_None, thickness);
}

// The ornament at each end of the chosen answer: a gold lance pointing at the band (dir 1 points
// right), a crescent behind its tip and a diamond at its point.
void Ornament(ImDrawList* dl, ImVec2 tip, float size, int dir, float px) {
    const float d = float(dir), line = std::max(1.0f, 2.0f * px);
    const ImVec2 back(tip.x - d * size * 1.6f, tip.y);
    dl->AddLine(back, ImVec2(tip.x - d * size * 0.35f, tip.y), PageInk::GoldHi, line);
    const ImVec2 c(tip.x - d * size * 0.95f, tip.y);
    const float r = size * 0.42f, a0 = dir > 0 ? IM_PI * 0.55f : -IM_PI * 0.45f;
    dl->PathArcTo(c, r, a0, a0 + IM_PI * 0.9f, 16);
    dl->PathStroke(PageInk::GoldHi, ImDrawFlags_None, line);
    Diamond(dl, c, size * 0.16f, PageInk::GoldHi);
    Diamond(dl, ImVec2(tip.x - d * size * 0.25f, tip.y), size * 0.2f, PageInk::GoldHi);
}

// A thin gold rule from x0 to x1 with a diamond at each end and one in the middle.
void Rule(ImDrawList* dl, float x0, float x1, float y, float px) {
    if (HaveArt()) {
        ArtPart(dl, DeceptionArt::Line, ImVec2(x0, y - 1.5f * px), ImVec2(x1, y + 1.5f * px), ImVec2(0, 0), ImVec2(413, 2));
        return;
    }
    const float line = std::max(1.0f, 1.5f * px);
    dl->AddLine(ImVec2(x0, y), ImVec2(x1, y), PageInk::Gold, line);
    Diamond(dl, ImVec2(x0, y), 4.0f * px, PageInk::Gold);
    Diamond(dl, ImVec2(x1, y), 4.0f * px, PageInk::Gold);
    Diamond(dl, ImVec2((x0 + x1) * 0.5f, y), 6.0f * px, PageInk::GoldHi);
}

// A scrolled flourish in a frame's corner `c`, curling inward along (sx, sy) (each 1 or -1).
void Flourish(ImDrawList* dl, ImVec2 c, float sx, float sy, float px) {
    const float k = 22.0f * px, line = std::max(1.0f, 1.8f * px);
    auto at = [&](float x, float y) { return ImVec2(c.x + sx * x * k, c.y + sy * y * k); };
    // Two scrolls leave the corner along each edge and curl back into small rings.
    dl->AddBezierCubic(at(0.35f, 0.35f), at(1.6f, 0.2f), at(2.6f, 1.4f), at(1.7f, 1.5f), PageInk::GoldHi, line, 20);
    dl->AddBezierCubic(at(0.35f, 0.35f), at(0.2f, 1.6f), at(1.4f, 2.6f), at(1.5f, 1.7f), PageInk::GoldHi, line, 20);
    dl->AddCircle(at(1.75f, 1.25f), 0.24f * k, PageInk::Gold, 12, line);
    dl->AddCircle(at(1.25f, 1.75f), 0.24f * k, PageInk::Gold, 12, line);
    // A leaf along each edge, and a diamond in the corner.
    dl->AddBezierQuadratic(at(0.6f, 0.3f), at(2.4f, 0.0f), at(3.4f, 0.3f), PageInk::Gold, line, 12);
    dl->AddBezierQuadratic(at(0.3f, 0.6f), at(0.0f, 2.4f), at(0.3f, 3.4f), PageInk::Gold, line, 12);
    Diamond(dl, at(0.55f, 0.55f), 0.32f * k, PageInk::GoldHi);
}

// The game's window, `a`..`b` being its frame's outer edge: its two pictures, each cut in three so that only
// the straight parts stretch, and the upper one's sides drawn out to reach the lower one.
void GameWindow(ImDrawList* dl, ImVec2 a, ImVec2 b, float px) {
    const float k = 1.5f * px;
    const float x0 = std::floor(a.x - 7 * k), x1 = std::ceil(b.x + 7 * k), y0 = std::floor(a.y - 2 * k), y1 = std::ceil(b.y + 14 * k);
    const float seam = std::round(y1 - 172 * k), side = 48;
    using namespace DeceptionArt;
    const auto across = [&](Piece piece, float top, float bottom, float v0, float v1, float corner) {
        const float l = std::round(x0 + corner * k), r = std::round(x1 - corner * k);
        ArtPart(dl, piece, ImVec2(x0, top), ImVec2(l, bottom), ImVec2(0, v0), ImVec2(corner, v1));
        ArtPart(dl, piece, ImVec2(l, top), ImVec2(r, bottom), ImVec2(corner, v0), ImVec2(714 - corner, v1));
        ArtPart(dl, piece, ImVec2(r, top), ImVec2(x1, bottom), ImVec2(714 - corner, v0), ImVec2(714, v1));
    };
    const float corner_foot = std::round(y0 + side * k);
    across(FrameTop, y0, corner_foot, 0, side, side);
    across(FrameTop, corner_foot, seam, side, 161, side);
    across(FrameBottom, seam, y1, 0, 172, 150);
}

// The game's dialog panel: its own window; or, without its pictures, near black inside a bright gold line
// with a darker one just within it, and a flourish in each corner.
void GoldPanel(ImDrawList* dl, ImVec2 a, ImVec2 b, float px) {
    if (HaveArt()) {
        GameWindow(dl, a, b, px);
        return;
    }
    dl->AddRectFilled(a, b, PageInk::Panel);
    dl->AddRect(a, b, PageInk::GoldHi, 0.0f, 0, std::max(1.0f, 3.0f * px));
    const float in = 7.0f * px;
    dl->AddRect(ImVec2(a.x + in, a.y + in), ImVec2(b.x - in, b.y - in), PageInk::GoldDim, 0.0f, 0, std::max(1.0f, 1.5f * px));
    Flourish(dl, a, 1.0f, 1.0f, px);
    Flourish(dl, ImVec2(b.x, a.y), -1.0f, 1.0f, px);
    Flourish(dl, ImVec2(a.x, b.y), 1.0f, -1.0f, px);
    Flourish(dl, b, -1.0f, -1.0f, px);
}

// One answer or setting row. The chosen one is an amber band, brightest in the middle, between gold
// lines with an ornament at each end; the others sit in a dark outline, as the game's YES and NO.
void ChoiceRow(ImDrawList* dl, ImVec2 a, ImVec2 b, bool focus, float px) {
    if (HaveArt()) {
        using namespace DeceptionArt;
        const Piece piece = focus ? BarChosen : Bar;
        const float k = (b.y - a.y) / 32.0f, end = 40, cap = std::min(end * std::min(k, 1.5f * px), (b.x - a.x) * 0.5f);
        ArtPart(dl, piece, a, ImVec2(a.x + cap, b.y), ImVec2(0, 0), ImVec2(end, 32));
        ArtPart(dl, piece, ImVec2(a.x + cap, a.y), ImVec2(b.x - cap, b.y), ImVec2(end, 0), ImVec2(434 - end, 32));
        ArtPart(dl, piece, ImVec2(b.x - cap, a.y), b, ImVec2(434 - end, 0), ImVec2(434, 32));
        if (!focus) return;
        // The ornaments, over the bar's ends by the length of their needles, fading between dim and lit.
        const float o = std::min(1.5f * px, (b.y - a.y) / 32.0f), w = 70 * o, h = 57 * o, y = (a.y + b.y - h) * 0.5f, over = 18 * o;
        const float lit = 0.5f - 0.5f * std::cos(float(NowMs() % 1600) / 1600.0f * 2.0f * IM_PI);
        for (int i = 0; i < 2; ++i) {
            const ImU32 tint = i ? IM_COL32(255, 255, 255, int(255.0f * lit)) : IM_COL32_WHITE;
            const Piece ornament = i ? OrnamentLit : DeceptionArt::Ornament;
            ArtPart(dl, ornament, ImVec2(a.x + over - w, y), ImVec2(a.x + over, y + h), ImVec2(1, 0), ImVec2(71, 57), tint);
            ArtPart(dl, ornament, ImVec2(b.x - over, y), ImVec2(b.x - over + w, y + h), ImVec2(71, 0), ImVec2(1, 57), tint);
        }
        return;
    }
    const float line = std::max(1.0f, 1.5f * px);
    if (!focus) {
        dl->AddRect(a, b, PageInk::Hair, 0.0f, 0, line);
        return;
    }
    const float mid = (a.x + b.x) * 0.5f;
    int first = dl->VtxBuffer.Size;
    dl->AddRectFilled(a, ImVec2(mid, b.y), PageInk::BarMid);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, first, dl->VtxBuffer.Size, a, ImVec2(mid, a.y), PageInk::BarEdge,
                                                  PageInk::BarMid);
    first = dl->VtxBuffer.Size;
    dl->AddRectFilled(ImVec2(mid, a.y), b, PageInk::BarMid);
    ImGui::ShadeVertsLinearColorGradientKeepAlpha(dl, first, dl->VtxBuffer.Size, ImVec2(mid, a.y), ImVec2(b.x, a.y),
                                                  PageInk::BarMid, PageInk::BarEdge);
    dl->AddLine(a, ImVec2(b.x, a.y), PageInk::Gold, line);
    dl->AddLine(ImVec2(a.x, b.y), b, PageInk::Gold, line);
    const float y = (a.y + b.y) * 0.5f, size = (b.y - a.y) * 0.62f;
    Ornament(dl, ImVec2(a.x + size * 0.2f, y), size, 1, px);
    Ornament(dl, ImVec2(b.x - size * 0.2f, y), size, -1, px);
}

// A pad button as the game's hints show it: a dark disc in a light ring, with the button's mark.
enum class Button { Cross, Circle, UpDown, LeftRight };
void ButtonIcon(ImDrawList* dl, ImVec2 c, float r, Button button, float px) {
    const float line = std::max(1.0f, 2.0f * px), m = r * 0.45f;
    dl->AddCircleFilled(c, r, PageInk::IconFill, 32);
    dl->AddCircle(c, r, PageInk::IconRing, 32, line * 1.3f);
    if (const DeceptionIcons::Family family = DeceptionIcons::Current();
        family != DeceptionIcons::PlayStation && (button == Button::Cross || button == Button::Circle)) {
        const char* name = DeceptionIcons::Name(family, button == Button::Cross ? DeceptionIcons::Cross : DeceptionIcons::Circle);
        const float size = r * 1.45f;
        const ImVec2 extent = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, name);
        dl->AddText(ImGui::GetFont(), size, ImVec2(c.x - extent.x * 0.5f, c.y - extent.y * 0.5f), PageInk::Text, name);
        return;
    }
    switch (button) {
    case Button::Cross:
        dl->AddLine(ImVec2(c.x - m, c.y - m), ImVec2(c.x + m, c.y + m), PageInk::Text, line * 1.3f);
        dl->AddLine(ImVec2(c.x - m, c.y + m), ImVec2(c.x + m, c.y - m), PageInk::Text, line * 1.3f);
        break;
    case Button::Circle: dl->AddCircle(c, m, PageInk::Text, 20, line * 1.3f); break;
    case Button::UpDown:
        dl->AddTriangleFilled(ImVec2(c.x, c.y - m * 1.2f), ImVec2(c.x - m * 0.7f, c.y - m * 0.2f),
                              ImVec2(c.x + m * 0.7f, c.y - m * 0.2f), PageInk::Text);
        dl->AddTriangleFilled(ImVec2(c.x, c.y + m * 1.2f), ImVec2(c.x + m * 0.7f, c.y + m * 0.2f),
                              ImVec2(c.x - m * 0.7f, c.y + m * 0.2f), PageInk::Text);
        break;
    case Button::LeftRight:
        dl->AddTriangleFilled(ImVec2(c.x - m * 1.2f, c.y), ImVec2(c.x - m * 0.2f, c.y + m * 0.7f),
                              ImVec2(c.x - m * 0.2f, c.y - m * 0.7f), PageInk::Text);
        dl->AddTriangleFilled(ImVec2(c.x + m * 1.2f, c.y), ImVec2(c.x + m * 0.2f, c.y - m * 0.7f),
                              ImVec2(c.x + m * 0.2f, c.y + m * 0.7f), PageInk::Text);
        break;
    }
}

// A shoulder button's name on a small plate.
void ShoulderIcon(ImDrawList* dl, ImVec2 c, DeceptionIcons::Button button, float px) {
    const char* name = DeceptionIcons::Name(DeceptionIcons::Current(), button);
    const float w = 25.0f * px, h = 16.0f * px, size = 21.0f * px;
    dl->AddRectFilled(ImVec2(c.x - w, c.y - h), ImVec2(c.x + w, c.y + h), PageInk::IconFill, 6.0f * px);
    dl->AddRect(ImVec2(c.x - w, c.y - h), ImVec2(c.x + w, c.y + h), PageInk::IconRing, 6.0f * px, 0, std::max(1.0f, 2.6f * px));
    const ImVec2 extent = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, name);
    dl->AddText(ImGui::GetFont(), size, ImVec2(c.x - extent.x * 0.5f, c.y - extent.y * 0.5f), PageInk::Text, name);
}

struct Hint {
    Button button;
    const char* text;
};
// The buttons in a row centred on `mid`, as inside the game's windows ("(A) Confirm").
void WindowHints(ImDrawList* dl, ImVec2 mid, float px, const Hint* hints, int count) {
    const float size = 28.0f * px, r = 17.0f * px, near_gap = 8.0f * px, far_gap = 34.0f * px;
    float w = far_gap * float(count - 1);
    for (int i = 0; i < count; ++i) w += 2 * r + near_gap + TextWidth(text_font, size, hints[i].text);
    float x = mid.x - w * 0.5f;
    for (int i = 0; i < count; ++i) {
        ButtonIcon(dl, ImVec2(x + r, mid.y), r, hints[i].button, px);
        x += 2 * r + near_gap;
        PageText(dl, text_font, size, ImVec2(x, mid.y - size * 0.55f), hints[i].text, PageInk::Help);
        x += TextWidth(text_font, size, hints[i].text) + far_gap;
    }
}
// The keyboard's keys, small, under a window.
void KeysNote(ImDrawList* dl, ImVec2 o, ImVec2 size, float y, float px, const char* keys) {
    const float text = 21.0f * px;
    PageText(dl, text_font, text, ImVec2(o.x + (size.x - TextWidth(text_font, text, keys)) * 0.5f, std::min(y, o.y + size.y - 30.0f * px)), keys,
             PageInk::TextDim);
}

std::string RestartChanges() {
    const auto& s = DeceptionSettings::Get();
    std::string list;
    const auto add = [&](int row) {
        const DisplayRowText text = DisplayRowAt(row);
        list += (list.empty() ? "" : ", ") + std::string(text.label) + ": " + text.value;
    };
    if (s.game_fps != s.startup_game_fps) add(RowGameFps);
    if (s.anisotropy != s.startup_anisotropy) add(RowAnisotropy);
    if (startup_audio_channels >= 0 && s.audio_channels != startup_audio_channels) add(RowSpeakers);
    return list;
}

std::string Upper(const char* text) {
    std::string out(text);
    for (char& c : out) c = char(std::toupper(static_cast<unsigned char>(c)));
    return out;
}

// "v0.4.1", from the name of the release the launcher found (release.txt).
std::string Version() {
    const char* env = std::getenv("DECEPTION_RELEASE");
    const std::string release = env ? env : "";
    const auto v = release.find("-v");
    return v == std::string::npos ? "development build" : release.substr(v + 1);
}

// The Settings page: one of the game's windows over the dimmed game. The title, the tabs, one row per
// setting (the chosen one on the amber bar between the ornaments, with arrows around its value), what it
// does, and the buttons at the foot, all inside the window.
void DisplaySettingsBox() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float px = viewport->Size.y / 1080.0f;
    ImGui::SetNextWindowPos(viewport->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->Size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##display_settings", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = viewport->Pos, size = viewport->Size;
    dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), PageInk::Shade);

    const std::vector<int>& rows = TabRows();
    const DisplayTab& shown = DisplayTabs[size_t(display_tab)];
    float most = 0; // the panel keeps its size from tab to tab; a part's heading takes 0.8 of a row
    for (const DisplayTab& tab : DisplayTabs) most = std::max(most, float(tab.rows.size()) + (tab.split ? 0.8f : 0.0f));
    const float gap = 5.0f * px, pad = 50.0f * px, title_size = 44.0f * px, tab_size = 29.0f * px, tab_h = 52.0f * px;
    const float head = title_size + 26.0f * px + tab_h + 18.0f * px, foot = 176.0f * px; // the help's lines and the buttons
    // Rows of 48 px as the game's answers, smaller when they would not all fit.
    const float room = size.y - 90.0f * px - pad - head - foot - (most - 1.0f) * gap;
    const float row_h = std::clamp(room / most, 36.0f * px, 48.0f * px);
    const float panel_w = std::min(size.x - 80.0f * px, 1240.0f * px);
    const float panel_h = pad + head + most * row_h + (most - 1.0f) * gap + foot;
    const float x0 = o.x + (size.x - panel_w) * 0.5f, x1 = x0 + panel_w;
    const float top = o.y + std::max(24.0f * px, (size.y - 40.0f * px - panel_h) * 0.5f);
    GoldPanel(dl, ImVec2(x0, top), ImVec2(x1, top + panel_h), px);

    const char* title = "SETTINGS";
    ImFont* const heading = HeadingFont();
    const float title_w = TextWidth(heading, title_size, title);
    PageText(dl, heading, title_size, ImVec2(o.x + (size.x - title_w) * 0.5f, top + pad - 14.0f * px), title,
             PageInk::Title);
    Rule(dl, x0 + panel_w * 0.2f, x1 - panel_w * 0.2f, top + pad + title_size + 2.0f * px, px);

    // This release, in the top right corner.
    static const std::string version = Version();
    const float version_size = 21.0f * px;
    PageText(dl, text_font, version_size,
             ImVec2(x1 - pad - TextWidth(text_font, version_size, version.c_str()), top + pad + 6.0f * px), version.c_str(),
             PageInk::TextDim);
    if (const std::string newer = DeceptionUpdate::Newer(); !newer.empty()) {
        const std::string text = newer + " available";
        PageText(dl, text_font, version_size,
                 ImVec2(x1 - pad - TextWidth(text_font, version_size, text.c_str()), top + pad + 32.0f * px), text.c_str(), PageInk::Title);
    }

    // The tabs, between the buttons that go through them.
    const float tabs_x0 = x0 + pad + 70.0f * px, tabs_x1 = x1 - pad - 70.0f * px;
    const float tab_w = (tabs_x1 - tabs_x0) / float(DisplayTabs.size()), tab_y = top + pad + title_size + 20.0f * px;
    display_hit.tab_y0 = tab_y - o.y;
    display_hit.tab_y1 = tab_y + tab_h - o.y;
    for (size_t t = 0; t < DisplayTabs.size(); ++t) {
        const float tx = tabs_x0 + tab_w * float(t), mid = tx + tab_w * 0.5f;
        display_hit.tab_x0[t] = tx - o.x;
        display_hit.tab_x1[t] = tx + tab_w - o.x;
        const bool on = int(t) == display_tab;
        const std::string name = Upper(DisplayTabs[t].name);
        const float w = TextWidth(text_font, tab_size, name.c_str());
        PageText(dl, text_font, tab_size, ImVec2(mid - w * 0.5f, tab_y + tab_h * 0.5f - tab_size * 0.55f), name.c_str(),
                 on ? PageInk::Text : PageInk::TextDim);
        if (on) {
            dl->AddRectFilled(ImVec2(mid - w * 0.5f - 12.0f * px, tab_y + tab_h - 6.0f * px),
                              ImVec2(mid + w * 0.5f + 12.0f * px, tab_y + tab_h - 4.0f * px), PageInk::GoldHi);
        }
    }
    ShoulderIcon(dl, ImVec2(tabs_x0 - 34.0f * px, tab_y + tab_h * 0.5f), DeceptionIcons::L1, px);
    ShoulderIcon(dl, ImVec2(tabs_x1 + 34.0f * px, tab_y + tab_h * 0.5f), DeceptionIcons::R1, px);

    const float label = std::min(29.0f * px, row_h * 0.62f), value = label, inset = 46.0f * px;
    const float bx0 = x0 + pad + 70.0f * px, bx1 = x1 - pad - 70.0f * px;
    float y = top + pad + head;
    std::string help;
    display_hit.x0 = bx0 - o.x;
    display_hit.x1 = bx1 - o.x;
    display_hit.panel_x0 = x0 - o.x;
    display_hit.panel_x1 = x1 - o.x;
    display_hit.panel_y0 = top - o.y;
    display_hit.panel_y1 = top + panel_h - o.y;
    display_hit.rows = std::min<int>(int(rows.size()), 32);
    for (int row = 0; row < int(rows.size()); ++row) {
        if (shown.split && row == shown.split) {
            const float part_size = std::min(24.0f * px, row_h * 0.5f), part_h = row_h * 0.8f, py = y + part_h * 0.42f;
            const std::string name = Upper(shown.part);
            const float w = TextWidth(text_font, part_size, name.c_str()), mid_x = (bx0 + bx1) * 0.5f;
            PageText(dl, text_font, part_size, ImVec2(mid_x - w * 0.5f, py - part_size * 0.55f), name.c_str(), PageInk::Title);
            const float line = std::max(1.0f, 1.5f * px);
            dl->AddLine(ImVec2(bx0, py), ImVec2(mid_x - w * 0.5f - 20.0f * px, py), PageInk::Gold, line);
            dl->AddLine(ImVec2(mid_x + w * 0.5f + 20.0f * px, py), ImVec2(bx1, py), PageInk::Gold, line);
            y += part_h;
        }
        const DisplayRowText text = DisplayRowAt(rows[size_t(row)]);
        const bool focus = row == display_row;
        const ImVec2 a(bx0, y), b(bx1, y + row_h);
        const float mid = y + row_h * 0.5f;
        ChoiceRow(dl, a, b, focus, px);
        const ImU32 ink = !text.enabled ? PageInk::TextOff : focus ? PageInk::Text : PageInk::TextDim;
        PageText(dl, text_font, label, ImVec2(bx0 + inset, mid - label * 0.55f), text.label, ink);
        const float vw = TextWidth(text_font, value, text.value.c_str());
        const float value_x = bx1 - inset - 34.0f * px - vw;
        PageText(dl, text_font, value, ImVec2(value_x, mid - value * 0.55f), text.value.c_str(), ink);
        if (row < 32) {
            display_hit.y0[row] = y - o.y;
            display_hit.y1[row] = y + row_h - o.y;
            display_hit.value_x[row] = value_x - o.x;
        }
        if (focus && text.changes) {
            const float chevron = row_h * 0.4f, stroke = 2.5f * px;
            Chevron(dl, ImVec2(value_x - 24.0f * px, mid), chevron, -1, PageInk::GoldHi, stroke);
            Chevron(dl, ImVec2(bx1 - inset - 12.0f * px, mid), chevron, 1, PageInk::GoldHi, stroke);
        }
        if (focus) help = text.help;
        y += row_h + gap;
    }

    // What the setting does, between the corners' scrollwork, then the buttons.
    const float help_size = 26.0f * px, bottom = top + panel_h, wrap = panel_w - 470.0f * px;
    std::vector<std::string> lines = WrapText(help, help_size, wrap);
    if (lines.size() > 3) lines = WrapText(help, help_size, panel_w - 300.0f * px);
    float hy = bottom - 112.0f * px - help_size * 1.2f * float(lines.size()) * 0.5f;
    for (const std::string& line : lines) {
        PageText(dl, text_font, help_size, ImVec2(o.x + (size.x - TextWidth(text_font, help_size, line.c_str())) * 0.5f, hy), line.c_str(), PageInk::Help);
        hy += help_size * 1.2f;
    }
    const Hint hints[3] = {{Button::UpDown, "Choose"}, {Button::LeftRight, "Change"}, {Button::Circle, "Back"}};
    WindowHints(dl, ImVec2(o.x + size.x * 0.5f, bottom - 38.0f * px), px, hints, 3);
    KeysNote(dl, o, size, bottom + 26.0f * px, px, "Keyboard: arrow keys, Q and E, Enter, Esc. Mouse: click or scroll, right-click to go back");
    ImGui::End();
    ImGui::PopStyleVar();
}

// The exit prompt, drawn like the game's own questions: the question over YES and NO in a gold
// frame, NO chosen first, and the buttons at the bottom.
// --- Trophies ---

// A grade's colour: platinum an icy blue, gold, silver, bronze a copper: far apart so the grade reads at a
// glance, locked or not.
ImU32 GradeInk(int grade, int alpha = 255) {
    static const int ink[4][3] = {{0x9c, 0xcc, 0xec}, {0xec, 0xc2, 0x48}, {0xd0, 0xd4, 0xda}, {0xc4, 0x74, 0x3c}};
    const int* c = ink[std::clamp(grade, 0, 3)];
    return IM_COL32(c[0], c[1], c[2], alpha);
}
const char* GradeName(int grade) {
    static const char* const names[4] = {"Platinum", "Gold", "Silver", "Bronze"};
    return names[std::clamp(grade, 0, 3)];
}

// A trophy cup on a disc in the grade's colour: full when unlocked, faded (with a thinner ring) when
// not, so the grade shows either way.
void Medal(ImDrawList* dl, ImVec2 c, float r, int grade, bool lit, float px) {
    const ImU32 ink = GradeInk(grade, lit ? 255 : 0x48), line = std::max(1.0f, (lit ? 3.0f : 2.0f) * px);
    dl->AddCircleFilled(c, r, PageInk::IconFill, 32);
    if (lit) dl->AddCircleFilled(c, r * 0.92f, GradeInk(grade, 0x30), 32);
    dl->AddCircle(c, r, GradeInk(grade, lit ? 255 : 0x90), 32, line);
    const float s = r * 0.5f;
    // The cup: a bowl, two handles, the stem and the foot.
    dl->PathArcTo(ImVec2(c.x, c.y - s * 0.55f), s * 0.8f, 0.0f, IM_PI, 16);
    dl->PathFillConvex(ink);
    dl->AddRectFilled(ImVec2(c.x - s * 0.8f, c.y - s * 0.95f), ImVec2(c.x + s * 0.8f, c.y - s * 0.55f), ink);
    dl->AddCircle(ImVec2(c.x - s * 0.85f, c.y - s * 0.45f), s * 0.3f, ink, 12, line);
    dl->AddCircle(ImVec2(c.x + s * 0.85f, c.y - s * 0.45f), s * 0.3f, ink, 12, line);
    dl->AddRectFilled(ImVec2(c.x - s * 0.12f, c.y + s * 0.2f), ImVec2(c.x + s * 0.12f, c.y + s * 0.65f), ink);
    dl->AddRectFilled(ImVec2(c.x - s * 0.5f, c.y + s * 0.65f), ImVec2(c.x + s * 0.5f, c.y + s * 0.85f), ink);
}

// A player's own unlock sound: trophy_sound.wav in the save folder (beside settings.ini), played for
// every trophy in place of the chime. Nothing is shipped: the release has only the chime. Loaded
// once; true when it played.
bool PlayCustomTrophySound() {
    static bool tried = false;
    static Uint8* wav = nullptr;
    static Uint32 wav_size = 0;
    static SDL_AudioStream* stream = nullptr;
    if (!tried) {
        tried = true;
        std::string path = "trophy_sound.wav";
        if (const char* config = std::getenv("DECEPTION_CONFIG"); config && config[0]) {
            std::string dir = config;
            const size_t slash = dir.find_last_of("/\\");
            path = (slash == std::string::npos ? std::string() : dir.substr(0, slash + 1)) + "trophy_sound.wav";
        }
        SDL_AudioSpec spec{};
        if (!SDL_LoadWAV(path.c_str(), &spec, &wav, &wav_size)) return false; // none: the chime plays
        if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) return false;
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!stream) {
            std::printf("Overlay: %s not played: %s\n", path.c_str(), SDL_GetError());
            return false;
        }
        SDL_ResumeAudioStreamDevice(stream);
        std::printf("Overlay: trophy sound from %s\n", path.c_str());
    }
    if (!stream) return false;
    SDL_ClearAudioStream(stream);
    SDL_SetAudioStreamGain(stream, deception_gpu_audio_gain()); // the player's volume
    SDL_PutAudioStreamData(stream, wav, int(wav_size));
    return true;
}

// The unlock chime (settings.ini trophy_sound, on by default): an original soft bell made here, not
// Sony's sound. Two rising notes, three for the platinum, each a sine with a quiet octave and a
// decaying tail, on its own SDL audio stream beside the game's. A trophy_sound.wav in the save
// folder plays instead (PlayCustomTrophySound).
void PlayTrophyChime(int grade) {
    if (!DeceptionSettings::Get().trophy_sound.load(std::memory_order_relaxed)) return;
    if (PlayCustomTrophySound()) return;
    static SDL_AudioStream* stream = nullptr;
    constexpr int rate = 48000;
    if (!stream) {
        if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) return;
        const SDL_AudioSpec spec{SDL_AUDIO_F32, 2, rate};
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!stream) {
            std::printf("Overlay: no trophy sound: %s\n", SDL_GetError());
            return;
        }
        SDL_ResumeAudioStreamDevice(stream);
    }
    // Notes (Hz) and when each starts (s): B5, E6 (platinum: B5, E6, G#6).
    const float notes[3] = {987.77f, 1318.51f, 1661.22f}, starts[3] = {0.0f, 0.11f, 0.22f};
    const int count = grade == 0 ? 3 : 2;
    const float length = starts[count - 1] + 1.1f;
    std::vector<float> pcm(size_t(length * rate) * 2, 0.0f);
    for (int n = 0; n < count; ++n) {
        const size_t first = size_t(starts[n] * rate);
        for (size_t i = first; i * 2 + 1 < pcm.size(); ++i) {
            const float t = float(i - first) / rate;
            const float attack = std::min(1.0f, t / 0.006f), decay = std::exp(-t * 4.5f);
            const float w = 2.0f * 3.14159265f * notes[n] * t;
            const float v = 0.16f * attack * decay * (std::sin(w) + 0.25f * std::sin(2.0f * w) * std::exp(-t * 8.0f));
            pcm[i * 2] += v;
            pcm[i * 2 + 1] += v;
        }
    }
    SDL_SetAudioStreamGain(stream, deception_gpu_audio_gain()); // the player's volume
    SDL_PutAudioStreamData(stream, pcm.data(), int(pcm.size() * sizeof(float)));
}

// The unlock card in the upper right corner, as the PS4's: the medal, "TROPHY UNLOCKED" with the
// grade, the trophy's name and what earned it. Cards queue; each stays kTrophyCardMs.
void TrophyCard() {
    Trophy t;
    {
        std::scoped_lock lock{trophy_mutex};
        if (trophy_cards.empty()) return;
        s64 since = trophy_card_since.load();
        const s64 now = NowMs();
        if (!since) {
            trophy_card_since = since = now;
            const int id = trophy_cards.front();
            PlayTrophyChime(id >= 0 && size_t(id) < trophies.size() ? trophies[size_t(id)].grade : 3);
        }
        if (now - since >= kTrophyCardMs) {
            trophy_cards.erase(trophy_cards.begin());
            trophy_card_since = trophy_cards.empty() ? 0 : now;
            if (trophy_cards.empty()) return;
            const int next = trophy_cards.front();
            PlayTrophyChime(next >= 0 && size_t(next) < trophies.size() ? trophies[size_t(next)].grade : 3);
        }
        const int id = trophy_cards.front();
        if (id >= 0 && size_t(id) < trophies.size()) t = trophies[size_t(id)];
        else t.title = "Trophy " + std::to_string(id);
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float px = viewport->Size.y / 1080.0f;
    const float w = 720.0f * px, margin = 28.0f * px, r = 46.0f * px;
    const float head_size = 22.0f * px, title_size = 26.0f * px, detail_size = 22.0f * px;
    const float wrap = w - 60.0f * px - 2 * r - 24.0f * px;
    // The card grows with the name (some are a sentence or two) and what earned it.
    const float title_h = text_font->CalcTextSizeA(title_size, FLT_MAX, wrap, t.title.c_str()).y;
    const float detail_h = text_font->CalcTextSizeA(detail_size, FLT_MAX, wrap, t.detail.c_str()).y;
    const float h = std::max(2 * r + 40.0f * px, 18.0f * px + head_size + 8.0f * px + title_h + 8.0f * px + detail_h + 20.0f * px);
    const ImVec2 a(viewport->Pos.x + viewport->Size.x - w - margin, viewport->Pos.y + margin), b(a.x + w, a.y + h);
    ImGui::SetNextWindowPos(viewport->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->Size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##trophy_card", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled(a, b, IM_COL32(0x01, 0x00, 0x00, 0xf6));
    dl->AddRect(a, b, PageInk::GoldHi, 0.0f, 0, std::max(1.0f, 2.0f * px));
    dl->AddRect(ImVec2(a.x + 5 * px, a.y + 5 * px), ImVec2(b.x - 5 * px, b.y - 5 * px), PageInk::GoldDim, 0.0f, 0, px);
    Medal(dl, ImVec2(a.x + 30 * px + r, a.y + h * 0.5f), r, t.grade, true, px);
    const float tx = a.x + 60 * px + 2 * r;
    const std::string head = std::string("TROPHY UNLOCKED  -  ") + Upper(GradeName(t.grade));
    float y = a.y + 18.0f * px;
    PageText(dl, text_font, head_size, ImVec2(tx, y), head.c_str(), GradeInk(t.grade));
    y += head_size + 8.0f * px;
    dl->AddText(text_font, title_size, ImVec2(tx, y), PageInk::Text, t.title.c_str(), nullptr, wrap);
    y += title_h + 8.0f * px;
    dl->AddText(text_font, detail_size, ImVec2(tx, y), PageInk::Help, t.detail.c_str(), nullptr, wrap);
    ImGui::End();
    ImGui::PopStyleVar();
}

// The Trophies page: the count and progress, then one row per trophy (its medal, name, what it
// takes and whether it is unlocked), the chosen one on the amber band; Up/Down scroll.
void TrophyListBox() {
    std::vector<Trophy> list;
    {
        std::scoped_lock lock{trophy_mutex};
        for (const Trophy& t : trophies)
            if (!t.title.empty()) list.push_back(t);
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float px = viewport->Size.y / 1080.0f;
    ImGui::SetNextWindowPos(viewport->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->Size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##trophies", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = viewport->Pos, size = viewport->Size;
    dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), PageInk::Shade);
    const float pad = 48.0f * px, title_size = 44.0f * px, row_h = 92.0f * px, gap = 8.0f * px;
    const float panel_w = std::min(size.x - 80.0f * px, 1360.0f * px);
    const float top = o.y + 24.0f * px, bottom = o.y + size.y - 66.0f * px;
    const float x0 = o.x + (size.x - panel_w) * 0.5f, x1 = x0 + panel_w;
    GoldPanel(dl, ImVec2(x0, top), ImVec2(x1, bottom), px);
    const char* title = "TROPHIES";
    PageText(dl, HeadingFont(), title_size, ImVec2(o.x + (size.x - TextWidth(HeadingFont(), title_size, title)) * 0.5f, top + pad - 14.0f * px),
             title, PageInk::Title);
    int got = 0, by_grade[4] = {}, of_grade[4] = {};
    for (const Trophy& t : list) {
        got += t.unlocked;
        of_grade[std::clamp(t.grade, 0, 3)]++;
        by_grade[std::clamp(t.grade, 0, 3)] += t.unlocked;
    }
    const float rule_y = top + pad + title_size + 2.0f * px;
    Rule(dl, x0 + panel_w * 0.25f, x1 - panel_w * 0.25f, rule_y, px);
    if (list.empty()) {
        const char* none = "The trophy list appears once the game has started.";
        PageText(dl, text_font, 30.0f * px, ImVec2(o.x + (size.x - TextWidth(text_font, 30.0f * px, none)) * 0.5f, rule_y + 60.0f * px),
                 none, PageInk::TextDim);
    } else {
        char summary[160];
        std::snprintf(summary, sizeof(summary), "%d of %zu unlocked (%d%%)   Platinum %d/%d   Gold %d/%d   Silver %d/%d   Bronze %d/%d",
                      got, list.size(), int(got * 100 / int(list.size())), by_grade[0], of_grade[0], by_grade[1], of_grade[1],
                      by_grade[2], of_grade[2], by_grade[3], of_grade[3]);
        const float ss = 24.0f * px;
        PageText(dl, text_font, ss, ImVec2(o.x + (size.x - TextWidth(text_font, ss, summary)) * 0.5f, rule_y + 14.0f * px), summary,
                 PageInk::Help);
        // The bar of progress under it.
        const float bar_y = rule_y + 50.0f * px, bx0 = x0 + panel_w * 0.3f, bx1 = x1 - panel_w * 0.3f;
        dl->AddRectFilled(ImVec2(bx0, bar_y), ImVec2(bx1, bar_y + 6.0f * px), PageInk::GoldDim);
        dl->AddRectFilled(ImVec2(bx0, bar_y), ImVec2(bx0 + (bx1 - bx0) * float(got) / float(list.size()), bar_y + 6.0f * px),
                          PageInk::GoldHi);

        trophy_focus = std::clamp(trophy_focus, 0, int(list.size()) - 1);
        const float list_top = bar_y + 26.0f * px, list_bottom = bottom - 108.0f * px;
        const int fit = std::max(1, int((list_bottom - list_top + gap) / (row_h + gap)));
        const int first = std::clamp(trophy_focus - fit / 2, 0, std::max(0, int(list.size()) - fit));
        std::string full; // the chosen one's name, when its row cannot hold it
        const float rx0 = x0 + pad + 74.0f * px, rx1 = x1 - pad - 74.0f * px;
        dl->PushClipRect(ImVec2(x0, list_top), ImVec2(x1, list_bottom), true);
        for (int i = first; i < int(list.size()) && i < first + fit; ++i) {
            const Trophy& t = list[size_t(i)];
            const bool focus = i == trophy_focus;
            const float y = list_top + float(i - first) * (row_h + gap);
            const ImVec2 a(rx0, y), b(rx1, y + row_h);
            ChoiceRow(dl, a, b, focus, px);
            const float r = 32.0f * px;
            Medal(dl, ImVec2(a.x + 70.0f * px, y + row_h * 0.5f), r, t.grade, t.unlocked, px);
            const float tx = a.x + 70.0f * px + r + 28.0f * px, state_w = 200.0f * px;
            const float wrap = b.x - state_w - tx;
            const ImU32 ink = t.unlocked || focus ? PageInk::Text : PageInk::TextDim;
            // The name on one line (cut with an ellipsis when long), what it takes under it.
            std::string name = t.title;
            float ns = 25.0f * px;
            const float ds = 22.0f * px;
            while (ns > 20.0f * px && TextWidth(text_font, ns, name.c_str()) > wrap) ns -= px;
            if (focus && TextWidth(text_font, ns, name.c_str()) > wrap) full = name;
            while (name.size() > 4 && TextWidth(text_font, ns, name.c_str()) > wrap) name.resize(name.size() - 4), name += "...";
            PageText(dl, text_font, ns, ImVec2(tx, y + 14.0f * px), name.c_str(), ink);
            PageText(dl, text_font, ds, ImVec2(tx, y + 50.0f * px), t.detail.c_str(), t.unlocked ? PageInk::Help : PageInk::TextDim);
            const char* state = t.unlocked ? "Unlocked" : "Locked";
            const ImU32 state_ink = t.unlocked ? PageInk::Text : PageInk::TextDim;
            PageText(dl, text_font, ds, ImVec2(b.x - 40.0f * px - TextWidth(text_font, ds, state), y + 18.0f * px), state, state_ink);
            const std::string grade = Upper(GradeName(t.grade));
            PageText(dl, text_font, ds * 0.9f, ImVec2(b.x - 40.0f * px - TextWidth(text_font, ds * 0.9f, grade.c_str()), y + 50.0f * px),
                     grade.c_str(), GradeInk(t.grade, t.unlocked ? 255 : 0xb0));
        }
        dl->PopClipRect();
        if (!full.empty()) {
            const std::vector<std::string> lines = WrapText(full, 22.0f * px, x1 - x0 - 420.0f * px);
            float ly = bottom - 90.0f * px - 24.0f * px * float(lines.size() - 1);
            for (const std::string& line : lines) {
                PageText(dl, text_font, 22.0f * px, ImVec2(o.x + (size.x - TextWidth(text_font, 22.0f * px, line.c_str())) * 0.5f, ly), line.c_str(), PageInk::Help);
                ly += 24.0f * px;
            }
        }
        // Arrows when there is more above or below.
        const float cx = o.x + size.x * 0.5f, t = 10.0f * px, list_end = list_top + float(fit) * (row_h + gap) - gap;
        if (first > 0)
            dl->AddTriangleFilled(ImVec2(cx, list_top - 18.0f * px), ImVec2(cx - t, list_top - 6.0f * px),
                                  ImVec2(cx + t, list_top - 6.0f * px), PageInk::GoldHi);
        if (first + fit < int(list.size()))
            dl->AddTriangleFilled(ImVec2(cx, list_end + 18.0f * px), ImVec2(cx + t, list_end + 6.0f * px),
                                  ImVec2(cx - t, list_end + 6.0f * px), PageInk::GoldHi);
    }
    const Hint hints[2] = {{Button::UpDown, "Scroll"}, {Button::Circle, "Back"}};
    WindowHints(dl, ImVec2(o.x + size.x * 0.5f, bottom - 38.0f * px), px, hints, 2);
    KeysNote(dl, o, size, bottom + 26.0f * px, px, "Keyboard: arrow keys, Page Up/Down, Esc or F2");
    ImGui::End();
    ImGui::PopStyleVar();
}

// The Software Manual page: over the dimmed game, a gold-framed panel saying the manual is open in
// the web browser, its address, and the buttons: Cross opens it again, Circle returns to the game.
void ManualBox() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float px = viewport->Size.y / 1080.0f;
    ImGui::SetNextWindowPos(viewport->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->Size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##manual", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = viewport->Pos, size = viewport->Size;
    dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), PageInk::Shade);
    const float panel_w = std::min(size.x - 80.0f * px, 1100.0f * px), panel_h = 440.0f * px;
    const float x0 = o.x + (size.x - panel_w) * 0.5f, top = o.y + (size.y - 190.0f * px - panel_h) * 0.5f;
    GoldPanel(dl, ImVec2(x0, top), ImVec2(x0 + panel_w, top + panel_h), px);
    const float title_size = 44.0f * px;
    const char* title = "SOFTWARE MANUAL";
    PageText(dl, HeadingFont(), title_size, ImVec2(o.x + (size.x - TextWidth(HeadingFont(), title_size, title)) * 0.5f, top + 40.0f * px),
             title, PageInk::Title);
    Rule(dl, x0 + panel_w * 0.22f, x0 + panel_w * 0.78f, top + 46.0f * px + title_size + 8.0f * px, px);
    auto centred = [&](const char* text, float y, float text_size, ImU32 ink) {
        PageText(dl, text_font, text_size, ImVec2(o.x + (size.x - TextWidth(text_font, text_size, text)) * 0.5f, y), text, ink);
    };
    centred("The game's manual is open in your web browser.", top + 160.0f * px, 32.0f * px, PageInk::Text);
    centred("Switch to it to read (Alt+Tab), then come back here.", top + 210.0f * px, 28.0f * px, PageInk::Help);
    centred(manual_url.c_str(), top + 290.0f * px, 24.0f * px, PageInk::TextDim);
    const Hint hints[2] = {{Button::Cross, "Open again"}, {Button::Circle, "Back to the game"}};
    WindowHints(dl, ImVec2(o.x + size.x * 0.5f, top + panel_h - 40.0f * px), px, hints, 2);
    KeysNote(dl, o, size, top + panel_h + 26.0f * px, px, "Keyboard: Enter, Esc");
    ImGui::End();
    ImGui::PopStyleVar();
}

void ExitPromptBox() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float px = viewport->Size.y / 1080.0f;
    ImGui::SetNextWindowPos(viewport->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->Size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##exit_prompt", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = viewport->Pos, size = viewport->Size;
    dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), PageInk::Shade);

    const float row_h = 50.0f * px, pad = 50.0f * px, question_size = 32.0f * px, text_size = 30.0f * px;
    const bool restart = !exit_restart.empty();
    std::vector<const char*> notes;
    if (restart) notes = {exit_restart.c_str(), "Anything you haven't saved in the game will be lost."};
    if (exit_sixty) {
        notes = {"This is experimental. The game was made for 30 FPS,", "so things will break. It is inevitable.", "",
                 "If you report a bug, please say that you are using 60 FPS,", "and include a photo or video of the issue."};
    }
    const float note_size = 28.0f * px, notes_h = notes.empty() ? 0.0f : 22.0f * px + note_size * 1.3f * float(notes.size());
    float widest = 0.0f;
    for (const char* text : notes) widest = std::max(widest, TextWidth(text_font, note_size, text) + pad * 2.0f);
    const float panel_w = std::min(size.x - 80.0f * px, std::max(820.0f * px, widest));
    const float panel_h = pad * 2.0f + question_size + notes_h + 60.0f * px + row_h * 2.0f + 50.0f * px;
    const float x0 = o.x + (size.x - panel_w) * 0.5f, x1 = x0 + panel_w;
    const float top = o.y + (size.y - panel_h) * 0.45f;
    GoldPanel(dl, ImVec2(x0, top), ImVec2(x1, top + panel_h), px);

    const char* question = exit_sixty ? "Turn on 60 FPS?" : restart ? "Restart the game to apply your changes?" : "Exit the game?";
    PageText(dl, text_font, question_size,
             ImVec2(o.x + (size.x - TextWidth(text_font, question_size, question)) * 0.5f, top + pad), question);

    float line = top + pad + question_size + 22.0f * px;
    for (const char* text : notes) {
        PageText(dl, text_font, note_size, ImVec2(o.x + (size.x - TextWidth(text_font, note_size, text)) * 0.5f, line), text,
                 exit_sixty ? PageInk::Help : PageInk::TextDim);
        line += note_size * 1.3f;
    }

    // YES above NO, as the game asks; exit_focus 1 is Yes.
    const char* const answers[2] = {"YES", "NO"};
    float y = top + pad + question_size + notes_h + 60.0f * px;
    exit_hit_x0 = x0 + panel_w * 0.18f - o.x;
    exit_hit_x1 = x1 - panel_w * 0.18f - o.x;
    for (int i = 0; i < 3; ++i) exit_hit_y[i] = y + row_h * float(i) - o.y;
    for (int i = 0; i < 2; ++i) {
        const int answer = 1 - i;
        const bool focus = answer == exit_focus;
        const ImVec2 a(x0 + panel_w * 0.18f, y), b(x1 - panel_w * 0.18f, y + row_h);
        ChoiceRow(dl, a, b, focus, px);
        const float tw = TextWidth(text_font, text_size, answers[i]);
        PageText(dl, text_font, text_size, ImVec2((a.x + b.x - tw) * 0.5f, y + (row_h - text_size) * 0.5f), answers[i],
                 focus ? PageInk::Text : PageInk::TextDim);
        y += row_h;
    }

    const Hint hints[2] = {{Button::Cross, "Confirm"}, {Button::Circle, "Cancel"}};
    WindowHints(dl, ImVec2(o.x + size.x * 0.5f, top + panel_h - 40.0f * px), px, hints, 2);
    ImGui::End();
    ImGui::PopStyleVar();
}

ImVec2 MouseInViewport(SDL_WindowID id, float x, float y);

// imgui_mutex held. The exit prompt takes every key and button while it is open: up/down (or
// left/right) moves, confirm answers the focused choice, cancel or Start answers No. The mouse
// points at an answer and clicks it; a right click answers No.
bool HandleExitEvent(const SDL_Event& event) {
    int move = 0, answer = -1;
    const auto under = [](ImVec2 at) { // 1 Yes, 0 No, -1 neither
        if (at.x < exit_hit_x0 || at.x > exit_hit_x1 || at.y < exit_hit_y[0] || at.y >= exit_hit_y[2]) return -1;
        return at.y < exit_hit_y[1] ? 1 : 0;
    };
    if (event.type == SDL_EVENT_MOUSE_MOTION) {
        const int at = under(MouseInViewport(event.motion.windowID, event.motion.x, event.motion.y));
        if (at >= 0) exit_focus = at;
        return true;
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        if (event.button.button == SDL_BUTTON_RIGHT) answer = 0;
        if (event.button.button == SDL_BUTTON_LEFT) {
            answer = under(MouseInViewport(event.button.windowID, event.button.x, event.button.y));
        }
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP || event.type == SDL_EVENT_MOUSE_WHEEL) {
        return true;
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
        const SDL_Keycode key = event.key.key;
        move = key == SDLK_UP || key == SDLK_W || key == SDLK_LEFT || key == SDLK_A     ? -1
               : key == SDLK_DOWN || key == SDLK_S || key == SDLK_RIGHT || key == SDLK_D ? 1
                                                                                          : 0;
        if (!event.key.repeat) {
            if (key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE) answer = exit_focus;
            if (key == SDLK_ESCAPE || key == SDLK_BACKSPACE || key == SDLK_F4) answer = 0;
        }
    } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        const u8 button = event.gbutton.button;
        const u8 confirm_btn = SDL_GAMEPAD_BUTTON_SOUTH;
        const u8 cancel_btn = SDL_GAMEPAD_BUTTON_EAST;
        move = button == SDL_GAMEPAD_BUTTON_DPAD_UP || button == SDL_GAMEPAD_BUTTON_DPAD_LEFT     ? -1
               : button == SDL_GAMEPAD_BUTTON_DPAD_DOWN || button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT ? 1
                                                                                                    : 0;
        if (button == confirm_btn) answer = exit_focus;
        if (button == cancel_btn || button == SDL_GAMEPAD_BUTTON_START) answer = 0;
    } else {
        return event.type == SDL_EVENT_KEY_UP || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    }
    if (move) {
        exit_focus = std::clamp(exit_focus - move, 0, 1);
    }
    if (answer >= 0) {
        exit_open = false;
        if (std::exchange(exit_sixty, false)) {
            if (answer == 1) {
                DeceptionSettings::Get().game_fps = 60;
                display_dirty = true;
            }
            return true;
        }
        const bool restart = !exit_restart.empty();
        std::printf("%s Overlay: %s %s%s%s\n", DeceptionLog::Time().c_str(), restart ? "restart" : "exit",
                    answer ? "confirmed" : "declined", restart ? " for " : "", exit_restart.c_str());
        if (answer == 0 && restart) {
            restart_declined = exit_restart;
            ShowNotice("Your changes apply the next time the game starts.", 3500);
        }
        if (answer == 1) {
            restart_wanted = restart;
            SDL_Event quit{};
            quit.type = SDL_EVENT_QUIT; // the window thread ends the process as when the window is closed
            SDL_PushEvent(&quit);
        }
    }
    return true;
}

// The Software Manual page takes every key and button: Cross or Enter opens the manual again,
// Circle, Esc or Backspace returns to the game (its dialog then reports finished).
bool HandleManualEvent(const SDL_Event& event) {
    bool again = false, back = false;
    if (event.type == SDL_EVENT_KEY_DOWN && !event.key.repeat) {
        const SDL_Keycode key = event.key.key;
        again = key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE;
        back = key == SDLK_ESCAPE || key == SDLK_BACKSPACE;
    } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        again = event.gbutton.button == SDL_GAMEPAD_BUTTON_SOUTH;
        back = event.gbutton.button == SDL_GAMEPAD_BUTTON_EAST || event.gbutton.button == SDL_GAMEPAD_BUTTON_START;
    } else {
        return event.type == SDL_EVENT_KEY_UP || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    }
    if (again && !SDL_OpenURL(manual_url.c_str())) std::printf("Overlay: could not open %s: %s\n", manual_url.c_str(), SDL_GetError());
    if (back) {
        std::puts("Overlay: Software Manual closed");
        manual_open = false;
    }
    return true;
}

// The Trophies page takes every key and button while it is open: Up/Down (L1/R1, Page Up/Down a
// page) scroll, Circle, Esc or F2 close it.
bool HandleTrophyEvent(const SDL_Event& event) {
    int move = 0;
    bool close = false;
    if (event.type == SDL_EVENT_KEY_DOWN) {
        const SDL_Keycode key = event.key.key;
        move = key == SDLK_UP || key == SDLK_W ? -1 : key == SDLK_DOWN || key == SDLK_S ? 1
               : key == SDLK_PAGEUP ? -6 : key == SDLK_PAGEDOWN ? 6 : key == SDLK_HOME ? -1000 : key == SDLK_END ? 1000 : 0;
        close = !event.key.repeat && (key == SDLK_ESCAPE || key == SDLK_BACKSPACE || key == SDLK_F2);
    } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        const u8 button = event.gbutton.button;
        move = button == SDL_GAMEPAD_BUTTON_DPAD_UP ? -1 : button == SDL_GAMEPAD_BUTTON_DPAD_DOWN ? 1
               : button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER ? -6 : button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER ? 6 : 0;
        close = button == SDL_GAMEPAD_BUTTON_EAST || button == SDL_GAMEPAD_BUTTON_START || button == SDL_GAMEPAD_BUTTON_BACK;
    } else {
        return event.type == SDL_EVENT_KEY_UP || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    }
    if (move) {
        std::scoped_lock lock{trophy_mutex};
        int count = 0;
        for (const Trophy& t : trophies) count += !t.title.empty();
        trophy_focus = std::clamp(trophy_focus + move, 0, std::max(0, count - 1));
    }
    if (close) trophies_open = false; // back to the Display Settings page when it was opened from there
    return true;
}

// A mouse position in the window (SDL's points) as the overlay's viewport pixels.
ImVec2 MouseInViewport(SDL_WindowID id, float x, float y) {
    int w = 0, h = 0;
    SDL_Window* window = SDL_GetWindowFromID(id);
    const ImVec2 size = ImGui::GetMainViewport()->Size;
    if (!window || !SDL_GetWindowSize(window, &w, &h) || w <= 0 || h <= 0) return ImVec2(x, y);
    return ImVec2(x * size.x / float(w), y * size.y / float(h));
}
// The panel's row under a mouse position (viewport pixels), or -1.
int DisplayRowUnder(ImVec2 at) {
    if (at.x < display_hit.x0 || at.x > display_hit.x1) return -1;
    for (int row = 0; row < display_hit.rows; ++row) {
        if (at.y >= display_hit.y0[row] && at.y < display_hit.y1[row]) return row;
    }
    return -1;
}

// The panel takes every key, button and mouse event while it is open (the game sees neutral input).
// The mouse points at a row; a left click changes it (on its left arrow, back a step), the wheel
// steps it either way, a right click or a click outside the panel closes it.
bool HandleDisplayEvent(const SDL_Event& event) {
    int move = 0, change = 0, tab = 0;
    bool close = false;
    if (event.type == SDL_EVENT_MOUSE_MOTION) {
        const int row = DisplayRowUnder(MouseInViewport(event.motion.windowID, event.motion.x, event.motion.y));
        if (row >= 0 && DisplayRowAt(TabRows()[size_t(row)]).enabled) display_row = row;
        return true;
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_DOWN) {
        const ImVec2 at = MouseInViewport(event.button.windowID, event.button.x, event.button.y);
        const int row = DisplayRowUnder(at);
        if (event.button.button == SDL_BUTTON_LEFT && at.y >= display_hit.tab_y0 && at.y < display_hit.tab_y1) {
            for (int t = 0; t < int(DisplayTabs.size()); ++t) {
                if (at.x >= display_hit.tab_x0[t] && at.x < display_hit.tab_x1[t]) tab = t - display_tab;
            }
        }
        const bool in_panel = at.x >= display_hit.panel_x0 && at.x <= display_hit.panel_x1 &&
                              at.y >= display_hit.panel_y0 && at.y <= display_hit.panel_y1;
        if (event.button.button == SDL_BUTTON_RIGHT || (event.button.button == SDL_BUTTON_LEFT && !in_panel)) {
            close = true;
        } else if (event.button.button == SDL_BUTTON_LEFT && row >= 0 && DisplayRowAt(TabRows()[size_t(row)]).enabled) {
            display_row = row;
            const float arrow = (display_hit.y1[row] - display_hit.y0[row]) * 1.2f;
            change = at.x < display_hit.value_x[row] && at.x >= display_hit.value_x[row] - arrow ? -1 : 1;
        }
    } else if (event.type == SDL_EVENT_MOUSE_WHEEL) {
        float mx = 0, my = 0;
        SDL_GetMouseState(&mx, &my);
        const int row = DisplayRowUnder(MouseInViewport(event.wheel.windowID, mx, my));
        if (row >= 0 && DisplayRowAt(TabRows()[size_t(row)]).enabled && event.wheel.y != 0.0f) {
            display_row = row;
            change = event.wheel.y > 0.0f ? 1 : -1;
        }
    } else if (event.type == SDL_EVENT_MOUSE_BUTTON_UP) {
        return true;
    } else if (event.type == SDL_EVENT_KEY_DOWN) {
        const SDL_Keycode key = event.key.key;
        move = key == SDLK_UP || key == SDLK_W ? -1 : key == SDLK_DOWN || key == SDLK_S ? 1 : 0;
        change = key == SDLK_LEFT || key == SDLK_A ? -1
                 : key == SDLK_RIGHT || key == SDLK_D || key == SDLK_RETURN || key == SDLK_KP_ENTER ||
                         key == SDLK_SPACE
                     ? 1
                     : 0;
        tab = key == SDLK_Q || key == SDLK_PAGEUP ? -1 : key == SDLK_E || key == SDLK_PAGEDOWN || key == SDLK_TAB ? 1 : 0;
        if (event.key.repeat) tab = 0;
        close = !event.key.repeat && (key == SDLK_ESCAPE || key == SDLK_BACKSPACE || key == SDLK_F10);
    } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        const u8 button = event.gbutton.button;
        const u8 confirm_btn = SDL_GAMEPAD_BUTTON_SOUTH;
        const u8 cancel_btn = SDL_GAMEPAD_BUTTON_EAST;
        move = button == SDL_GAMEPAD_BUTTON_DPAD_UP ? -1 : button == SDL_GAMEPAD_BUTTON_DPAD_DOWN ? 1 : 0;
        change = button == SDL_GAMEPAD_BUTTON_DPAD_LEFT ? -1
                 : button == SDL_GAMEPAD_BUTTON_DPAD_RIGHT || button == confirm_btn ? 1
                                                                                      : 0;
        tab = button == SDL_GAMEPAD_BUTTON_LEFT_SHOULDER ? -1 : button == SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER ? 1 : 0;
        close = button == cancel_btn || button == SDL_GAMEPAD_BUTTON_START || button == SDL_GAMEPAD_BUTTON_BACK;
    } else {
        return event.type == SDL_EVENT_KEY_UP || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    }
    if (tab) {
        const int count = int(DisplayTabs.size());
        display_tab = (display_tab + tab + count) % count;
        display_row = 0;
        display_hit.rows = 0; // until the new rows are drawn
        change = move = 0;
    }
    if (move) { // greyed-out rows are passed over
        const int count = int(TabRows().size());
        for (int i = 0; i < count; ++i) {
            display_row = (display_row + move + count) % count;
            if (DisplayRowAt(TabRows()[size_t(display_row)]).enabled) break;
        }
    }
    if (change) {
        ChangeDisplayRow(TabRows()[size_t(display_row)], change);
    }
    if (close) {
        CloseDisplaySettings();
    }
    return true;
}

void LoadingScreen() {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x * 0.5f,
                                   viewport->WorkPos.y + viewport->WorkSize.y * 0.5f),
                            ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(viewport->WorkSize.x * 0.4f, 0.0f), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.0f);
    ImGui::Begin("##loading", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    const u32 done = loading_done, total = loading_total;
    ImGui::SetWindowFontScale(1.6f);
    ImGui::TextUnformatted(total ? "Loading shader cache..." : "Preparing graphics...");
    ImGui::SetWindowFontScale(1.0f);
    if (total) {
        char count[64];
        std::snprintf(count, sizeof(count), "%u / %u (%u%%)", done, total, u32(u64(done) * 100 / total));
        ImGui::ProgressBar(float(done) / float(total), ImVec2(-1.0f, 0.0f), count);
    }
    ImGui::End();
}

void BackgroundLoading() {
    const u32 done = background_done, total = std::max(background_total.load(), 1u);
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float pad = 12.0f * base_scale;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + pad, viewport->WorkPos.y + viewport->WorkSize.y - pad),
                            ImGuiCond_Always, ImVec2(0.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(0.35f);
    ImGui::Begin("##background_loading", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    ImGui::TextDisabled("Loading shader cache %u%%", u32(u64(done) * 100 / total));
    ImGui::End();
}

bool NoticeActive() {
    return notice_until.load(std::memory_order_relaxed) > NowMs();
}

// Lower-right notes stack upward from `bottom`: the notice, then the shader notes.
template <typename Body>
void CornerNote(const char* id, float& bottom, float alpha, Body&& body) {
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float pad = 12.0f * base_scale;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + viewport->WorkSize.x - pad, bottom), ImGuiCond_Always,
                            ImVec2(1.0f, 1.0f));
    ImGui::SetNextWindowBgAlpha(alpha);
    ImGui::Begin(id, nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoNav |
                     ImGuiWindowFlags_NoFocusOnAppearing);
    body();
    bottom -= ImGui::GetWindowHeight() + pad / 2;
    ImGui::End();
}

// The game's frames (NoteGameFrame), counted over half-second windows for the FPS counter.
std::atomic<u32> fps_frames{0};
s64 fps_window_start = 0; ///< imgui_mutex held, as the two below
float fps_value = 0.0f, fps_frame_ms = 0.0f;

// imgui_mutex held: the FPS counter in the top-left corner.
void FpsCounter() {
    const s64 now = NowMs();
    if (!fps_window_start) fps_window_start = now;
    if (const s64 elapsed = now - fps_window_start; elapsed >= 500) {
        const u32 frames = fps_frames.exchange(0, std::memory_order_relaxed);
        fps_value = float(frames) * 1000.0f / float(elapsed);
        fps_frame_ms = frames ? float(elapsed) / float(frames) : 0.0f;
        fps_window_start = now;
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float pad = 12.0f * base_scale;
    ImGui::SetNextWindowPos(ImVec2(viewport->WorkPos.x + pad, viewport->WorkPos.y + pad), ImGuiCond_Always);
    ImGui::SetNextWindowBgAlpha(0.45f);
    ImGui::Begin("##fps_counter", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    u32 width, height;
    DeceptionLog::Drawn(width, height);
    if (width) {
        ImGui::Text("%.0f FPS  %.1f ms  %u x %u", fps_value, fps_frame_ms, width, height);
    } else {
        ImGui::Text("%.0f FPS  %.1f ms", fps_value, fps_frame_ms);
    }
    ImGui::End();
}

void Notice(float& bottom) {
    std::string text;
    {
        std::scoped_lock lock{notice_mutex};
        text = notice_text;
    }
    CornerNote("##notice", bottom, 0.6f, [&] { ImGui::TextUnformatted(text.c_str()); });
}

// DECEPTION_SHADER_NOTES=1: shader cache and compile notes in the corner.
const bool shader_notes = [] {
    const char* env = std::getenv("DECEPTION_SHADER_NOTES");
    return env && *env != '0';
}();

bool PrefetchActive() {
    const u32 total = prefetch_total;
    return shader_notes && total && (prefetch_done < total || prefetch_until > NowMs());
}

void ShaderPrefetch(float& bottom) {
    const u32 done = prefetch_done, total = std::max(prefetch_total.load(), 1u);
    CornerNote("##shader_prefetch", bottom, 0.35f, [&] {
        if (done >= total) {
            ImGui::TextDisabled("Shader cache ready (%u)", total);
            return;
        }
        ImGui::TextDisabled("Reading shader cache %u%% (%u/%u)", u32(u64(done) * 100 / total), done, total);
        ImGui::ProgressBar(float(done) / float(total), ImVec2(ImGui::GetContentRegionAvail().x, 4.0f * base_scale),
                           "");
    });
}

bool CompileNoteActive() {
    return shader_notes && (compile_pending || compile_until > NowMs());
}

void ShaderCompiles(float& bottom) {
    const u32 pending = compile_pending, count = compile_count, waits = compile_waits;
    CornerNote("##shader_compiles", bottom, 0.35f, [&] {
        if (pending) {
            ImGui::TextDisabled("Compiling shaders (%u left)", pending);
        } else {
            ImGui::TextDisabled("Compiled %u new shader%s", count, count == 1 ? "" : "s");
        }
        if (waits) {
            ImGui::TextDisabled("Waited for %u build%s", waits, waits == 1 ? "" : "s");
        }
    });
}

void ConfigureContext() {
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr; // window positions are not kept
    io.BackendPlatformName = "deception";
    ImGui::StyleColorsDark();
    ImGuiStyle& style = ImGui::GetStyle();
    style.WindowRounding = 10.0f;
    style.ChildRounding = 8.0f;
    style.FrameRounding = 5.0f;
    style.WindowPadding = ImVec2(20.0f, 16.0f);
    style.ItemSpacing = ImVec2(10.0f, 7.0f);
    style.WindowBorderSize = 1.0f;
    ImVec4* c = style.Colors;
    c[ImGuiCol_Text] = Ink::Text;
    c[ImGuiCol_TextDisabled] = Ink::Muted;
    c[ImGuiCol_WindowBg] = ImVec4(Ink::Bg.x, Ink::Bg.y, Ink::Bg.z, 0.97f);
    c[ImGuiCol_ChildBg] = ImVec4(0, 0, 0, 0);
    c[ImGuiCol_Border] = Ink::Line;
    c[ImGuiCol_Separator] = Ink::Line;
    c[ImGuiCol_FrameBg] = Ink::Card;
    c[ImGuiCol_PlotHistogram] = Ink::Accent;
    ImFontConfig font_config;
    font_config.FontDataOwnedByAtlas = false;
    io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(deception_font_ttf),
                                   int(deception_font_ttf_end - deception_font_ttf), 18.0f, &font_config);
    startup_audio_channels = DeceptionSettings::Get().audio_channels;
    title_font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(deception_title_font_ttf),
                                                int(deception_title_font_ttf_end - deception_title_font_ttf), 18.0f,
                                                &font_config);
    text_font = io.Fonts->AddFontFromMemoryTTF(const_cast<unsigned char*>(deception_text_font_ttf),
                                               int(deception_text_font_ttf_end - deception_text_font_ttf), 18.0f,
                                               &font_config);
}

// imgui_mutex held. The backend frees a texture some frames after its last use.
void RetireChoiceTextures() {
    for (ImTextureData* tex : choice_textures) {
        if (tex) {
            tex->WantDestroyNextFrame = true;
            choice_retired.push_back(tex);
        }
    }
    choice_textures.clear();
    choice_pictures.clear();
    choice_retiring = !choice_retired.empty();
}

// imgui_mutex held, before NewFrame: new pictures become textures, destroyed ones are freed.
void UpdateChoiceTextures() {
    if (!choice_pictures.empty()) {
        choice_textures.assign(choice_pictures.size(), nullptr);
        for (size_t i = 0; i < choice_pictures.size(); ++i) {
            const DeceptionPng::Image& picture = choice_pictures[i];
            if (picture.rgba.empty()) {
                continue;
            }
            ImTextureData* tex = IM_NEW(ImTextureData)();
            tex->Create(ImTextureFormat_RGBA32, picture.width, picture.height);
            std::memcpy(tex->GetPixels(), picture.rgba.data(), picture.rgba.size());
            ImGui::RegisterUserTexture(tex);
            choice_textures[i] = tex;
        }
        choice_pictures.clear();
    }
    std::erase_if(choice_retired, [](ImTextureData* tex) {
        if (tex->Status != ImTextureStatus_Destroyed) {
            return false;
        }
        ImGui::UnregisterUserTexture(tex);
        IM_DELETE(tex);
        return true;
    });
    choice_retiring = !choice_retired.empty();
}

void StartSplashFade(const char* why) {
    int shown = SplashShown;
    splash_fade_from = NowMs();
    if (splash_state.compare_exchange_strong(shown, SplashFading)) {
        std::printf("Splash: %s after %.1f s\n", why, double(splash_fade_from - splash_since) / 1000.0);
    }
}

// imgui_mutex held, before NewFrame and UpdateChoiceTextures: the picture becomes a texture, and
// one faded out is retired.
void UpdateSplashTexture() {
    if (!splash_picture.rgba.empty()) {
        splash_texture = IM_NEW(ImTextureData)();
        splash_texture->Create(ImTextureFormat_RGBA32, splash_picture.width, splash_picture.height);
        std::memcpy(splash_texture->GetPixels(), splash_picture.rgba.data(), splash_picture.rgba.size());
        ImGui::RegisterUserTexture(splash_texture);
        splash_picture = {};
    }
    const int state = splash_state;
    if (state == SplashShown && NowMs() - splash_since > kSplashMaxMs) {
        StartSplashFade("no game picture yet, hidden");
    }
    if (state == SplashFading && NowMs() - splash_fade_from >= kSplashFadeMs) {
        splash_state = SplashDone;
        if (splash_texture) {
            splash_texture->WantDestroyNextFrame = true;
            choice_retired.push_back(splash_texture);
            choice_retiring = true;
            splash_texture = nullptr;
        }
    }
}

// The start-up picture fitted to the window (black bars like the game's frame), under the rest.
void Splash() {
    const int state = splash_state;
    if (!splash_texture || (state != SplashShown && state != SplashFading)) {
        return;
    }
    float alpha = 1.0f;
    if (state == SplashFading) {
        alpha = std::clamp(1.0f - float(NowMs() - splash_fade_from) / float(kSplashFadeMs), 0.0f, 1.0f);
    }
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    const float w = float(splash_texture->Width), h = float(splash_texture->Height);
    const float scale = std::min(viewport->Size.x / w, viewport->Size.y / h);
    const ImVec2 size(w * scale, h * scale);
    const ImVec2 p0(viewport->Pos.x + (viewport->Size.x - size.x) * 0.5f,
                    viewport->Pos.y + (viewport->Size.y - size.y) * 0.5f);
    ImGui::GetBackgroundDrawList()->AddImage(splash_texture->GetTexRef(), p0, ImVec2(p0.x + size.x, p0.y + size.y),
                                             ImVec2(0, 0), ImVec2(1, 1),
                                             IM_COL32(255, 255, 255, int(alpha * 255.0f + 0.5f)));
}

// The save list takes the keys and buttons that move and confirm; the rest stays with the game
// (held neutral by CapturesInput).
bool HandleChoiceEvent(const SDL_Event& event) {
    int move = 0, finish = 0; // finish: 1 accept, 2 cancel
    if (event.type == SDL_EVENT_KEY_DOWN) {
        const SDL_Keycode key = event.key.key;
        move = key == SDLK_UP || key == SDLK_W ? -1 : key == SDLK_DOWN || key == SDLK_S ? 1 : 0;
        finish = key == SDLK_RETURN || key == SDLK_KP_ENTER || key == SDLK_SPACE ? 1
                 : key == SDLK_ESCAPE || key == SDLK_BACKSPACE                   ? 2
                                                                                 : 0;
    } else if (event.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN) {
        const u8 button = event.gbutton.button;
        move = button == SDL_GAMEPAD_BUTTON_DPAD_UP ? -1 : button == SDL_GAMEPAD_BUTTON_DPAD_DOWN ? 1 : 0;
        const u8 confirm_btn = SDL_GAMEPAD_BUTTON_SOUTH;
        const u8 cancel_btn = SDL_GAMEPAD_BUTTON_EAST;
        finish = button == confirm_btn ? 1 : button == cancel_btn ? 2 : 0;
    } else {
        return event.type == SDL_EVENT_KEY_UP || event.type == SDL_EVENT_GAMEPAD_BUTTON_UP;
    }
    const int count = int(choice_items.size());
    if (move && count) {
        choice_index = (choice_index + move + count) % count;
    }
    if (finish) {
        choice_result = finish == 1 && count ? choice_index : -2;
        choice_active = false;
        RetireChoiceTextures();
    }
    return true;
}

// A saved screenshot: a flash of the screen and a camera's click as it is taken, then a card in the
// lower right corner with the picture, small, and its file name.
constexpr s64 kShotCardMs = 3500, kShotFlashMs = 280, kShotFadeMs = 250;
std::mutex shot_mutex;
DeceptionPng::Image shot_picture;         // waits to become shot_texture
std::string shot_name;
ImTextureData* shot_texture = nullptr;    // imgui_mutex held
std::atomic<s64> shot_flash{0}, shot_since{0};

bool ScreenshotCardActive() {
    const s64 now = NowMs();
    return now - shot_flash < kShotFlashMs || now - shot_since < kShotCardMs + kShotFadeMs || shot_texture;
}

// Two short bursts of filtered noise, a shutter opening and closing; made here, as the trophy chime.
void PlayShutter() {
    static SDL_AudioStream* stream = nullptr;
    constexpr int rate = 48000;
    if (!stream) {
        if (!SDL_WasInit(SDL_INIT_AUDIO) && !SDL_InitSubSystem(SDL_INIT_AUDIO)) return;
        const SDL_AudioSpec spec{SDL_AUDIO_F32, 1, rate};
        stream = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        if (!stream) return;
        SDL_ResumeAudioStreamDevice(stream);
    }
    std::vector<float> pcm(rate / 6, 0.0f);
    u32 seed = 0x2545f491;
    float low = 0.0f;
    for (size_t i = 0; i < pcm.size(); ++i) {
        seed ^= seed << 13, seed ^= seed >> 17, seed ^= seed << 5;
        const float t = float(i) / rate, noise = float(s32(seed)) / 2147483648.0f;
        low += (noise - low) * 0.45f;
        const float open = std::exp(-t * 260.0f), close = t < 0.07f ? 0.0f : 0.8f * std::exp(-(t - 0.07f) * 170.0f);
        pcm[i] = 0.30f * low * (open + close);
    }
    SDL_ClearAudioStream(stream);
    SDL_SetAudioStreamGain(stream, deception_gpu_audio_gain()); // the player's volume
    SDL_PutAudioStreamData(stream, pcm.data(), int(pcm.size() * sizeof(float)));
}

// imgui_mutex held, before NewFrame: a new picture becomes the texture; one no longer shown is retired.
void UpdateScreenshotTexture() {
    DeceptionPng::Image picture;
    {
        std::scoped_lock lock{shot_mutex};
        picture = std::exchange(shot_picture, {});
    }
    if (shot_texture && (!picture.rgba.empty() || NowMs() - shot_since >= kShotCardMs + kShotFadeMs)) {
        shot_texture->WantDestroyNextFrame = true;
        choice_retired.push_back(shot_texture);
        choice_retiring = true;
        shot_texture = nullptr;
    }
    if (picture.rgba.empty()) return;
    shot_texture = IM_NEW(ImTextureData)();
    shot_texture->Create(ImTextureFormat_RGBA32, picture.width, picture.height);
    std::memcpy(shot_texture->GetPixels(), picture.rgba.data(), picture.rgba.size());
    ImGui::RegisterUserTexture(shot_texture);
}

void ScreenshotCard() {
    static s64 clicked = 0;
    if (const s64 flash = shot_flash; flash != clicked) {
        clicked = flash;
        PlayShutter();
    }
    const s64 now = NowMs(), age = now - shot_since;
    const ImGuiViewport* viewport = ImGui::GetMainViewport();
    ImGui::SetNextWindowPos(viewport->Pos, ImGuiCond_Always);
    ImGui::SetNextWindowSize(viewport->Size, ImGuiCond_Always);
    ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);
    ImGui::Begin("##screenshot_card", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoInputs |
                     ImGuiWindowFlags_NoNav | ImGuiWindowFlags_NoFocusOnAppearing);
    ImDrawList* dl = ImGui::GetWindowDrawList();
    const ImVec2 o = viewport->Pos, size = viewport->Size;
    if (const s64 flash = now - shot_flash; flash < kShotFlashMs) {
        const float left = 1.0f - float(flash) / float(kShotFlashMs);
        dl->AddRectFilled(o, ImVec2(o.x + size.x, o.y + size.y), IM_COL32(255, 255, 255, int(110.0f * left * left)));
    }
    if (shot_texture && age < kShotCardMs + kShotFadeMs) {
        const float shown = std::clamp(std::min(float(age) / float(kShotFadeMs), float(kShotCardMs + kShotFadeMs - age) / float(kShotFadeMs)), 0.0f, 1.0f);
        const int alpha = int(255.0f * shown);
        auto ink = [&](ImU32 c) { return (c & ~IM_COL32_A_MASK) | (ImU32(((c >> IM_COL32_A_SHIFT) & 0xff) * u32(alpha) / 255) << IM_COL32_A_SHIFT); };
        const float px = size.y / 1080.0f, margin = 28.0f * px, pad = 16.0f * px;
        const float pw = 256.0f * px, ph = pw * float(shot_texture->Height) / float(shot_texture->Width);
        const float head = 32.0f * px, small = 23.0f * px;
        std::string name;
        {
            std::scoped_lock lock{shot_mutex};
            name = shot_name;
        }
        const char* title = "Screenshot saved";
        const char* where = "in the screenshots folder of your saves";
        const float text_w = std::max({TextWidth(text_font, head, title), TextWidth(text_font, small, name.c_str()), TextWidth(text_font, small, where)});
        const float w = pad + pw + 22.0f * px + text_w + 26.0f * px, h = ph + 2 * pad;
        // It slides in from the right.
        const float slide = (1.0f - shown) * 40.0f * px;
        const ImVec2 b(o.x + size.x - margin + slide, o.y + size.y - margin), a(b.x - w, b.y - h);
        dl->AddRectFilled(a, b, ink(IM_COL32(0x01, 0x00, 0x00, 0xf6)));
        dl->AddRect(a, b, ink(PageInk::GoldHi), 0.0f, 0, std::max(1.0f, 2.0f * px));
        dl->AddRect(ImVec2(a.x + 5 * px, a.y + 5 * px), ImVec2(b.x - 5 * px, b.y - 5 * px), ink(PageInk::GoldDim), 0.0f, 0, px);
        const ImVec2 p(a.x + pad, a.y + pad);
        dl->AddImage(shot_texture->GetTexRef(), p, ImVec2(p.x + pw, p.y + ph), ImVec2(0, 0), ImVec2(1, 1), IM_COL32(255, 255, 255, alpha));
        const float tx = p.x + pw + 22.0f * px, ty = a.y + (h - head - 2 * small - 20.0f * px) * 0.5f;
        PageText(dl, text_font, head, ImVec2(tx, ty), title, ink(PageInk::Title));
        PageText(dl, text_font, small, ImVec2(tx, ty + head + 10.0f * px), name.c_str(), ink(PageInk::Text));
        PageText(dl, text_font, small, ImVec2(tx, ty + head + small + 20.0f * px), where, ink(PageInk::Help));
    }
    ImGui::End();
    ImGui::PopStyleVar();
}

void DrawWindows() {
    SettleResolution(false);
    Splash();
    if (loading) {
        LoadingScreen();
    }
    float corner = ImGui::GetMainViewport()->WorkPos.y + ImGui::GetMainViewport()->WorkSize.y - 12.0f * base_scale;
    TrophyCard();
    if (ScreenshotCardActive()) corner -= 214.0f * ImGui::GetMainViewport()->Size.y / 1080.0f; // the notes go above its card
    if (NoticeActive() && !display_open && !exit_open && !trophies_open) { // their button hints use the bottom of the screen
        Notice(corner);
    }
    if (PrefetchActive() && !loading) {
        ShaderPrefetch(corner);
    }
    if (CompileNoteActive() && !loading) {
        ShaderCompiles(corner);
    }
    if (background_total && !loading) {
        BackgroundLoading();
    }
    if (text_entry_active) {
        TextEntryBox();
    }
    if (choice_active) {
        ChoiceBox();
    }
    if (DeceptionSettings::Get().fps_counter.load(std::memory_order_relaxed) && !loading) {
        FpsCounter();
    }
    if (manual_open && !choice_active) {
        ManualBox();
    } else if (trophies_open && !choice_active) {
        TrophyListBox();
    } else if (display_open && !(exit_open && exit_sixty) && !choice_active) {
        DisplaySettingsBox();
    } else if (exit_open && !choice_active) {
        ExitPromptBox();
    }
    if (ScreenshotCardActive()) {
        ScreenshotCard();
    }
}

} // namespace

void Init(const Vulkan::Instance& instance, vk::Format format, u32 image_count) {
    std::scoped_lock lock{imgui_mutex};
    if (initialized) {
        return;
    }
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ConfigureContext();

    const vk::Instance vk_instance = instance.GetInstance();
    ImGui_ImplVulkan_LoadFunctions(
        instance.ApiVersion(),
        [](const char* name, void* user) {
            return VULKAN_HPP_DEFAULT_DISPATCHER.vkGetInstanceProcAddr(*static_cast<const vk::Instance*>(user),
                                                                       name);
        },
        const_cast<vk::Instance*>(&vk_instance));

    const VkFormat color_format = static_cast<VkFormat>(format);
    ImGui_ImplVulkan_InitInfo info{};
    info.ApiVersion = instance.ApiVersion();
    info.Instance = vk_instance;
    info.PhysicalDevice = instance.GetPhysicalDevice();
    info.Device = instance.GetDevice();
    info.QueueFamily = instance.GetGraphicsQueueFamilyIndex();
    info.Queue = instance.GetGraphicsQueue();
    // The font atlas plus the save list pictures (up to 33, and a closed list's until freed).
    info.DescriptorPoolSize = 96;
    info.MinImageCount = std::max(image_count, 2u);
    info.ImageCount = std::max(image_count, 2u);
    info.UseDynamicRendering = true;
    info.PipelineInfoMain.PipelineRenderingCreateInfo = {
        .sType = VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR,
        .colorAttachmentCount = 1,
        .pColorAttachmentFormats = &color_format,
    };
    if (!ImGui_ImplVulkan_Init(&info)) {
        std::printf("Overlay: ImGui Vulkan backend init failed\n");
        ImGui::DestroyContext();
        return;
    }
    initialized = true;
}

bool HandleEvent(const SDL_Event& event) {
    std::scoped_lock lock{imgui_mutex};
    if (!initialized) {
        return false;
    }
    if (choice_active) {
        return HandleChoiceEvent(event);
    }
    if (manual_open) {
        return HandleManualEvent(event);
    }
    if (trophies_open) {
        return HandleTrophyEvent(event);
    }
    if (display_open && !(exit_open && exit_sixty)) { // the 60 FPS warning comes over the page
        return HandleDisplayEvent(event);
    }
    if (exit_open) {
        return HandleExitEvent(event);
    }
    // Esc opens the Display Settings page (F10 too, as before); Esc, Backspace or a right click close it.
    if (event.type == SDL_EVENT_KEY_DOWN && (event.key.key == SDLK_ESCAPE || event.key.key == SDLK_F10) &&
        !event.key.repeat && !text_entry_active) {
        display_row = 0;
        display_open = true;
        return true;
    }
    // F12 saves the game's picture, without the overlay, to the save folder's screenshots.
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F12 && !event.key.repeat) {
        VideoCore::RequestScreenshot(VideoCore::ScreenshotRequest::GameOnly);
        return true;
    }
    // F9 with the problem recorder on: the last 30 seconds go to the log folder, with a screenshot.
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F9 && !event.key.repeat && !text_entry_active &&
        SaveRecording()) {
        return true;
    }
    // F2 opens the Trophies page.
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F2 && !event.key.repeat && !text_entry_active) {
        trophy_focus = 0;
        trophies_open = true;
        return true;
    }
    // F3 shows or hides the FPS counter (saved at once).
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F3 && !event.key.repeat && !text_entry_active) {
        auto& s = DeceptionSettings::Get();
        s.fps_counter = !s.fps_counter;
        DeceptionSettings::SaveDisplay();
        return true;
    }
    // F4 asks to close the game anywhere; Alt+F4 still closes the window at once.
    if (event.type == SDL_EVENT_KEY_DOWN && event.key.key == SDLK_F4 && !event.key.repeat && !text_entry_active &&
        !(event.key.mod & SDL_KMOD_ALT)) {
        OpenPrompt();
        return true;
    }
    return false;
}

void OpenDisplaySettings() {
    std::scoped_lock lock{imgui_mutex};
    if (!display_open) {
        display_row = 0;
        display_open = true;
    }
}

bool DisplaySettingsOpen() {
    return display_open;
}

void OpenExitPrompt() {
    std::scoped_lock lock{imgui_mutex};
    if (!exit_open) {
        OpenPrompt();
    }
}

bool RestartWanted() {
    return restart_wanted;
}

void FlashScreenshot() {
    shot_flash = NowMs();
}

void ShowScreenshot(DeceptionPng::Image picture, const std::string& name) {
    std::scoped_lock lock{shot_mutex};
    shot_picture = std::move(picture);
    shot_name = name;
    shot_since = NowMs();
}

void ShowNotice(const std::string& text, int milliseconds) {
    {
        std::scoped_lock lock{notice_mutex};
        notice_text = text;
    }
    notice_until.store(NowMs() + milliseconds, std::memory_order_relaxed);
}

void SetBackgroundLoading(u32 done, u32 total) {
    background_done = done;
    background_total = total;
}

void SetShaderPrefetch(u32 done, u32 total) {
    if (total && done >= total) {
        prefetch_until = NowMs() + 2000;
    }
    prefetch_done = done;
    prefetch_total = total;
}

void NoteShaderCompiles(u32 pending, u32 started, u32 waits) {
    const s64 now = NowMs();
    if (!compile_pending && compile_until <= now) {
        compile_count = 0; // a new burst
        compile_waits = 0;
    }
    compile_count += started;
    compile_waits += waits;
    compile_pending = pending;
    compile_until = now + 2000;
}

void SetLoading(bool active, u32 done, u32 total) {
    loading_done = done;
    loading_total = total;
    loading = active;
}

void SetSplash(DeceptionPng::Image picture) {
    std::scoped_lock lock{imgui_mutex};
    if (picture.rgba.empty() || splash_state != SplashNone) {
        return;
    }
    splash_picture = std::move(picture);
    splash_since = NowMs();
    splash_state = SplashShown;
}

bool SplashWaiting() {
    return splash_state == SplashShown;
}

// Two picture frames in a row: a single stray one (a buffer not yet cleared) keeps the splash.
void NoteSplashFrame(bool picture) {
    if (!picture) {
        splash_lit_frames = 0;
    } else if (++splash_lit_frames >= 2) {
        StartSplashFade("game picture");
    }
}

bool TrophyCardActive() {
    std::scoped_lock lock{trophy_mutex};
    return !trophy_cards.empty();
}

bool Visible() {
    const int splash = splash_state;
    return initialized && (splash == SplashShown || splash == SplashFading || loading ||background_total || PrefetchActive() || CompileNoteActive() ||
                           text_entry_active || choice_active || choice_retiring || NoticeActive() || ScreenshotCardActive() || display_open ||
                           exit_open || trophies_open || manual_open || TrophyCardActive() ||
                           DeceptionSettings::Get().fps_counter.load(std::memory_order_relaxed));
}

void NoteGameFrame() {
    fps_frames.fetch_add(1, std::memory_order_relaxed);
}

void OpenManual(const std::string& url) {
    {
        std::scoped_lock lock{imgui_mutex};
        manual_url = url;
        manual_open = true;
    }
    std::printf("Overlay: Software Manual: opening %s in the web browser\n", url.c_str());
    if (!SDL_OpenURL(url.c_str())) std::printf("Overlay: could not open the browser: %s\n", SDL_GetError());
}

bool ManualOpen() {
    return manual_open;
}

void CloseManual() {
    manual_open = false;
}

void SetTrophy(int id, int grade, const std::string& title, const std::string& detail, bool unlocked) {
    if (id < 0 || id >= 1024) return;
    std::scoped_lock lock{trophy_mutex};
    if (trophies.size() <= size_t(id)) trophies.resize(size_t(id) + 1);
    Trophy& t = trophies[size_t(id)];
    t.id = id;
    t.grade = grade;
    t.title = title;
    t.detail = detail;
    t.unlocked = t.unlocked || unlocked;
}

void QueueTrophyCard(int id, const std::string& title, const std::string& detail) {
    std::scoped_lock lock{trophy_mutex};
    if (id >= 0 && id < 1024) {
        if (trophies.size() <= size_t(id)) trophies.resize(size_t(id) + 1);
        Trophy& t = trophies[size_t(id)];
        t.id = id;
        if (t.title.empty()) t.title = title;
        if (t.detail.empty()) t.detail = detail;
        t.unlocked = true;
    }
    if (trophy_cards.empty()) trophy_card_since = 0;
    trophy_cards.push_back(id);
    std::printf("Overlay: trophy %d card\n", id);
}

bool CapturesInput() {
    return text_entry_active || choice_active || display_open || exit_open || trophies_open || manual_open;
}

void BeginChoice(const std::string& title, const std::vector<std::string>& items,
                 std::vector<DeceptionPng::Image> pictures, int focus, const std::string& preview_label,
                 DeceptionPng::Image preview) {
    std::scoped_lock lock{imgui_mutex};
    RetireChoiceTextures();
    choice_pictures = std::move(pictures);
    choice_pictures.resize(items.size());
    choice_preview_label = preview_label;
    if (!preview_label.empty()) choice_pictures.push_back(std::move(preview));
    choice_title = title;
    choice_items = items;
    choice_index = focus >= 0 && focus < int(items.size()) ? focus : 0;
    choice_result = -1;
    choice_active = true;
}

int PollChoice() {
    return choice_result;
}

void SetTextEntry(bool active, const std::string& prompt, const std::string& text) {
    std::scoped_lock lock{imgui_mutex};
    text_entry_active = active;
    text_entry_prompt = prompt;
    text_entry_text = text;
}

void Render(vk::CommandBuffer cmdbuf, vk::ImageView view, vk::Extent2D extent) {
    const auto now = std::chrono::steady_clock::now();
    const float ms = std::chrono::duration<float, std::milli>(now - last_present).count();
    last_present = now;
    if (!Visible()) {
        return;
    }
    std::scoped_lock lock{imgui_mutex};
    ImGuiIO& io = ImGui::GetIO();
    io.DisplaySize = ImVec2(float(extent.width), float(extent.height));
    io.DeltaTime = ms > 0.0f && ms < 1000.0f ? ms / 1000.0f : 1.0f / 60.0f;
    // UI scale follows the display height (1080p = 1).
    const float scale = std::max(float(extent.height) / 1080.0f, 0.75f);
    if (std::abs(scale - base_scale) > 0.01f) {
        ImGuiStyle& style = ImGui::GetStyle();
        style.ScaleAllSizes(scale / base_scale);
        style.FontScaleMain = scale;
        base_scale = scale;
    }

    UpdateSplashTexture();
    UpdateScreenshotTexture();
    UpdateChoiceTextures();
    UpdateArt();
    ImGui_ImplVulkan_NewFrame();
    ImGui::NewFrame();
    DrawWindows();
    ImGui::Render();

    const vk::RenderingAttachmentInfo attachment{
        .imageView = view,
        .imageLayout = vk::ImageLayout::eColorAttachmentOptimal,
        .loadOp = vk::AttachmentLoadOp::eLoad,
        .storeOp = vk::AttachmentStoreOp::eStore,
    };
    cmdbuf.beginRendering(vk::RenderingInfo{
        .renderArea = {{0, 0}, extent},
        .layerCount = 1,
        .colorAttachmentCount = 1,
        .pColorAttachments = &attachment,
    });
    {
        // Font atlas uploads submit to the graphics queue themselves.
        std::scoped_lock submit_lock{Vulkan::Scheduler::submit_mutex};
        ImGui_ImplVulkan_RenderDrawData(ImGui::GetDrawData(), cmdbuf);
    }
    cmdbuf.endRendering();
}

} // namespace DeceptionOverlay

// A message from the runtime to the player (src/runtime_pad.c: where the Display Settings are).
extern "C" void deception_gpu_notice(const char* text, int milliseconds) {
    if (text && text[0]) {
        DeceptionOverlay::ShowNotice(text, milliseconds);
    }
}

// Called by the runtime (src/runtime_services.c) when the game unlocks a trophy: its name as a
// notice in the corner.
extern "C" void deception_gpu_toast_trophy(int id, const char* title, const char* detail, const unsigned char* png,
                                            uint64_t png_size) {
    (void)png;
    (void)png_size;
    DeceptionOverlay::QueueTrophyCard(id, title ? title : "", detail ? detail : "");
}

// Called by the runtime for each trophy once the game registers them (src/runtime_services.c).
extern "C" void deception_gpu_set_trophy(int id, int grade, const char* title, const char* detail, int unlocked) {
    DeceptionOverlay::SetTrophy(id, grade, title ? title : "", detail ? detail : "", unlocked != 0);
}
