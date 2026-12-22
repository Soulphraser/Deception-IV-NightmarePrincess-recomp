// SPDX-License-Identifier: GPL-2.0-or-later
// deception-saves: converts Deception IV: The Nightmare Princess saves between the PS4, PS3,
// PS Vita and the PC port (saves/convert.cpp). One window, drawn like deception-setup and the
// in-game Display Settings page (the game's dialogs): a near-black panel in a gold frame, cream
// text, the ready action on an amber band. SDL3 and Dear ImGui, as the game uses; keyboard and
// gamepad work too (a Steam Deck in Game Mode).
#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "convert.h"
#include "gold_ui.h"

namespace fs = std::filesystem;

namespace {

using namespace gold;

// Layout in 96-dpi units, as the setup's: the window is kWidth x kHeight.
constexpr float kWidth = 640.0f, kHeight = 600.0f;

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

} // namespace

int main(int argc, char** argv) {
    SDL_SetHint(SDL_HINT_VIDEO_WAYLAND_PREFER_LIBDECOR, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) {
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, "Save Converter", SDL_GetError(), nullptr);
        return 1;
    }
    // Defaults: the PC port beside this exe (its save folder), console saves into "Converted saves".
    if (const char* base = SDL_GetBasePath()) st.release = base;
    st.port_saves = saves::Utf8(saves::PortSaveFolder(saves::Path(st.release)));
    st.console_out = saves::Utf8(saves::Path(st.release) / "Converted saves");
    DefaultOutput();
    if (argc > 1) ChooseSource(argv[1]); // a folder dropped on the exe

    // DECEPTION_SAVES_SCREENSHOT=<file.bmp>: the window after a few frames, then quit (checks).
    const int code = Run("Deception Save Converter", kWidth, kHeight, SDL_getenv("DECEPTION_SAVES_SCREENSHOT"),
        [](const SDL_Event& e) {
            if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) ChooseSource(e.drop.data); // a folder dropped on the window
        },
        [](SDL_Window* window) {
            {
                std::scoped_lock lock{dialog_mutex};
                if (dialog_target == 1) ChooseSource(dialog_choice);
                if (dialog_target == 2) st.output = dialog_choice;
                dialog_target = 0;
            }
            Page(window);
            return true;
        });
    SDL_Quit();
    return code;
}
