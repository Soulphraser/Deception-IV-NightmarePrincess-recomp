// SPDX-License-Identifier: GPL-2.0-or-later
// deception-setup.exe: sets up the release folder it sits in (tools/package.py) from the player's
// Deception dump, so the game starts from deception.exe or a desktop shortcut.
//
// With no arguments it opens a window: the game (its package or a dump folder), its update, the DLC, the save
// folder, whether to skip the intro logos (settings.ini skip_intro) and to add a desktop shortcut,
// Install and Exit. Run it again to change a folder. After a newer release was unpacked over the folder it
// installs by itself with the choices made before, and starts the game.
// With arguments it installs from the command line:
//
//     deception-setup.exe --game <package or dump> [--update <folder>|--no-update] [--save <folder>] [--copy-saves]
//                           [--dlc <folder>|--no-dlc] [--skip-intro|--play-intro]
//                           [--shortcut <folder>|desktop] [--steam] [--progress]

#include "setup.h"
#include "steam.h"

#include <windows.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <gdiplus.h>
#include <shellapi.h>
#include <shobjidl.h>

#include <algorithm>
#include <memory>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

namespace {

constexpr wchar_t kTitle[] = L"Deception setup";

// --- command line -------------------------------------------------------------------------------

// Writes to the standard handles a parent gave us, or else to the console of the shell we were started from.
class Console {
public:
    Console() {
        out_ = GetStdHandle(STD_OUTPUT_HANDLE);
        err_ = GetStdHandle(STD_ERROR_HANDLE);
        if ((!out_ || !err_) && AttachConsole(ATTACH_PARENT_PROCESS)) {
            HANDLE con = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_WRITE, nullptr,
                                     OPEN_EXISTING, 0, nullptr);
            if (!out_)
                out_ = con;
            if (!err_)
                err_ = con;
        }
    }
    void out(const std::wstring& s) const { write(out_, s + L"\n"); }
    void err(const std::wstring& s) const { write(err_, s + L"\n"); }

private:
    static void write(HANDLE h, const std::wstring& s) {
        if (!h || h == INVALID_HANDLE_VALUE)
            return;
        DWORD mode, n;
        if (GetConsoleMode(h, &mode)) {
            WriteConsoleW(h, s.data(), static_cast<DWORD>(s.size()), &n, nullptr);
            return;
        }
        int len = WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), nullptr, 0, nullptr, nullptr);
        std::string u(len, '\0');
        WideCharToMultiByte(CP_UTF8, 0, s.data(), static_cast<int>(s.size()), u.data(), len, nullptr, nullptr);
        WriteFile(h, u.data(), static_cast<DWORD>(u.size()), &n, nullptr);
    }
    HANDLE out_ = nullptr;
    HANDLE err_ = nullptr;
};

constexpr wchar_t kUsage[] =
    L"usage: deception-setup.exe --game <package or dump> [--update <folder>|--no-update]\n"
    L"                             [--save <folder>] [--copy-saves]\n"
    L"                             [--dlc <folder>|--no-dlc] [--skip-intro|--play-intro]\n"
    L"                             [--shortcut <folder>|desktop] [--steam] [--progress]\n"
    L"  --game        the game's decrypted package (.pkg), or its dump folder (eboot.bin, sce_module,\n"
    L"                sce_sys, FILE_PS4); only ever read. A package is unpacked into dump here, with\n"
    L"                the update and DLC packages found next to it\n"
    L"  --update      its decrypted update (patch), a package or a folder (default: the one paths.ini\n"
    L"                names, else <game>-patch next to it, as shadPS4 keeps it); --no-update runs without\n"
    L"  --save        where your saves go (default: the one paths.ini names, else save\\ here)\n"
    L"  --copy-saves  when --save changes, copy the saves from the old save folder\n"
    L"  --dlc         one more folder of DLC to read: packages, or e.g. shadPS4's addcont (default: the one\n"
    L"                paths.ini names); --no-dlc reads only the save folder's addcont\n"
    L"  --skip-intro, --play-intro\n"
    L"                skip the start-up logos and notices, or show them again\n"
    L"                (settings.ini skip_intro; default: leave it as it is)\n"
    L"  --shortcut    also write the game's shortcut into this folder, or onto the Desktop\n"
    L"  --steam       also add the game to your Steam library (Steam is closed for it and started again)\n"
    L"  --progress    also print each step as \"progress <0 to 1> <step>\" (RecompLauncher)\n"
    L"Sets up the folder this exe is in. With no arguments, opens the setup window.";

int run_cli(const std::vector<std::wstring>& args) {
    Console con;
    std::wstring game, save, shortcut, dlc, update;
    bool copy_saves = false, no_dlc = false, no_update = false, progress = false, steam = false;
    std::optional<bool> skip_intro;
    for (size_t i = 0; i < args.size(); ++i) {
        const std::wstring& a = args[i];
        std::wstring* value = a == L"--game"       ? &game
                              : a == L"--save"     ? &save
                              : a == L"--shortcut" ? &shortcut
                              : a == L"--dlc"      ? &dlc
                              : a == L"--update"   ? &update
                                                   : nullptr;
        if (value && i + 1 < args.size()) {
            *value = args[++i];
        } else if (a == L"--copy-saves") {
            copy_saves = true;
        } else if (a == L"--steam") {
            steam = true;
        } else if (a == L"--progress") {
            progress = true;
        } else if (a == L"--skip-intro" || a == L"--play-intro") {
            skip_intro = a == L"--skip-intro";
        } else if (a == L"--no-dlc") {
            no_dlc = true;
        } else if (a == L"--no-update") {
            no_update = true;
        } else {
            con.err(a == L"--help" || a == L"-h" ? kUsage : std::wstring(kUsage) + L"\n\nunexpected: " + a);
            return 2;
        }
    }
    if (game.empty()) {
        con.err(std::wstring(kUsage) + L"\n\n--game is required");
        return 2;
    }
    try {
        setup::Options opt;
        opt.root = setup::exe_folder();
        opt.game = game;
        auto old = setup::remembered_paths(opt.root);
        opt.save = !save.empty() ? fs::path(save) : old ? old->save : setup::default_save();
        opt.dlc = no_dlc ? fs::path() : !dlc.empty() ? fs::path(dlc) : old && !old->dlc.empty() ? old->dlc : setup::packages_beside(opt.game).dlc;
        opt.update = no_update            ? fs::path()
                     : !update.empty()    ? fs::path(update)
                     : old && !old->update.empty() ? old->update
                                          : setup::update_beside(opt.game);
        if (copy_saves)
            opt.copy_saves_from = setup::saves_to_move(opt.root, opt.save);
        opt.skip_intro = skip_intro;
        if (progress)
            opt.progress = [&](double done, const std::wstring& what) { con.out(setup::progress_line(done, what)); };
        fs::path exe = setup::install(opt, [&](const std::wstring& line) { con.out(line); });
        if (!shortcut.empty()) {
            fs::path lnk = (shortcut == L"desktop" ? setup::desktop_folder() : fs::path(shortcut)) / setup::kShortcutName;
            setup::create_shortcut(exe, lnk);
            con.out(L"shortcut " + lnk.wstring());
        }
        if (steam && setup::add_to_steam(exe, setup::read_paths(opt.root)->game, [&](const std::wstring& line) { con.out(line); }) ==
                         setup::SteamResult::AlreadyThere)
            con.out(L"Steam has the game already");
        con.out(L"\nDone. Run " + exe.wstring());
        return 0;
    } catch (const setup::Error& e) {
        con.err(e.message);
        return 1;
    }
}

