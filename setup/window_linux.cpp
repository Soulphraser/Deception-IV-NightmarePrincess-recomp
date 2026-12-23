// SPDX-License-Identifier: GPL-2.0-or-later
// The setup's window on Linux, laid out as the one on Windows (main.cpp): the game (a package or a dump
// folder), its update, the DLC, the save folder, the intro option, then Play Game, Install and Exit.
// Files and folders can also be typed, pasted or dropped on the window.
#include "setup.h"
#include "steam.h"
#include "window_linux.h"

#include "gold_ui.h"

#include <algorithm>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#include <unistd.h>

namespace fs = std::filesystem;
using namespace gold;

namespace {

constexpr float kWidth = 640.0f, kHeight = 570.0f;
constexpr float kLeft = 44, kRight = 596, kField = 58, kPanelBottom = 448;

enum Row { Game, Update, Dlc, Save, RowCount };

struct State {
    fs::path root;
    std::string path[RowCount];
    setup::Check check[RowCount];
    bool skip_intro = true, shortcut = true, ready = false, busy = false, play = false, quit = false;
    std::string status;
    bool status_bad = false;
    bool by_itself = false; // a newer release over a known setup: install, then start the game
    float progress = -1; // 0 to 1 while installing
    int typed = -1;      // the row being typed in: checked once the typing rests
    Uint64 typed_at = 0;
    std::thread worker;
    // A question over the window: yes, no and maybe cancel; or a message with OK (no `answer`).
    struct Question {
        std::string text;
        bool cancel = false;
        std::function<void(bool)> answer;
    };
    std::optional<Question> question;
};
State st;

// What other threads (the install, the desktop's file picker) leave for the next frame.
std::mutex inbox_mutex;
std::vector<std::function<void()>> inbox;
void Post(std::function<void()> f) {
    std::scoped_lock lock{inbox_mutex};
    inbox.push_back(std::move(f));
}

void Say(std::string text, bool bad = false) {
    st.status = std::move(text);
    st.status_bad = bad;
}

void Validate() {
    st.check[Game] = setup::check_game(st.path[Game]);
    st.check[Update] = setup::check_update(st.path[Update]);
    st.check[Dlc] = setup::check_dlc(st.path[Dlc]);
    st.check[Save] = setup::check_save(st.path[Save]);
    st.ready = setup::ready(st.root);
}

void Choose(int row, const std::string& path) {
    st.path[row] = path;
    // The update and DLC packages next to the game's come with it, as does shadPS4's <game>-patch.
    if (row == Game) {
        const setup::Beside beside = setup::packages_beside(path);
        if (st.path[Update].empty()) st.path[Update] = beside.update.empty() ? setup::update_beside(path).string() : beside.update.string();
        if (st.path[Dlc].empty()) st.path[Dlc] = beside.dlc.string();
    }
    Validate();
}

// A file or folder dropped on the window goes to the row it fits.
void Drop(const std::string& path) {
    if (st.busy || st.question) return;
    if (setup::check_game(path).ok) return Choose(Game, path);
    if (setup::check_update(path).ok) return Choose(Update, path);
    if (setup::check_dlc(path).ok) return Choose(Dlc, path);
    Say("That is not a package or dump of the game.", true);
}

void SDLCALL OnPicked(void* userdata, const char* const* list, int) {
    const int row = int(reinterpret_cast<intptr_t>(userdata));
    if (!list) {
        Post([] { Say("Your desktop has no file picker here. Type or paste the path, or drop the file on this window.", true); });
    } else if (list[0]) {
        Post([row, path = std::string(list[0])] { Choose(row, path); });
    }
}

void Pick(SDL_Window* window, int row, bool package) {
    static const SDL_DialogFileFilter filter[] = {{"PS4 packages", "pkg;PKG"}, {"All files", "*"}};
    std::error_code ec;
    fs::path start = st.path[row];
    if (fs::is_regular_file(start, ec)) start = start.parent_path();
    const std::string from = fs::is_directory(start, ec) ? start.string() : std::string();
    void* data = reinterpret_cast<void*>(intptr_t(row));
    if (package)
        SDL_ShowOpenFileDialog(OnPicked, data, window, filter, 2, from.empty() ? nullptr : from.c_str(), false);
    else
        SDL_ShowOpenFolderDialog(OnPicked, data, window, from.empty() ? nullptr : from.c_str(), false);
}

void Installed(const fs::path& exe) {
    st.busy = false;
    st.progress = -1;
    // The packages are unpacked now: show where the game is used from.
    if (auto paths = setup::read_paths(st.root)) {
        st.path[Game] = paths->game.string();
        st.path[Update] = paths->update.string();
        st.path[Dlc] = paths->dlc.string();
    }
    Validate();
    Say("Done. Press Play Game to start.");
    if (st.shortcut) {
        try {
            setup::create_shortcut(exe, setup::shortcut_path());
            Say("Done, with a menu entry. Press Play Game to start.");
        } catch (const setup::Error& e) {
            Say(setup::narrow(e.message), true);
        }
    }
    if (std::exchange(st.by_itself, false) && st.ready) {
        setenv(setup::kStartedBySetup, "1", 1);
        st.play = st.quit = true;
    }
}

void Start(setup::Options opt) {
    st.busy = true;
    st.progress = 0;
    Say("Installing...");
    opt.progress = [](double done, const std::wstring& what) {
        Post([done, text = setup::narrow(what)] {
            st.progress = float(done);
            Say(text + (st.by_itself ? "... The game starts when this is done." : "..."));
        });
    };
    if (st.worker.joinable()) st.worker.join();
    st.worker = std::thread([opt] {
        std::string last;
        try {
            const fs::path exe = setup::install(opt, [&](const std::wstring& line) {
                last = setup::narrow(line);
                SDL_Log("%s", last.c_str());
            });
            Post([exe] { Installed(exe); });
        } catch (const setup::Error& e) {
            Post([text = setup::narrow(e.message)] {
                st.busy = st.by_itself = false;
                st.progress = -1;
                Validate();
                Say("Install failed. Check the choices above and press Install again.", true);
                st.question = State::Question{text, false, {}};
            });
        }
    });
}

// The game into the Steam library. A running Steam has to close for it, which the player is asked about.
void AddToSteam() {
    if (setup::steam_folder().empty()) {
        st.question = State::Question{"Steam was not found on this PC.", false, {}};
        return;
    }
    const auto add = [](bool yes) {
        if (!yes) return;
        st.busy = true;
        Say("Adding the game to Steam...");
        if (st.worker.joinable()) st.worker.join();
        st.worker = std::thread([root = st.root] {
            std::string said, wrong;
            try {
                const auto paths = setup::read_paths(root);
                const auto result = setup::add_to_steam(root / setup::kGameExe, paths ? paths->game : fs::path(),
                                                        [](const std::wstring& line) { SDL_Log("%s", setup::narrow(line).c_str()); });
                said = result == setup::SteamResult::Added ? "Added to Steam. The game is in your library, under Deception IV."
                                                           : "The game is in your Steam library already.";
            } catch (const setup::Error& e) {
                wrong = setup::narrow(e.message);
            }
            Post([said, wrong] {
                st.busy = false;
                Say(wrong.empty() ? said : "The game was not added to Steam.", !wrong.empty());
                if (!wrong.empty()) st.question = State::Question{wrong, false, {}};
            });
        });
    };
    if (!setup::steam_running()) return add(true);
    st.question = State::Question{"Steam has to close for a moment to add the game. It starts again by itself.\n\n"
                                  "Finish any game or download in Steam first.\n\nClose Steam and add the game?", false, add};
}

void Install() {
    setup::Options opt;
    opt.root = st.root;
    opt.game = st.path[Game];
    opt.update = st.path[Update];
    opt.dlc = st.path[Dlc];
    opt.save = st.path[Save];
    opt.skip_intro = st.skip_intro;
    std::optional<fs::path> old;
    try {
        old = setup::saves_to_move(opt.root, opt.save);
    } catch (const setup::Error&) {
    }
    if (!old) return Start(opt);
    st.question = State::Question{"Copy your saves to the new save folder?\n\nFrom: " + old->string() + "\nTo: " + st.path[Save], true,
                                  [opt, old](bool yes) mutable {
                                      if (yes) opt.copy_saves_from = old;
                                      Start(opt);
                                  }};
}

// The question, over the dimmed page.
void Ask() {
    ImGui::SetNextWindowPos(ImGui::GetMainViewport()->Pos);
    ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
    ImGui::Begin("##question", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings);
    if (ImGui::IsWindowAppearing()) ImGui::SetWindowFocus();
    ImDrawList* dl = ImGui::GetWindowDrawList();
    dl->AddRectFilled({0, 0}, {S(kWidth), S(kHeight)}, Ink::Rgb(0, 0, 0, 170));
    const float wrap = S(400);
    const ImVec2 size = Measure(text_font, kTextSize, st.question->text, wrap);
    const float height = size.y + S(120), top = std::floor((S(kHeight) - height) * 0.5f);
    const ImVec2 a{S(90), top}, b{S(kWidth - 90), top + height};
    dl->AddRectFilled(a, b, Ink::Panel);
    Frame(dl, a, b);
    Text(dl, text_font, kTextSize, {std::floor((S(kWidth) - size.x) * 0.5f), top + S(34)}, Ink::Help, st.question->text, wrap);
    const bool message = !st.question->answer;
    const int count = message ? 1 : st.question->cancel ? 3 : 2;
    const float w = S(130), y = b.y - S(56);
    float x = (S(kWidth) - w * float(count)) * 0.5f;
    int answer = -1;
    for (int i = 0; i < count; ++i, x += w)
        if (Button(i == 0 ? "##yes" : i == 1 ? "##no" : "##cancel", i == 0 ? message ? "OK" : "Yes" : i == 1 ? "No" : "Cancel", {x, y}, {w, S(34)}, i == 0, false)) answer = i;
    if (ImGui::IsKeyPressed(ImGuiKey_Escape) && answer < 0) answer = count - 1;
    ImGui::End();
    if (answer < 0) return;
    const auto question = *std::exchange(st.question, std::nullopt);
    if (answer < 2 && question.answer) question.answer(answer == 0);
}

bool Page(SDL_Window* window) {
    {
        std::vector<std::function<void()>> todo;
        {
            std::scoped_lock lock{inbox_mutex};
            todo.swap(inbox);
        }
        for (auto& f : todo) f();
    }
    if (st.typed >= 0 && SDL_GetTicks() - st.typed_at > 400) {
        const int row = std::exchange(st.typed, -1);
        Choose(row, st.path[row]);
    }
    ImGui::SetNextWindowPos({0, 0});
    ImGui::SetNextWindowSize(ImGui::GetMainViewport()->Size);
    ImGui::Begin("##setup", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoBackground | ImGuiWindowFlags_NoSavedSettings |
                     ImGuiWindowFlags_NoBringToFrontOnFocus | (st.question ? ImGuiWindowFlags_NoInputs : 0));
    ImDrawList* dl = ImGui::GetWindowDrawList();
    auto P = [](float x, float y) { return ImVec2(S(x), S(y)); };
    dl->AddRectFilled({0, 0}, P(kWidth, kHeight), Ink::Back);
    dl->AddRectFilled(P(14, 14), P(kWidth - 14, kPanelBottom), Ink::Panel);
    Frame(dl, P(14, 14), P(kWidth - 14, kPanelBottom));
    Centered(dl, title_font, kTitleSize, P(0, 26), P(kWidth, 60), Ink::Title, "DECEPTION SETUP");
    Rule(dl, S(kWidth * 0.28f), S(kWidth * 0.72f), S(66));

    static const char* const labels[RowCount] = {"GAME (PKG OR FOLDER)", "UPDATE (OPTIONAL)", "DLC (OPTIONAL)", "SAVE FOLDER"};
    ImGui::BeginDisabled(st.busy);
    for (int i = 0; i < RowCount; ++i) {
        ImGui::PushID(i);
        const float y = 90.0f + 76.0f * float(i);
        dl->AddRect(P(kLeft, y), P(kRight, y + 66), Ink::Hair, 0, 0, S(1.0f));
        Text(dl, text_font, kTextSize, P(kField, y + 7), Ink::Text, labels[i]);
        const std::string note = setup::narrow(st.check[i].note);
        Text(dl, text_font, kSmallSize, {S(kRight - 16) - Measure(text_font, kSmallSize, note).x, S(y + 8)},
             st.check[i].ok ? Ink::Good : Ink::Bad, note);
        // The game and its update are a package or a folder; the others are folders.
        const bool both = i == Game || i == Update;
        const float buttons = both ? 442.0f : 508.0f;
        if (PathField("##path", st.path[i], P(kField, y + 32), S(buttons - kField - 8))) st.typed = i, st.typed_at = SDL_GetTicks();
        if (both && Button("##pkg", "PKG...", P(442, y + 31), {S(62), S(30)}, false, true, !st.busy)) Pick(window, i, true);
        if (Button("##folder", "Folder...", P(508, y + 31), {S(74), S(30)}, false, true, !st.busy)) Pick(window, i, false);
        ImGui::PopID();
    }
    Check("##intro", "Skip the intro logos", st.skip_intro, P(kField, 400), !st.busy);
    Check("##shortcut", "Add an app menu entry", st.shortcut, P(kWidth * 0.5f + 14, 400), !st.busy);
    ImGui::EndDisabled();

    // What is going on, with a gold bar while it installs.
    const float wrap = S(kWidth - 72);
    std::string status = st.status;
    float size = kTextSize;
    if (Measure(text_font, size, status, wrap).y > S(46)) size = kSmallSize;
    const ImVec2 m = Measure(text_font, size, status, wrap);
    Text(dl, text_font, size, {std::floor((S(kWidth) - m.x) * 0.5f), S(kPanelBottom + (st.progress >= 0 ? 8 : 6))},
         st.status_bad ? Ink::Bad : Ink::Help, status, wrap);
    if (st.progress >= 0) {
        const ImVec2 a = P(80, kPanelBottom + 34), b = P(kWidth - 80, kPanelBottom + 44);
        dl->AddRectFilled(a, b, Ink::Field);
        dl->AddRectFilled(a, {a.x + (b.x - a.x) * std::clamp(st.progress, 0.0f, 1.0f), b.y}, Ink::BandMid);
        dl->AddRect(a, b, Ink::GoldDim, 0, 0, S(1.0f));
    }
    if (m.y <= S(46)) Rule(dl, S(40), S(kWidth - 40), S(kPanelBottom + 56));

    bool usable = !st.busy && st.typed < 0;
    for (const setup::Check& c : st.check) usable &= c.ok;
    const bool play_first = st.ready && !st.busy;
    if (Button("##play", "Play Game", P(33, 516), {S(136), S(36)}, play_first, false, play_first)) st.play = st.quit = true;
    if (Button("##install", "Install", P(179, 516), {S(136), S(36)}, !play_first, false, usable)) Install();
    if (Button("##steam", "Add to Steam", P(325, 516), {S(136), S(36)}, false, false, play_first)) AddToSteam();
    if (Button("##exit", "Exit", P(471, 516), {S(136), S(36)}, false, false, !st.busy)) st.quit = true;
    ImGui::End();
    if (st.question) Ask();
    return !st.quit;
}

} // namespace

