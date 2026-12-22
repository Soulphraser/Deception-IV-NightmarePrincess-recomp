// SPDX-License-Identifier: GPL-2.0-or-later
#include "steam.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <shellapi.h>
#include <tlhelp32.h>
#else
#include <fcntl.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#include "miniz.h"

#include <algorithm>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <thread>

namespace fs = std::filesystem;

namespace setup {

namespace {

[[noreturn]] void fail(const std::wstring& message) {
    throw Error{message};
}

std::string read_file(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}

// Written beside `p` and then moved over it, so a full disk leaves the old file.
void write_file(const fs::path& p, const std::string& data) {
    fs::path part = p;
    part += L".part";
    {
        std::ofstream f(part, std::ios::binary | std::ios::trunc);
        f.write(data.data(), static_cast<std::streamsize>(data.size()));
        f.close();
        if (!f) {
            std::error_code ec;
            fs::remove(part, ec);
            fail(L"Cannot write " + text(part));
        }
    }
    std::error_code ec;
    fs::rename(part, p, ec);
    if (ec) {
        std::error_code ignored;
        fs::remove(part, ignored);
        fail(L"Cannot write " + text(p) + L": " + widen(ec.message()));
    }
}

// --- shortcuts.vdf: Valve's binary KeyValues --------------------------------------------------------

enum : unsigned char { VdfMap = 0, VdfString = 1, VdfInt = 2, VdfFloat = 3, VdfColor = 6, VdfUint64 = 7, VdfEnd = 8 };

[[noreturn]] void bad_vdf() {
    fail(L"Steam's list of non-Steam games (shortcuts.vdf) is not as expected, so it was left alone.\n\n"
         L"You can add the game in Steam yourself: Games > Add a Non-Steam Game to My Library.");
}

struct VdfReader {
    const std::string& data;
    size_t at = 0;
    unsigned char byte() {
        if (at >= data.size()) bad_vdf();
        return static_cast<unsigned char>(data[at++]);
    }
    std::string string() {
        const size_t end = data.find('\0', at);
        if (end == std::string::npos) bad_vdf();
        std::string s = data.substr(at, end - at);
        at = end + 1;
        return s;
    }
    void skip(size_t n) {
        if (n > data.size() - at) bad_vdf();
        at += n;
    }
    // A value of `type`, its name read already.
    void value(unsigned char type, int depth = 0) {
        switch (type) {
        case VdfMap:
            if (depth > 16) bad_vdf();
            for (unsigned char t; (t = byte()) != VdfEnd;) {
                string();
                value(t, depth + 1);
            }
            break;
        case VdfString: string(); break;
        case VdfInt:
        case VdfFloat:
        case VdfColor: skip(4); break;
        case VdfUint64: skip(8); break;
        default: bad_vdf();
        }
    }
};

std::string lower(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

std::string unquoted(const std::string& s) {
    return s.size() >= 2 && s.front() == '"' && s.back() == '"' ? s.substr(1, s.size() - 2) : s;
}

bool same_exe(const std::string& a, const std::string& b) {
#ifdef _WIN32
    std::string x = lower(unquoted(a)), y = lower(unquoted(b));
    std::replace(x.begin(), x.end(), '/', '\\');
    std::replace(y.begin(), y.end(), '/', '\\');
    return x == y;
#else
    return unquoted(a) == unquoted(b);
#endif
}

struct Shortcuts {
    size_t end = 0;  // where the list ends: a new entry goes here
    int next = 0;    // the index after the highest
    bool has = false; // one of them starts `exe`
};

Shortcuts scan(const std::string& vdf, const std::string& exe) {
    Shortcuts found;
    VdfReader r{vdf};
    if (r.byte() != VdfMap || lower(r.string()) != "shortcuts") bad_vdf();
    for (;;) {
        found.end = r.at;
        const unsigned char type = r.byte();
        if (type == VdfEnd) break;
        const std::string index = r.string();
        if (type != VdfMap || index.empty() || index.size() > 6 || index.find_first_not_of("0123456789") != std::string::npos) bad_vdf();
        found.next = std::max(found.next, std::atoi(index.c_str()) + 1);
        for (unsigned char t; (t = r.byte()) != VdfEnd;) {
            const std::string key = lower(r.string());
            if (t == VdfString) {
                const std::string value = r.string();
                if (key == "exe" && same_exe(value, exe)) found.has = true;
            } else {
                r.value(t);
            }
        }
    }
    if (r.byte() != VdfEnd || r.at != vdf.size()) bad_vdf();
    return found;
}

// --- Steam itself -----------------------------------------------------------------------------------

#ifndef _WIN32
fs::path home() {
    const char* h = std::getenv("HOME");
    return h && h[0] ? fs::path(h) : fs::path();
}

bool is_flatpak(const fs::path& steam) {
    return steam.native().find("/com.valvesoftware.Steam/") != std::string::npos;
}

// Runs Steam's launcher detached from this program; `argument` may be null.
bool run_steam(const fs::path& steam, const char* argument) {
    const pid_t child = fork();
    if (child < 0) return false;
    if (child == 0) {
        setsid();
        if (fork() != 0) _exit(0);
        if (const int null = open("/dev/null", O_RDWR); null >= 0) {
            dup2(null, 0);
            dup2(null, 1);
            dup2(null, 2);
        }
        if (is_flatpak(steam)) {
            execlp("flatpak", "flatpak", "run", "com.valvesoftware.Steam", argument, static_cast<char*>(nullptr));
        } else {
            execlp("steam", "steam", argument, static_cast<char*>(nullptr));
            const std::string script = (steam / "steam.sh").native();
            execl(script.c_str(), script.c_str(), argument, static_cast<char*>(nullptr));
        }
        _exit(1);
    }
    int status = 0;
    waitpid(child, &status, 0);
    return true;
}
#else
bool run_steam(const fs::path& steam, const char* argument) {
    const std::wstring exe = (steam / L"steam.exe").wstring(), args = argument ? widen(argument) : L"";
    return reinterpret_cast<INT_PTR>(ShellExecuteW(nullptr, L"open", exe.c_str(), args.empty() ? nullptr : args.c_str(),
                                                   steam.c_str(), SW_SHOWNORMAL)) > 32;
}
#endif

void close_steam(const fs::path& steam) {
    run_steam(steam, "-shutdown");
    for (int i = 0; i < 120; ++i) {
        std::this_thread::sleep_for(std::chrono::milliseconds(500));
        if (!steam_running()) {
            // Its last files are written as it goes.
            std::this_thread::sleep_for(std::chrono::seconds(1));
            return;
        }
    }
    fail(L"Steam did not close. Close it yourself (Steam > Exit), then press Add to Steam again.");
}

// userdata/<account>/config of the account that signed in last, else of the one used last.
fs::path account_config(const fs::path& steam) {
    std::error_code ec;
    if (const std::string id = recent_account(read_file(steam / "config" / "loginusers.vdf")); !id.empty()) {
        const fs::path folder = steam / "userdata" / id;
        if (fs::is_directory(folder, ec)) return folder / "config";
    }
    fs::path best;
    fs::file_time_type newest{};
    for (fs::directory_iterator it(steam / "userdata", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string name = narrow(text(it->path().filename()));
        if (name == "0" || name.empty() || name.find_first_not_of("0123456789") != std::string::npos) continue;
        std::error_code none;
        const auto when = fs::last_write_time(it->path() / "config" / "localconfig.vdf", none);
        if (!none && (best.empty() || when > newest)) {
            best = it->path() / "config";
            newest = when;
        }
    }
    if (best.empty()) fail(L"No Steam account has signed in on this PC yet. Sign in to Steam once, then try again.");
    return best;
}

// --- pictures ---------------------------------------------------------------------------------------

// `from`'s rectangle scaled to w x h, each pixel the average of what it covers (or blended between).
Picture scaled(const Picture& from, double x, double y, double rw, double rh, int w, int h) {
    Picture out{w, h, std::vector<unsigned char>(size_t(w) * h * 3)};
    const double sx = rw / w, sy = rh / h;
    const int n = std::max(2, int(std::ceil(std::max(sx, sy))) * 2);
    const auto at = [&](int px, int py, int c) {
        px = std::clamp(px, 0, from.width - 1);
        py = std::clamp(py, 0, from.height - 1);
        return double(from.rgb[(size_t(py) * from.width + px) * 3 + c]);
    };
    for (int oy = 0; oy < h; ++oy) {
        for (int ox = 0; ox < w; ++ox) {
            double sum[3] = {};
            for (int j = 0; j < n; ++j) {
                for (int i = 0; i < n; ++i) {
                    const double fx = x + (ox + (i + 0.5) / n) * sx - 0.5, fy = y + (oy + (j + 0.5) / n) * sy - 0.5;
                    const int ix = int(std::floor(fx)), iy = int(std::floor(fy));
                    const double tx = fx - ix, ty = fy - iy;
                    for (int c = 0; c < 3; ++c) {
                        sum[c] += (at(ix, iy, c) * (1 - tx) + at(ix + 1, iy, c) * tx) * (1 - ty) +
                                  (at(ix, iy + 1, c) * (1 - tx) + at(ix + 1, iy + 1, c) * tx) * ty;
                    }
                }
            }
            for (int c = 0; c < 3; ++c)
                out.rgb[(size_t(oy) * w + ox) * 3 + c] = static_cast<unsigned char>(std::clamp(sum[c] / (n * n) + 0.5, 0.0, 255.0));
        }
    }
    return out;
}

// Lays `top` over `base` at (left, up), faded in over its first `fade` pixels from its left or upper edge.
void lay(Picture& base, const Picture& top, int left, int up, int fade, bool from_left) {
    for (int y = 0; y < top.height; ++y) {
        for (int x = 0; x < top.width; ++x) {
            const int bx = left + x, by = up + y;
            if (bx < 0 || by < 0 || bx >= base.width || by >= base.height) continue;
            double a = std::min(1.0, ((from_left ? x : y) + 0.5) / fade);
            a = a * a * (3 - 2 * a);
            for (int c = 0; c < 3; ++c) {
                unsigned char& b = base.rgb[(size_t(by) * base.width + bx) * 3 + c];
                b = static_cast<unsigned char>(b * (1 - a) + top.rgb[(size_t(y) * top.width + x) * 3 + c] * a + 0.5);
            }
        }
    }
}

// The library's pictures, from the game's own; they are a nicety, so a problem only goes to the log.
void add_pictures(const fs::path& config, std::uint32_t id, const fs::path& game, const Log& log) {
    try {
        Picture art, logo;
        const std::string hero = read_file(game / "sce_sys" / "pic1.png");
        if (!read_png(hero, art) || !read_png(read_file(game / "sce_sys" / "icon0.png"), logo)) {
            log(L"no pictures for Steam: sce_sys has no pic1.png and icon0.png to make them from");
            return;
        }
        const fs::path grid = config / "grid";
        std::error_code ec;
        fs::create_directories(grid, ec);
        const std::string name = std::to_string(id);
        write_file(grid / (name + "p.png"), write_png(steam_portrait(art, logo)));
        write_file(grid / (name + ".png"), write_png(steam_wide(art, logo)));
        write_file(grid / (name + "_hero.png"), hero);
        log(L"wrote    the library pictures in " + text(grid));
    } catch (const Error& e) {
        log(L"no pictures for Steam: " + e.message);
    }
}

} // namespace

std::uint32_t steam_app_id(const SteamShortcut& s) {
    const std::string key = "\"" + s.exe + "\"" + s.name;
    return static_cast<std::uint32_t>(mz_crc32(MZ_CRC32_INIT, reinterpret_cast<const unsigned char*>(key.data()), key.size())) | 0x80000000u;
}

bool vdf_has(const std::string& vdf, const std::string& exe) {
    return !vdf.empty() && scan(vdf, exe).has;
}

std::string vdf_add(const std::string& vdf, const SteamShortcut& s) {
    const std::string start = vdf.empty() ? std::string("\0shortcuts\0\b\b", 13) : vdf;
    const Shortcuts list = scan(start, s.exe);
    std::string e;
    const auto text_value = [&](const char* key, const std::string& value) {
        e += char(VdfString);
        e.append(key).push_back('\0');
        e.append(value).push_back('\0');
    };
    const auto number = [&](const char* key, std::uint32_t value) {
        e += char(VdfInt);
        e.append(key).push_back('\0');
        for (int i = 0; i < 4; ++i) e += char(value >> (8 * i) & 0xff);
    };
    e += char(VdfMap);
    e.append(std::to_string(list.next)).push_back('\0');
    number("appid", steam_app_id(s));
    text_value("AppName", s.name);
    text_value("Exe", "\"" + s.exe + "\"");
    text_value("StartDir", "\"" + s.folder + "\"");
    text_value("icon", s.icon);
    text_value("ShortcutPath", "");
    text_value("LaunchOptions", "");
    number("IsHidden", 0);
    number("AllowDesktopConfig", 1);
    number("AllowOverlay", 1);
    number("OpenVR", 0);
    number("Devkit", 0);
    text_value("DevkitGameID", "");
    number("DevkitOverrideAppID", 0);
    number("LastPlayTime", 0);
    text_value("FlatpakAppID", "");
    e += char(VdfMap);
    e.append("tags").push_back('\0');
    e += char(VdfEnd);
    e += char(VdfEnd);
    std::string out = start;
    out.insert(list.end, e);
    return out;
}

std::string recent_account(const std::string& loginusers) {
    // "users" { "<64-bit id>" { "MostRecent" "1" ... } ... }: quoted words and braces.
    std::vector<std::string> path;
    std::string key;
    bool have_key = false;
    for (size_t i = 0; i < loginusers.size(); ++i) {
        const char c = loginusers[i];
        if (c == '{') {
            path.push_back(key);
            have_key = false;
        } else if (c == '}') {
            if (path.empty()) return {};
            path.pop_back();
            have_key = false;
        } else if (c == '"') {
            std::string word;
            for (++i; i < loginusers.size() && loginusers[i] != '"'; ++i) {
                if (loginusers[i] == '\\' && i + 1 < loginusers.size()) ++i;
                word += loginusers[i];
            }
            if (!have_key) {
                key = word;
                have_key = true;
                continue;
            }
            have_key = false;
            if (path.size() == 2 && lower(key) == "mostrecent" && word == "1") {
                constexpr unsigned long long base = 76561197960265728ull; // individual accounts, public universe
                const unsigned long long id = std::strtoull(path[1].c_str(), nullptr, 10);
                if (id > base) return std::to_string(id - base);
            }
        }
    }
    return {};
}

bool read_png(const std::string& data, Picture& out) {
    const auto* p = reinterpret_cast<const unsigned char*>(data.data());
    const auto be32 = [&](size_t at) { return std::uint32_t(p[at]) << 24 | p[at + 1] << 16 | p[at + 2] << 8 | p[at + 3]; };
    if (data.size() < 33 || std::memcmp(p, "\x89PNG\r\n\x1a\n", 8) || std::memcmp(p + 12, "IHDR", 4)) return false;
    const std::uint32_t w = be32(16), h = be32(20);
    if (!w || !h || w > 8192 || h > 8192 || p[24] != 8 || (p[25] != 2 && p[25] != 6) || p[28] != 0) return false;
    const size_t bpp = p[25] == 2 ? 3 : 4, stride = w * bpp;
    std::string packed;
    for (size_t at = 8; at + 12 <= data.size();) {
        const size_t length = be32(at);
        if (length > data.size() - at - 12) return false;
        if (!std::memcmp(p + at + 4, "IDAT", 4)) packed.append(data, at + 8, length);
        at += length + 12;
    }
    std::vector<unsigned char> raw((stride + 1) * h);
    mz_ulong size = static_cast<mz_ulong>(raw.size());
    if (mz_uncompress(raw.data(), &size, reinterpret_cast<const unsigned char*>(packed.data()), static_cast<mz_ulong>(packed.size())) != MZ_OK ||
        size != raw.size())
        return false;
    out = {int(w), int(h), std::vector<unsigned char>(size_t(w) * h * 3)};
    std::vector<unsigned char> before(stride), row(stride);
    for (std::uint32_t y = 0; y < h; ++y) {
        const unsigned char* line = raw.data() + y * (stride + 1);
        const unsigned char filter = line[0];
        for (size_t i = 0; i < stride; ++i) {
            const int a = i >= bpp ? row[i - bpp] : 0, b = before[i], c = i >= bpp ? before[i - bpp] : 0;
            int guess = 0;
            if (filter == 1) guess = a;
            else if (filter == 2) guess = b;
            else if (filter == 3) guess = (a + b) / 2;
            else if (filter == 4) {
                const int q = a + b - c, da = std::abs(q - a), db = std::abs(q - b), dc = std::abs(q - c);
                guess = da <= db && da <= dc ? a : db <= dc ? b : c;
            } else if (filter) return false;
            row[i] = static_cast<unsigned char>(line[1 + i] + guess);
        }
        for (std::uint32_t x = 0; x < w; ++x) std::memcpy(&out.rgb[(size_t(y) * w + x) * 3], &row[x * bpp], 3);
        before.swap(row);
    }
    return true;
}

std::string write_png(const Picture& p) {
    size_t size = 0;
    void* png = tdefl_write_image_to_png_file_in_memory(p.rgb.data(), p.width, p.height, 3, &size);
    if (!png) fail(L"Out of memory");
    std::string out(static_cast<const char*>(png), size);
    mz_free(png);
    return out;
}

// The heroines above, the game's logo below, one fading into the other.
Picture steam_portrait(const Picture& art, const Picture& logo) {
    // The art's left part, where both of them are: 0.13 to 0.61 of its width, in the shape of 600x620.
    const double w = art.width * 0.48, h = std::min(w * 620 / 600, double(art.height));
    Picture out = scaled(art, art.width * 0.13, 0, w, h, 600, 620);
    out.rgb.resize(size_t(600) * 900 * 3);
    out.height = 900;
    // The logo's picture without its empty top and bottom.
    lay(out, scaled(logo, 0, logo.height * 0.14, logo.width, logo.height * 0.7, 600, 420), 0, 480, 140, false);
    return out;
}

// The logo on the left, the heroines on the right.
Picture steam_wide(const Picture& art, const Picture& logo) {
    Picture out{920, 430, std::vector<unsigned char>(size_t(920) * 430 * 3)};
    const Picture left = scaled(logo, 0, 0, logo.width, logo.height, 430, 430);
    for (int y = 0; y < 430; ++y) std::memcpy(&out.rgb[size_t(y) * 920 * 3], &left.rgb[size_t(y) * 430 * 3], 430 * 3);
    const double w = art.width * 0.72, h = std::min(w * 430 / 560, double(art.height));
    lay(out, scaled(art, art.width * 0.10, 0, w, h, 560, 430), 360, 0, 90, true);
    return out;
}

fs::path steam_folder() {
    std::error_code ec;
#ifdef _WIN32
    if (const wchar_t* dir = _wgetenv(L"DECEPTION_STEAM_DIR"); dir && dir[0]) return dir;
    wchar_t path[MAX_PATH * 2];
    DWORD size = sizeof(path);
    if (RegGetValueW(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath", RRF_RT_REG_SZ, nullptr, path, &size) == ERROR_SUCCESS)
        if (fs::path p = fs::path(path).make_preferred(); fs::is_regular_file(p / L"steam.exe", ec)) return p;
    return {};
#else
    if (const char* dir = std::getenv("DECEPTION_STEAM_DIR"); dir && dir[0]) return dir;
    const fs::path h = home();
    if (h.empty()) return {};
    for (const char* place : {".steam/steam", ".local/share/Steam", ".var/app/com.valvesoftware.Steam/.local/share/Steam",
                              ".var/app/com.valvesoftware.Steam/data/Steam"})
        if (fs::is_directory(h / place / "userdata", ec)) return h / place;
    return {};
#endif
}

bool steam_running() {
#ifdef _WIN32
    if (const wchar_t* dir = _wgetenv(L"DECEPTION_STEAM_DIR"); dir && dir[0]) return false;
    HANDLE all = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (all == INVALID_HANDLE_VALUE) return false;
    PROCESSENTRY32W entry = {};
    entry.dwSize = sizeof(entry);
    bool found = false;
    for (BOOL more = Process32FirstW(all, &entry); more && !found; more = Process32NextW(all, &entry))
        found = !lstrcmpiW(entry.szExeFile, L"steam.exe");
    CloseHandle(all);
    return found;
#else
    if (const char* dir = std::getenv("DECEPTION_STEAM_DIR"); dir && dir[0]) return false;
    std::error_code ec;
    for (fs::directory_iterator it("/proc", ec), end; !ec && it != end; it.increment(ec)) {
        const std::string pid = it->path().filename().native();
        if (pid.find_first_not_of("0123456789") != std::string::npos) continue;
        std::string name;
        std::getline(std::ifstream(it->path() / "comm") >> std::ws, name);
        if (name == "steam") return true;
    }
    return false;
#endif
}

SteamResult add_to_steam(const fs::path& exe, const fs::path& game, const Log& log) {
    const fs::path steam = steam_folder();
    if (steam.empty()) fail(L"Steam was not found on this PC.");
    const fs::path config = account_config(steam), file = config / "shortcuts.vdf";
    SteamShortcut s;
    s.name = "Deception IV: The Nightmare Princess";
    s.exe = narrow(text(exe));
    s.folder = narrow(text(exe.parent_path()));
    std::error_code ec;
#ifdef _WIN32
    s.icon = s.exe;
#else
    if (const fs::path icon = exe.parent_path() / "deception.png"; fs::is_regular_file(icon, ec)) s.icon = icon.native();
#endif
    if (vdf_has(read_file(file), s.exe)) return SteamResult::AlreadyThere;
    const bool running = steam_running();
#ifndef _WIN32
    // Gaming Mode is Steam: closing it would end the session, this setup included.
    if (const char* desktop = std::getenv("XDG_CURRENT_DESKTOP"); running && desktop && std::strstr(desktop, "gamescope"))
        fail(L"Switch to Desktop Mode first, then press Add to Steam there.");
#endif
    if (running) {
        log(L"closing  Steam");
        close_steam(steam);
    }
    const auto start_again = [&] {
        if (running) run_steam(steam, nullptr);
    };
    try {
        const std::string old = read_file(file); // as Steam left it
        if (old.empty() && fs::is_regular_file(file, ec) && fs::file_size(file, ec) > 0) fail(L"Cannot read " + text(file));
        const std::string added = vdf_add(old, s);
        fs::create_directories(config, ec);
        if (!old.empty()) {
            fs::path keep = file;
            keep += L".before-deception";
            write_file(keep, old);
        }
        write_file(file, added);
        log(L"added    the game to " + text(file));
        add_pictures(config, steam_app_id(s), game, log);
    } catch (const Error&) {
        start_again();
        throw;
    }
    start_again();
    return SteamResult::Added;
}

} // namespace setup