// --- window -------------------------------------------------------------------------------------
// Drawn like the game's dialogs and its Display Settings page (F10; gpu/shim/deception_overlay.cpp):
// a near-black panel in a gold frame with corner flourishes, the title in Cinzel, text in Josefin
// Slab (both embedded in setup.rc and loaded for this process only), and the action that is ready on
// an amber band. Install stays disabled until the game folder holds a Deception dump, the update and
// DLC folders (optional) are usable when named, and a save folder is named.

enum : int {
    kGameEdit = 101,
    kGameBrowse,
    kUpdateEdit,
    kUpdateBrowse,
    kDlcEdit,
    kDlcBrowse,
    kSaveEdit,
    kSaveBrowse,
    kGamePackage,
    kUpdatePackage,
    kPlay,
    kSkipIntro,
    kShortcut,
    kSteam,
};
// The fonts in setup.rc (RCDATA), the same as the game's Display Settings page.
enum : int { kTitleFont = 201, kTextFont = 202 };
enum : UINT {
    kMsgStep = WM_APP + 1, // wParam: per mille done; lParam: std::wstring* what
    kMsgSteam,            // wParam: 1 ok; lParam: std::wstring* what to say
    kMsgDone,             // wParam: 1 ok; lParam: std::wstring* exe path or error
};

namespace color {
// The game's dialogs, as the Display Settings page draws them (gpu/shim/deception_overlay.cpp
// PageInk, here in sRGB): a near-black panel in a gold frame, cream text, and the action that is
// ready on an amber band.
constexpr COLORREF Back = RGB(0x0b, 0x08, 0x06), Panel = RGB(0x07, 0x04, 0x03), Field = RGB(0x14, 0x0e, 0x0a);
constexpr COLORREF GoldHi = RGB(0xf0, 0xc0, 0x70), Gold = RGB(0xc0, 0x8a, 0x3c), GoldDim = RGB(0x6e, 0x4a, 0x1e);
constexpr COLORREF Hair = RGB(0x4a, 0x32, 0x16), BandMid = RGB(0x9a, 0x5a, 0x1c), BandEdge = RGB(0x2c, 0x16, 0x08);
constexpr COLORREF Text = RGB(0xf5, 0xec, 0xd8), Dim = RGB(0xbc, 0xaa, 0x8a), Off = RGB(0x5e, 0x52, 0x42);
constexpr COLORREF Title = RGB(0xf2, 0xd4, 0x9c), Help = RGB(0xe8, 0xda, 0xbd);
constexpr COLORREF Good = RGB(0xe6, 0xc8, 0x7e), Bad = RGB(0xe8, 0x6a, 0x48);
} // namespace color

// One row: its label, the field, PKG... (the game and its update) and Folder..., and what the check
// says about the choice.
struct Folder {
    const wchar_t* label;
    int y;
    bool package = false; // may be a package too
    HWND edit = nullptr, pick = nullptr, browse = nullptr;
    std::wstring note;
    bool ok = false;
};

struct Ui {
    HWND wnd = nullptr, play = nullptr, install = nullptr, steam = nullptr, exit = nullptr, skip_intro = nullptr, shortcut = nullptr;
    Folder game{L"GAME (PKG OR FOLDER)", 90, true}, update{L"UPDATE (OPTIONAL)", 166, true}, dlc{L"DLC (OPTIONAL)", 242},
        save{L"SAVE FOLDER", 318};
    std::vector<HWND> inputs; // disabled while installing (Play Game too, and until the folder is set up)
    HFONT font = nullptr, bold = nullptr, title = nullptr;
    HBRUSH field = nullptr;
    UINT dpi = 96;
    bool busy = false, skip = true, add_shortcut = true;
    bool by_itself = false; // a newer release over a known setup: install, then start the game
    std::wstring status;
    bool status_bad = false;
    int progress = -1; // per mille while installing
    fs::path root;
};
Ui ui;

// Layout in 96-dpi units; the client area is kWidth x kHeight.
constexpr int kWidth = 640, kHeight = 570;
constexpr int kRowLeft = 44, kRowRight = 596, kRowHeight = 66, kFieldLeft = 58, kBrowseLeft = 508, kBrowseWidth = 74;
constexpr int kPackageLeft = 442, kPackageWidth = 62;
constexpr int kPanelTop = 14, kPanelBottom = 448, kButtonsTop = 516;

int px(int v) {
    return MulDiv(v, static_cast<int>(ui.dpi), 96);
}
float pxf(float v) {
    return v * static_cast<float>(ui.dpi) / 96.0f;
}

RECT rect(int x, int y, int w, int h) {
    return {px(x), px(y), px(x + w), px(y + h)};
}

std::wstring text_of(HWND h) {
    std::wstring s(static_cast<size_t>(GetWindowTextLengthW(h)), L'\0');
    GetWindowTextW(h, s.data(), static_cast<int>(s.size()) + 1);
    size_t a = s.find_first_not_of(L" \t\""), b = s.find_last_not_of(L" \t\"");
    return a == std::wstring::npos ? L"" : s.substr(a, b - a + 1);
}