bool run_window(const fs::path& root, int& code) {
    SDL_SetHint(SDL_HINT_VIDEO_WAYLAND_PREFER_LIBDECOR, "1");
    // SIGTERM and SIGINT end the setup as usual.
    SDL_SetHint(SDL_HINT_NO_SIGNAL_HANDLERS, "1");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_GAMEPAD)) return false;
    st.root = root;
    std::optional<setup::Paths> paths;
    try {
        paths = setup::remembered_paths(root);
    } catch (const setup::Error&) {
    }
    if (paths) {
        st.path[Game] = paths->game.string();
        st.path[Update] = paths->update.string();
        st.path[Dlc] = paths->dlc.string();
    }
    st.path[Save] = (paths ? paths->save : setup::default_save()).string();
    st.skip_intro = setup::skip_intro(root, st.path[Save]);
    st.shortcut = setup::shortcut_wanted(!paths);
    Validate();
    Say(st.ready ? "The game is set up. Press Play Game, or change the folders and press Install."
        : paths  ? "This version isn't set up yet. Press Install."
                 : "Choose the game's PKG or dump folder, then press Install. An update and DLC next to it are found for you.");
    st.by_itself = paths && !st.ready && std::all_of(std::begin(st.check), std::end(st.check), [](const setup::Check& c) { return c.ok; });
    if (st.by_itself) Install();
    // DECEPTION_SETUP_SCREENSHOT=<file.bmp>: the window after a few frames, then quit (checks).
    code = Run("Deception setup", kWidth, kHeight, SDL_getenv("DECEPTION_SETUP_SCREENSHOT"),
               [](const SDL_Event& e) {
                   if (e.type == SDL_EVENT_DROP_FILE && e.drop.data) Drop(e.drop.data);
               },
               Page);
    if (st.worker.joinable()) st.worker.join(); // closed while installing: let it finish
    SDL_Quit();
    if (!st.play) return true;
    // The game takes this process over, started in its folder as its menu entry would.
    const fs::path exe = root / setup::kGameExe;
    if (!chdir(root.c_str())) execl(exe.c_str(), exe.c_str(), static_cast<char*>(nullptr));
    code = 1;
    return true;
}