// --- drawing ---
// Flat fills and text with GDI; the gold lines, curls and the amber band with GDI+, antialiased.

void fill(HDC dc, RECT r, COLORREF c) {
    HBRUSH b = CreateSolidBrush(c);
    FillRect(dc, &r, b);
    DeleteObject(b);
}

void text(HDC dc, const std::wstring& s, RECT r, HFONT font, COLORREF c, UINT format) {
    HGDIOBJ old = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    SetTextColor(dc, c);
    DrawTextW(dc, s.c_str(), static_cast<int>(s.size()), &r, format | DT_NOPREFIX);
    SelectObject(dc, old);
}

Gdiplus::Color gp(COLORREF c, BYTE alpha = 255) {
    return Gdiplus::Color(alpha, GetRValue(c), GetGValue(c), GetBValue(c));
}

// A GDI+ canvas on `dc`, antialiased; destroyed before GDI draws on the DC again.
struct Canvas {
    Gdiplus::Graphics g;
    explicit Canvas(HDC dc) : g(dc) { g.SetSmoothingMode(Gdiplus::SmoothingModeAntiAlias); }
    void line(float x0, float y0, float x1, float y1, COLORREF c, float w) {
        Gdiplus::Pen pen(gp(c), w);
        g.DrawLine(&pen, x0, y0, x1, y1);
    }
    void rect(float x0, float y0, float x1, float y1, COLORREF c, float w) {
        Gdiplus::Pen pen(gp(c), w);
        g.DrawRectangle(&pen, x0, y0, x1 - x0, y1 - y0);
    }
    void diamond(float x, float y, float r, COLORREF c) {
        Gdiplus::SolidBrush brush(gp(c));
        Gdiplus::PointF pts[4] = {{x, y - r}, {x + r, y}, {x, y + r}, {x - r, y}};
        g.FillPolygon(&brush, pts, 4);
    }
    // A thin gold rule with a diamond at each end and one in the middle.
    void rule(float x0, float x1, float y) {
        line(x0, y, x1, y, color::Gold, pxf(1.2f));
        diamond(x0, y, pxf(3.0f), color::Gold);
        diamond(x1, y, pxf(3.0f), color::Gold);
        diamond((x0 + x1) * 0.5f, y, pxf(4.5f), color::GoldHi);
    }
    // A scrolled flourish in a frame's corner (cx, cy), curling inward along (sx, sy).
    void flourish(float cx, float cy, float sx, float sy) {
        const float k = pxf(15.0f), w = pxf(1.4f);
        auto at = [&](float x, float y) { return Gdiplus::PointF(cx + sx * x * k, cy + sy * y * k); };
        Gdiplus::Pen hi(gp(color::GoldHi), w), mid(gp(color::Gold), w);
        g.DrawBezier(&hi, at(0.35f, 0.35f), at(1.6f, 0.2f), at(2.6f, 1.4f), at(1.7f, 1.5f));
        g.DrawBezier(&hi, at(0.35f, 0.35f), at(0.2f, 1.6f), at(1.4f, 2.6f), at(1.5f, 1.7f));
        const float r = 0.24f * k;
        Gdiplus::PointF a = at(1.75f, 1.25f), b = at(1.25f, 1.75f);
        g.DrawEllipse(&mid, a.X - r, a.Y - r, 2 * r, 2 * r);
        g.DrawEllipse(&mid, b.X - r, b.Y - r, 2 * r, 2 * r);
        g.DrawBezier(&mid, at(0.6f, 0.3f), at(1.8f, 0.0f), at(2.6f, 0.0f), at(3.4f, 0.3f));
        g.DrawBezier(&mid, at(0.3f, 0.6f), at(0.0f, 1.8f), at(0.0f, 2.6f), at(0.3f, 3.4f));
        const Gdiplus::PointF c = at(0.55f, 0.55f);
        diamond(c.X, c.Y, 0.32f * k, color::GoldHi);
    }
    // The game's dialog frame: a bright gold line, a darker one just within it, a flourish in each corner.
    void frame(RECT r) {
        const float x0 = float(r.left), y0 = float(r.top), x1 = float(r.right), y1 = float(r.bottom), in = pxf(5.0f);
        rect(x0, y0, x1, y1, color::GoldHi, pxf(2.2f));
        rect(x0 + in, y0 + in, x1 - in, y1 - in, color::GoldDim, pxf(1.0f));
        flourish(x0, y0, 1, 1);
        flourish(x1, y0, -1, 1);
        flourish(x0, y1, 1, -1);
        flourish(x1, y1, -1, -1);
    }
    // The ornament at an end of the amber band: a gold lance pointing at it (dir 1 points right), a
    // crescent behind its tip and a diamond at its point.
    void ornament(float tx, float ty, float size, int dir) {
        const float d = float(dir), w = pxf(1.4f);
        line(tx - d * size * 1.6f, ty, tx - d * size * 0.35f, ty, color::GoldHi, w);
        const float cx = tx - d * size * 0.95f, r = size * 0.42f;
        Gdiplus::Pen pen(gp(color::GoldHi), w);
        g.DrawArc(&pen, cx - r, ty - r, 2 * r, 2 * r, dir > 0 ? 99.0f : -81.0f, 162.0f);
        diamond(cx, ty, size * 0.16f, color::GoldHi);
        diamond(tx - d * size * 0.25f, ty, size * 0.2f, color::GoldHi);
    }
    // The chosen answer's band: amber, brightest in the middle, between gold lines.
    void band(RECT r) {
        const float x0 = float(r.left), y0 = float(r.top), x1 = float(r.right), y1 = float(r.bottom), mid = (x0 + x1) * 0.5f;
        Gdiplus::LinearGradientBrush left(Gdiplus::PointF(x0 - 1, y0), Gdiplus::PointF(mid + 1, y0), gp(color::BandEdge),
                                          gp(color::BandMid));
        Gdiplus::LinearGradientBrush right(Gdiplus::PointF(mid - 1, y0), Gdiplus::PointF(x1 + 1, y0), gp(color::BandMid),
                                           gp(color::BandEdge));
        g.FillRectangle(&left, x0, y0, mid - x0, y1 - y0);
        g.FillRectangle(&right, mid, y0, x1 - mid, y1 - y0);
        line(x0, y0, x1, y0, color::Gold, pxf(1.2f));
        line(x0, y1, x1, y1, color::Gold, pxf(1.2f));
    }
};

// The box the edit sits in: a dark field in a dark gold line.
RECT field_box(const Folder& f) {
    return rect(kFieldLeft, f.y + 32, (f.package ? kPackageLeft : kBrowseLeft) - kFieldLeft - 8, 28);
}

void paint(HDC dc) {
    RECT client;
    GetClientRect(ui.wnd, &client);
    fill(dc, client, color::Back);
    RECT panel = rect(14, kPanelTop, kWidth - 28, kPanelBottom - kPanelTop);
    fill(dc, panel, color::Panel);
    for (const Folder* f : {&ui.game, &ui.update, &ui.dlc, &ui.save})
        fill(dc, field_box(*f), color::Field);
    {
        Canvas c(dc);
        c.frame(panel);
        c.rule(pxf(kWidth * 0.28f), pxf(kWidth * 0.72f), pxf(66));
        for (const Folder* f : {&ui.game, &ui.update, &ui.dlc, &ui.save}) {
            RECT row = rect(kRowLeft, f->y, kRowRight - kRowLeft, kRowHeight);
            c.rect(float(row.left), float(row.top), float(row.right), float(row.bottom), color::Hair, pxf(1.0f));
            RECT box = field_box(*f);
            c.rect(float(box.left), float(box.top), float(box.right), float(box.bottom), color::GoldDim, pxf(1.0f));
        }
        c.rule(pxf(40), pxf(kWidth - 40), pxf(kPanelBottom + 56));
        if (ui.progress >= 0) { // a gold bar while it installs
            const float x0 = pxf(80), x1 = pxf(kWidth - 80), y0 = pxf(kPanelBottom + 34), y1 = pxf(kPanelBottom + 44);
            Gdiplus::SolidBrush back(gp(color::Field)), bar(gp(color::BandMid));
            c.g.FillRectangle(&back, x0, y0, x1 - x0, y1 - y0);
            c.g.FillRectangle(&bar, x0, y0, (x1 - x0) * float(std::min(ui.progress, 1000)) / 1000.0f, y1 - y0);
            c.rect(x0, y0, x1, y1, color::GoldDim, pxf(1.0f));
        }
    }
    text(dc, L"DECEPTION SETUP", rect(0, 26, kWidth, 34), ui.title, color::Title, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    for (const Folder* f : {&ui.game, &ui.update, &ui.dlc, &ui.save}) {
        text(dc, f->label, rect(kFieldLeft, f->y + 6, 260, 24), ui.bold, color::Text, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        text(dc, f->note, rect(kFieldLeft + 260, f->y + 6, kRowRight - 16 - kFieldLeft - 260, 24), ui.font,
             f->ok ? color::Good : color::Bad, DT_RIGHT | DT_VCENTER | DT_SINGLELINE | DT_END_ELLIPSIS);
    }
    text(dc, ui.status, rect(28, kPanelBottom + 8, kWidth - 56, ui.progress >= 0 ? 24 : 42), ui.font, ui.status_bad ? color::Bad : color::Help,
         DT_CENTER | DT_WORDBREAK | DT_END_ELLIPSIS);
}

// Owner-drawn buttons, as the game's answers: the action that is ready on the amber band between two
// ornaments, the others in a dark gold outline, and dim text when disabled. Browse is a small
// outlined box; the intro and shortcut options gold check boxes.
void draw_button(const DRAWITEMSTRUCT& d) {
    HDC dc = d.hDC;
    RECT r = d.rcItem;
    const bool browse = d.CtlID == kGameBrowse || d.CtlID == kUpdateBrowse || d.CtlID == kDlcBrowse || d.CtlID == kSaveBrowse ||
                        d.CtlID == kGamePackage || d.CtlID == kUpdatePackage;
    const bool box_option = d.hwndItem == ui.skip_intro || d.hwndItem == ui.shortcut;
    fill(dc, r, box_option || browse ? color::Panel : color::Back);
    bool disabled = d.itemState & ODS_DISABLED, pressed = d.itemState & ODS_SELECTED, focus = d.itemState & ODS_FOCUS;
    wchar_t label[128] = {};
    GetWindowTextW(d.hwndItem, label, 128);
    if (box_option) {
        RECT box = {r.left + px(2), r.top + (r.bottom - r.top - px(18)) / 2, r.left + px(20), 0};
        box.bottom = box.top + px(18);
        fill(dc, box, color::Field);
        {
            Canvas c(dc);
            c.rect(float(box.left), float(box.top), float(box.right - 1), float(box.bottom - 1),
                   focus ? color::GoldHi : color::GoldDim, focus ? pxf(1.8f) : pxf(1.0f));
            if (d.hwndItem == ui.skip_intro ? ui.skip : ui.add_shortcut) {
                Gdiplus::Pen pen(gp(color::GoldHi), pxf(2.0f));
                Gdiplus::PointF check[3] = {{float(box.left) + pxf(4), float(box.top) + pxf(9)},
                                            {float(box.left) + pxf(8), float(box.top) + pxf(13)},
                                            {float(box.left) + pxf(14), float(box.top) + pxf(4)}};
                c.g.DrawLines(&pen, check, 3);
            }
        }
        RECT t = {box.right + px(10), r.top, r.right, r.bottom};
        text(dc, label, t, ui.font, disabled ? color::Off : color::Help, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
        return;
    }
    const bool primary = !browse && !disabled && d.hwndItem == (setup::ready(ui.root) && !IsWindowEnabled(ui.install) ? ui.play : ui.install);
    {
        Canvas c(dc);
        const float x0 = float(r.left), y0 = float(r.top), x1 = float(r.right - 1), y1 = float(r.bottom - 1);
        if (primary) {
            const float orn = (y1 - y0) * 0.5f;
            RECT band = {r.left + int(orn * 1.2f), r.top + px(2), r.right - int(orn * 1.2f), r.bottom - px(2)};
            c.band(band);
            c.ornament(float(band.left) + orn * 0.2f, (y0 + y1) * 0.5f, orn, 1);
            c.ornament(float(band.right) - orn * 0.2f, (y0 + y1) * 0.5f, orn, -1);
        } else {
            const float in = browse ? 0.0f : pxf(10.0f);
            c.rect(x0 + in, y0 + pxf(2), x1 - in, y1 - pxf(2), focus ? color::Gold : browse ? color::GoldDim : color::Hair,
                   focus ? pxf(1.6f) : pxf(1.0f));
        }
        if (focus && primary) c.rect(x0 + pxf(1), y0 + pxf(1), x1 - pxf(1), y1 - pxf(1), color::GoldDim, pxf(1.0f));
    }
    RECT t = r;
    if (pressed) OffsetRect(&t, px(1), px(1));
    text(dc, label, t, browse ? ui.font : ui.bold, disabled ? color::Off : primary || focus ? color::Text : color::Dim,
         DT_CENTER | DT_VCENTER | DT_SINGLELINE);
}

// --- state ---

void set_status(std::wstring s, bool bad = false) {
    ui.status = std::move(s);
    ui.status_bad = bad;
    RECT r = rect(0, kPanelBottom + 4, kWidth, 48);
    InvalidateRect(ui.wnd, &r, FALSE);
}

// Checks the four choices, shows the result in each row and enables Install when all are usable.
void validate() {
    bool usable = true;
    for (auto [row, check] : {std::pair(&ui.game, &setup::check_game), std::pair(&ui.update, &setup::check_update),
                              std::pair(&ui.dlc, &setup::check_dlc), std::pair(&ui.save, &setup::check_save)}) {
        const setup::Check c = check(text_of(row->edit));
        row->ok = c.ok;
        row->note = c.note;
        usable = usable && c.ok;
    }
    EnableWindow(ui.install, !ui.busy && usable);
    InvalidateRect(ui.wnd, nullptr, FALSE);
    InvalidateRect(ui.install, nullptr, FALSE);
    InvalidateRect(ui.play, nullptr, FALSE);
}

void set_busy(bool busy) {
    ui.busy = busy;
    for (HWND h : ui.inputs)
        EnableWindow(h, !busy);
    EnableWindow(ui.play, !busy && setup::ready(ui.root));
    EnableWindow(ui.steam, !busy && setup::ready(ui.root));
    InvalidateRect(ui.steam, nullptr, FALSE);
    validate();
}

// Starts the game as a double-click would (its own folder, no console), then closes the setup.
void play() {
    fs::path exe = ui.root / L"deception.exe";
    auto started = reinterpret_cast<INT_PTR>(
        ShellExecuteW(ui.wnd, L"open", exe.c_str(), nullptr, ui.root.c_str(), SW_SHOWNORMAL));
    if (started <= 32) {
        MessageBoxW(ui.wnd, (L"Cannot start " + exe.wstring()).c_str(), kTitle, MB_OK | MB_ICONERROR);
        return;
    }
    DestroyWindow(ui.wnd);
}

// The shell's picker for a folder, or for a package (`package`), starting where the field points when
// that exists.
void browse(HWND edit, const wchar_t* title, bool package = false) {
    IFileOpenDialog* dlg = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dlg))))
        return;
    DWORD opts = 0;
    dlg->GetOptions(&opts);
    dlg->SetTitle(title);
    dlg->SetOptions(opts | (package ? FOS_FILEMUSTEXIST : FOS_PICKFOLDERS) | FOS_FORCEFILESYSTEM);
    const COMDLG_FILTERSPEC types[] = {{L"PS4 packages (*.pkg)", L"*.pkg"}, {L"All files", L"*.*"}};
    if (package)
        dlg->SetFileTypes(2, types);
    std::wstring current = text_of(edit);
    if (!current.empty()) {
        std::error_code ec;
        fs::path start = setup::game_folder(current);
        IShellItem* item = nullptr;
        if (fs::is_directory(start, ec) &&
            SUCCEEDED(SHCreateItemFromParsingName(start.c_str(), nullptr, IID_PPV_ARGS(&item)))) {
            dlg->SetFolder(item);
            item->Release();
        }
    }
    IShellItem* result = nullptr;
    if (SUCCEEDED(dlg->Show(ui.wnd)) && SUCCEEDED(dlg->GetResult(&result))) {
        PWSTR path = nullptr;
        if (SUCCEEDED(result->GetDisplayName(SIGDN_FILESYSPATH, &path))) {
            SetWindowTextW(edit, path); // EN_CHANGE validates it
            CoTaskMemFree(path);
        }
        result->Release();
    }
    dlg->Release();
}

// The update and DLC packages next to the game's come with it, as does shadPS4's <game>-patch; a
// choice already made stays.
void take_companions() {
    const fs::path game = text_of(ui.game.edit);
    const setup::Beside beside = setup::packages_beside(game);
    if (text_of(ui.update.edit).empty())
        if (fs::path update = beside.update.empty() ? setup::update_beside(game) : beside.update; !update.empty())
            SetWindowTextW(ui.update.edit, update.c_str());
    if (text_of(ui.dlc.edit).empty() && !beside.dlc.empty())
        SetWindowTextW(ui.dlc.edit, beside.dlc.c_str());
}

// A file or folder dropped on the window goes to the row it fits.
void drop(const std::wstring& path) {
    if (ui.busy)
        return;
    if (setup::check_game(path).ok) {
        SetWindowTextW(ui.game.edit, path.c_str());
    } else if (setup::check_update(path).ok) {
        SetWindowTextW(ui.update.edit, path.c_str());
    } else if (setup::check_dlc(path).ok) {
        SetWindowTextW(ui.dlc.edit, path.c_str());
    } else {
        set_status(L"That is not a package or dump of the game.", true);
    }
}

// The desktop shortcut, when its box is ticked; false with a message when that failed.
bool add_shortcut(const std::wstring& exe) {
    if (!ui.add_shortcut)
        return false;
    try {
        setup::create_shortcut(exe, setup::shortcut_path());
        return true;
    } catch (const setup::Error& e) {
        MessageBoxW(ui.wnd, e.message.c_str(), kTitle, MB_OK | MB_ICONERROR);
        return false;
    }
}

void start_install() {
    if (ui.busy || !IsWindowEnabled(ui.install))
        return;
    std::wstring game = text_of(ui.game.edit), save = text_of(ui.save.edit), dlc = text_of(ui.dlc.edit);
    std::wstring update = text_of(ui.update.edit);
    setup::Options opt;
    opt.root = ui.root;
    opt.game = game;
    opt.save = save;
    opt.dlc = dlc;
    opt.update = update;
    opt.skip_intro = ui.skip;
    try {
        if (auto old = setup::saves_to_move(opt.root, opt.save)) {
            std::wstring ask = L"Copy your saves to the new save folder?\n\nFrom: " + old->wstring() + L"\nTo: " + save;
            int answer = MessageBoxW(ui.wnd, ask.c_str(), kTitle, MB_YESNOCANCEL | MB_ICONQUESTION);
            if (answer == IDCANCEL)
                return;
            if (answer == IDYES)
                opt.copy_saves_from = old;
        }
    } catch (const setup::Error& e) {
        MessageBoxW(ui.wnd, e.message.c_str(), kTitle, MB_OK | MB_ICONERROR);
        return;
    }
    set_status(L"Installing...");
    ui.progress = 0;
    set_busy(true);
    opt.progress = [wnd = ui.wnd](double done, const std::wstring& what) {
        PostMessageW(wnd, kMsgStep, static_cast<WPARAM>(done * 1000), reinterpret_cast<LPARAM>(new std::wstring(what)));
    };
    std::thread([opt, wnd = ui.wnd] {
        auto log = [](const std::wstring& line) { OutputDebugStringW((line + L"\n").c_str()); };
        try {
            fs::path exe = setup::install(opt, log);
            PostMessageW(wnd, kMsgDone, 1, reinterpret_cast<LPARAM>(new std::wstring(exe.wstring())));
        } catch (const setup::Error& e) {
            PostMessageW(wnd, kMsgDone, 0, reinterpret_cast<LPARAM>(new std::wstring(e.message)));
        }
    }).detach();
}

// The game into the Steam library. A running Steam has to close for it, which the player is asked about.
void add_steam() {
    if (ui.busy)
        return;
    if (setup::steam_folder().empty()) {
        MessageBoxW(ui.wnd, L"Steam was not found on this PC.", kTitle, MB_OK | MB_ICONINFORMATION);
        return;
    }
    if (setup::steam_running() &&
        MessageBoxW(ui.wnd,
                    L"Steam has to close for a moment to add the game. It starts again by itself.\n\n"
                    L"Finish any game or download in Steam first.\n\nClose Steam and add the game?",
                    kTitle, MB_YESNO | MB_ICONQUESTION) != IDYES)
        return;
    set_status(L"Adding the game to Steam...");
    set_busy(true);
    std::thread([root = ui.root, wnd = ui.wnd] {
        auto log = [](const std::wstring& line) { OutputDebugStringW((line + L"\n").c_str()); };
        try {
            const auto paths = setup::read_paths(root);
            const auto result = setup::add_to_steam(root / setup::kGameExe, paths ? paths->game : fs::path(), log);
            PostMessageW(wnd, kMsgSteam, 1, reinterpret_cast<LPARAM>(new std::wstring(
                result == setup::SteamResult::Added ? L"Added to Steam. The game is in your library, under Deception IV."
                                                    : L"The game is in your Steam library already.")));
        } catch (const setup::Error& e) {
            PostMessageW(wnd, kMsgSteam, 0, reinterpret_cast<LPARAM>(new std::wstring(e.message)));
        }
    }).detach();
}

void finish_install(bool ok, const std::wstring& value) {
    ui.progress = -1;
    if (ok) {
        // The packages are unpacked now: show where the game is used from.
        try {
            if (auto paths = setup::read_paths(ui.root)) {
                SetWindowTextW(ui.game.edit, paths->game.c_str());
                SetWindowTextW(ui.update.edit, paths->update.c_str());
                SetWindowTextW(ui.dlc.edit, paths->dlc.c_str());
            }
        } catch (const setup::Error&) {
        }
    }
    set_busy(false);
    const bool start_game = std::exchange(ui.by_itself, false);
    if (!ok) {
        set_status(L"Install failed. Check the folders and press Install again.", true);
        MessageBoxW(ui.wnd, value.c_str(), kTitle, MB_OK | MB_ICONERROR);
        return;
    }
    set_status(add_shortcut(value) ? L"Done, with a desktop shortcut. Press Play Game to start." : L"Done. Press Play Game to start.");
    if (start_game && setup::ready(ui.root)) {
        SetEnvironmentVariableA(setup::kStartedBySetup, "1");
        play();
        return;
    }
    SetFocus(ui.play); // Enter now starts the game
}

// --- controls ---

HWND add(const wchar_t* cls, const wchar_t* label, DWORD style, RECT r, int id) {
    HWND c = CreateWindowExW(0, cls, label, WS_CHILD | WS_VISIBLE | style, r.left, r.top, r.right - r.left,
                             r.bottom - r.top, ui.wnd, reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                             GetModuleHandleW(nullptr), nullptr);
    SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(ui.font), FALSE);
    return c;
}

void add_folder(Folder& f, int edit_id, int browse_id, int package_id = 0) {
    RECT box = field_box(f);
    // The edit inside its drawn box, its text centred on the box's height.
    int h = px(20);
    RECT r = {box.left + px(7), box.top + (box.bottom - box.top - h) / 2, box.right - px(7), 0};
    r.bottom = r.top + h;
    f.edit = add(WC_EDITW, L"", WS_TABSTOP | ES_AUTOHSCROLL, r, edit_id);
    if (f.package)
        f.pick = add(WC_BUTTONW, L"PKG...", WS_TABSTOP | BS_OWNERDRAW, rect(kPackageLeft, f.y + 31, kPackageWidth, 30), package_id);
    f.browse = add(WC_BUTTONW, L"Folder...", WS_TABSTOP | BS_OWNERDRAW, rect(kBrowseLeft, f.y + 31, kBrowseWidth, 30),
                   browse_id);
}

void create_controls() {
    // Tab order: the four folders top to bottom, the two boxes, then the buttons.
    add_folder(ui.game, kGameEdit, kGameBrowse, kGamePackage);
    add_folder(ui.update, kUpdateEdit, kUpdateBrowse, kUpdatePackage);
    add_folder(ui.dlc, kDlcEdit, kDlcBrowse);
    add_folder(ui.save, kSaveEdit, kSaveBrowse);
    ui.skip_intro = add(WC_BUTTONW, L"Skip the intro logos", WS_TABSTOP | BS_OWNERDRAW,
                        rect(kFieldLeft, 398, 240, 30), kSkipIntro);
    ui.shortcut = add(WC_BUTTONW, L"Add a desktop shortcut", WS_TABSTOP | BS_OWNERDRAW,
                      rect(kWidth / 2 + 14, 398, 240, 30), kShortcut);
    // Play Game, Install, Add to Steam and Exit, centred under the rule.
    constexpr int kButtonWidth = 136, kButtonGap = 10, kButtonsLeft = (kWidth - 4 * kButtonWidth - 3 * kButtonGap) / 2;
    ui.play = add(WC_BUTTONW, L"Play Game", WS_TABSTOP | BS_OWNERDRAW,
                  rect(kButtonsLeft, kButtonsTop, kButtonWidth, 36), kPlay);
    ui.install = add(WC_BUTTONW, L"Install", WS_TABSTOP | BS_OWNERDRAW,
                     rect(kButtonsLeft + kButtonWidth + kButtonGap, kButtonsTop, kButtonWidth, 36), IDOK);
    ui.steam = add(WC_BUTTONW, L"Add to Steam", WS_TABSTOP | BS_OWNERDRAW,
                   rect(kButtonsLeft + 2 * (kButtonWidth + kButtonGap), kButtonsTop, kButtonWidth, 36), kSteam);
    ui.exit = add(WC_BUTTONW, L"Exit", WS_TABSTOP | BS_OWNERDRAW,
                  rect(kButtonsLeft + 3 * (kButtonWidth + kButtonGap), kButtonsTop, kButtonWidth, 36), IDCANCEL);
    ui.inputs = {ui.game.edit, ui.game.pick, ui.game.browse, ui.update.edit, ui.update.pick, ui.update.browse, ui.dlc.edit, ui.dlc.browse, ui.save.edit, ui.save.browse,
                 ui.skip_intro, ui.shortcut, ui.exit};

    // Start from what the last install chose (paths.ini here, else the per-user copy), else an empty
    // game and DLC folder and save\ here.
    std::optional<setup::Paths> paths;
    try {
        paths = setup::remembered_paths(ui.root);
    } catch (const setup::Error&) {
    }
    fs::path save = paths ? paths->save : setup::default_save();
    if (paths) {
        SetWindowTextW(ui.game.edit, paths->game.c_str());
        SetWindowTextW(ui.update.edit, paths->update.c_str());
        SetWindowTextW(ui.dlc.edit, paths->dlc.c_str());
    }
    SetWindowTextW(ui.save.edit, save.c_str());
    // What settings.ini says now; Install writes the box's state, so unticking it brings the logos back.
    ui.skip = setup::skip_intro(ui.root, save);
    ui.add_shortcut = setup::shortcut_wanted(!paths);
    set_status(setup::ready(ui.root) ? L"The game is set up. Press Play Game, or change the folders and press Install."
               : paths              ? L"This version isn't set up yet. Press Install."
                                    : L"Choose the game's PKG or dump folder, then press Install. An update and DLC next to it are found for you.");
    set_busy(false);
    ui.by_itself = paths && !setup::ready(ui.root) && IsWindowEnabled(ui.install);
}

LRESULT CALLBACK wnd_proc(HWND wnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_COMMAND:
        if (HIWORD(wp) == EN_CHANGE) {
            // Checked once the typing rests (WM_TIMER).
            SetTimer(wnd, LOWORD(wp), 400, nullptr);
            EnableWindow(ui.install, FALSE);
            return 0;
        }
        switch (LOWORD(wp)) {
        case IDOK:
            start_install();
            return 0;
        case kPlay:
            play();
            return 0;
        case IDCANCEL:
            if (!ui.busy)
                DestroyWindow(wnd);
            return 0;
        case kSteam:
            add_steam();
            return 0;
        case kSkipIntro:
            ui.skip = !ui.skip;
            InvalidateRect(ui.skip_intro, nullptr, FALSE);
            return 0;
        case kShortcut:
            ui.add_shortcut = !ui.add_shortcut;
            InvalidateRect(ui.shortcut, nullptr, FALSE);
            return 0;
        case kGameBrowse:
            browse(ui.game.edit, L"Select the game folder (the one with eboot.bin, or with the PKG)");
            return 0;
        case kGamePackage:
            browse(ui.game.edit, L"Select the game's package", true);
            return 0;
        case kUpdatePackage:
            browse(ui.update.edit, L"Select the update's package", true);
            return 0;
        case kUpdateBrowse:
            browse(ui.update.edit, L"Select the game's update folder (the patch, with its own eboot.bin)");
            return 0;
        case kDlcBrowse:
            browse(ui.dlc.edit, L"Select your DLC folder (DLC packages, or e.g. shadPS4's addcont)");
            return 0;
        case kSaveBrowse:
            browse(ui.save.edit, L"Select the save folder");
            return 0;
        }
        break;
    case WM_CTLCOLOREDIT:
    case WM_CTLCOLORSTATIC: { // a disabled edit asks with WM_CTLCOLORSTATIC
        HDC dc = reinterpret_cast<HDC>(wp);
        SetTextColor(dc, IsWindowEnabled(reinterpret_cast<HWND>(lp)) ? color::Text : color::Dim);
        SetBkColor(dc, color::Field);
        return reinterpret_cast<LRESULT>(ui.field);
    }
    case WM_DRAWITEM:
        draw_button(*reinterpret_cast<const DRAWITEMSTRUCT*>(lp));
        return TRUE;
    case WM_ERASEBKGND:
        return 1; // WM_PAINT draws everything
    case WM_PAINT: {
        PAINTSTRUCT ps;
        HDC dc = BeginPaint(wnd, &ps);
        RECT client;
        GetClientRect(wnd, &client);
        HDC mem = CreateCompatibleDC(dc);
        HBITMAP bmp = CreateCompatibleBitmap(dc, client.right, client.bottom);
        HGDIOBJ old = SelectObject(mem, bmp);
        paint(mem);
        BitBlt(dc, 0, 0, client.right, client.bottom, mem, 0, 0, SRCCOPY);
        SelectObject(mem, old);
        DeleteObject(bmp);
        DeleteDC(mem);
        EndPaint(wnd, &ps);
        return 0;
    }
    case WM_TIMER:
        KillTimer(wnd, wp);
        validate();
        if (wp == kGameEdit && ui.game.ok && !ui.busy)
            take_companions();
        return 0;
    case kMsgStep: {
        std::unique_ptr<std::wstring> what(reinterpret_cast<std::wstring*>(lp));
        ui.progress = static_cast<int>(wp);
        set_status(*what + (ui.by_itself ? L"... The game starts when this is done." : L"..."));
        return 0;
    }
    case WM_DROPFILES: {
        HDROP dropped = reinterpret_cast<HDROP>(wp);
        for (UINT i = 0, n = DragQueryFileW(dropped, 0xFFFFFFFF, nullptr, 0); i < n; ++i) {
            std::wstring path(DragQueryFileW(dropped, i, nullptr, 0), L'\0');
            DragQueryFileW(dropped, i, path.data(), static_cast<UINT>(path.size()) + 1);
            drop(path);
        }
        DragFinish(dropped);
        return 0;
    }
    case kMsgDone: {
        std::unique_ptr<std::wstring> value(reinterpret_cast<std::wstring*>(lp));
        finish_install(wp == 1, *value);
        return 0;
    }
    case kMsgSteam: {
        std::unique_ptr<std::wstring> value(reinterpret_cast<std::wstring*>(lp));
        set_busy(false);
        set_status(wp == 1 ? *value : L"The game was not added to Steam.", wp != 1);
        if (wp != 1)
            MessageBoxW(wnd, value->c_str(), kTitle, MB_OK | MB_ICONERROR);
        return 0;
    }
    case WM_CLOSE:
        if (!ui.busy)
            DestroyWindow(wnd);
        return 0;
    case WM_DESTROY:
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(wnd, msg, wp, lp);
}

HFONT make_font(const LOGFONTW& base, const wchar_t* face, int height, int weight) {
    LOGFONTW lf = base;
    lf.lfHeight = -px(height);
    lf.lfWeight = weight;
    lf.lfQuality = CLEARTYPE_QUALITY;
    if (face)
        lstrcpynW(lf.lfFaceName, face, LF_FACESIZE);
    return CreateFontIndirectW(&lf);
}

// Makes a TTF in setup.rc (RCDATA `id`) usable by this process only; false when it is missing.
bool load_font(int id) {
    HRSRC res = FindResourceW(nullptr, MAKEINTRESOURCEW(id), MAKEINTRESOURCEW(10) /* RT_RCDATA */);
    HGLOBAL data = res ? LoadResource(nullptr, res) : nullptr;
    void* bytes = data ? LockResource(data) : nullptr;
    DWORD count = 0;
    return bytes && AddFontMemResourceEx(bytes, SizeofResource(nullptr, res), nullptr, &count) && count;
}

int run_window(HINSTANCE inst) {
    ui.root = setup::exe_folder();
    INITCOMMONCONTROLSEX icc = {sizeof(icc), ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);
    ui.dpi = GetDpiForSystem();
    NONCLIENTMETRICSW ncm = {};
    ncm.cbSize = sizeof(ncm);
    SystemParametersInfoForDpi(SPI_GETNONCLIENTMETRICS, sizeof(ncm), &ncm, 0, ui.dpi);
    // Cinzel Bold and Josefin Slab SemiBold, as the game's pages; the system's font if they are missing.
    const bool title_font = load_font(kTitleFont), text_font = load_font(kTextFont);
    const wchar_t* text_face = text_font ? L"Josefin Slab SemiBold" : nullptr;
    ui.font = make_font(ncm.lfMessageFont, text_face, 15, FW_NORMAL);
    ui.bold = make_font(ncm.lfMessageFont, text_face, 16, text_font ? FW_NORMAL : FW_SEMIBOLD);
    ui.title = make_font(ncm.lfMessageFont, title_font ? L"Cinzel" : nullptr, 28, FW_BOLD);
    Gdiplus::GdiplusStartupInput gdiplus_input;
    ULONG_PTR gdiplus = 0;
    Gdiplus::GdiplusStartup(&gdiplus, &gdiplus_input, nullptr);
    ui.field = CreateSolidBrush(color::Field);

    WNDCLASSEXW wc = {sizeof(wc)};
    wc.lpfnWndProc = wnd_proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(1));
    wc.lpszClassName = L"deception_setup";
    RegisterClassExW(&wc);

    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX | WS_CLIPCHILDREN;
    RECT r = {0, 0, px(kWidth), px(kHeight)};
    AdjustWindowRectExForDpi(&r, style, FALSE, 0, ui.dpi);
    ui.wnd = CreateWindowExW(0, wc.lpszClassName, kTitle, style, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left,
                             r.bottom - r.top, nullptr, nullptr, inst, nullptr);
    // A dark title bar in the window's background colour (Windows 11; older versions ignore it).
    BOOL dark = TRUE;
    DwmSetWindowAttribute(ui.wnd, 20 /* DWMWA_USE_IMMERSIVE_DARK_MODE */, &dark, sizeof(dark));
    COLORREF caption = color::Back;
    DwmSetWindowAttribute(ui.wnd, 35 /* DWMWA_CAPTION_COLOR */, &caption, sizeof(caption));
    create_controls();
    DragAcceptFiles(ui.wnd, TRUE);
    ShowWindow(ui.wnd, SW_SHOW);
    SetFocus(ui.game.edit);
    if (ui.by_itself)
        start_install();

    MSG msg;
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (IsDialogMessageW(ui.wnd, &msg)) // Tab between controls, Enter = Install, Esc = Exit
            continue;
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    DeleteObject(ui.font);
    DeleteObject(ui.bold);
    DeleteObject(ui.title);
    DeleteObject(ui.field);
    Gdiplus::GdiplusShutdown(gdiplus);
    return 0;
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    std::vector<std::wstring> args(argv + 1, argv + argc);
    LocalFree(argv);
    if (!args.empty())
        return run_cli(args);
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    int rc = run_window(inst);
    CoUninitialize();
    return rc;
}
