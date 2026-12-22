// SPDX-License-Identifier: GPL-2.0-or-later
// setup/steam.cpp: the shortcut in Steam's shortcuts.vdf, the account and the pictures.
#include "../setup/steam.h"

#include <cassert>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

namespace {
std::string read(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(f), {}};
}
void write(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}
bool refused(const std::string& vdf) {
    try {
        setup::vdf_add(vdf, {"n", "e", "f", ""});
    } catch (const setup::Error&) {
        return true;
    }
    return false;
}
} // namespace

int main() {
    const setup::SteamShortcut a{"Game A", "/games/a/run", "/games/a", ""}, b{"Game B", "/games/b/run", "/games/b", "/i.png"};
    const std::string one = setup::vdf_add("", a), two = setup::vdf_add(one, b);
    assert(setup::vdf_has(one, a.exe) && !setup::vdf_has(one, b.exe));
    assert(setup::vdf_has(two, a.exe) && setup::vdf_has(two, b.exe));
    assert(!setup::vdf_has("", a.exe));
    // The first entry stays byte for byte, and the second takes the next index.
    assert(two.compare(0, one.size() - 2, one, 0, one.size() - 2) == 0);
    assert(two.find(std::string("\0" "1\0\2appid\0", 10)) == one.size() - 2);
    assert(two.substr(two.size() - 4) == "\b\b\b\b");
    // Anything unexpected is refused, not guessed at.
    assert(refused("junk") && refused(one.substr(0, one.size() - 1)) && refused(one + "x"));
    // The id: CRC-32 of the quoted exe and the name, with the top bit set.
    assert(setup::steam_app_id(a) & 0x80000000u);
    assert(setup::steam_app_id(a) != setup::steam_app_id(b));

    const std::string users = "\"users\"\n{\n\t\"76561197960265729\"\n\t{\n\t\t\"AccountName\"\t\"x\"\n\t\t\"MostRecent\"\t\"0\"\n\t}\n"
                              "\t\"76561197960265828\"\n\t{\n\t\t\"PersonaName\"\t\"a \\\"b\\\" }\"\n\t\t\"MostRecent\"\t\"1\"\n\t}\n}\n";
    assert(setup::recent_account(users) == "100");
    assert(setup::recent_account("").empty());

    setup::Picture art{192, 108, {}}, logo{64, 64, {}};
    for (int i = 0; i < 192 * 108 * 3; ++i) art.rgb.push_back(static_cast<unsigned char>(i * 7));
    logo.rgb.assign(64 * 64 * 3, 40);
    setup::Picture back;
    assert(setup::read_png(setup::write_png(art), back) && back.width == 192 && back.height == 108 && back.rgb == art.rgb);
    assert(!setup::read_png("not a png", back));
    const setup::Picture tall = setup::steam_portrait(art, logo), wide = setup::steam_wide(art, logo);
    assert(tall.width == 600 && tall.height == 900 && tall.rgb.size() == 600u * 900 * 3);
    assert(wide.width == 920 && wide.height == 430 && wide.rgb.size() == 920u * 430 * 3);
    assert(tall.rgb[(899 * 600 + 300) * 3] == 40 && wide.rgb[0] == 40);

    // The whole of it, in a made-up Steam folder.
    const fs::path root = fs::absolute("out/steam-test");
    fs::remove_all(root);
    const fs::path steam = root / "Steam", config = steam / "userdata" / "100" / "config", exe = root / "game" / "deception";
    write(steam / "config" / "loginusers.vdf", users);
    write(config / "shortcuts.vdf", one);
    write(root / "dump" / "sce_sys" / "pic1.png", setup::write_png(art));
    write(root / "dump" / "sce_sys" / "icon0.png", setup::write_png(logo));
#ifdef _WIN32
    _wputenv_s(L"DECEPTION_STEAM_DIR", steam.c_str());
#else
    setenv("DECEPTION_STEAM_DIR", steam.c_str(), 1);
#endif
    const setup::Log quiet = [](const std::wstring&) {};
    assert(setup::add_to_steam(exe, root / "dump", quiet) == setup::SteamResult::Added);
    const std::string after = read(config / "shortcuts.vdf");
    assert(setup::vdf_has(after, a.exe) && setup::vdf_has(after, setup::narrow(setup::text(exe))));
    assert(read(config / "shortcuts.vdf.before-deception") == one);
    assert(std::distance(fs::directory_iterator(config / "grid"), fs::directory_iterator()) == 3);
    assert(setup::add_to_steam(exe, root / "dump", quiet) == setup::SteamResult::AlreadyThere);
    assert(read(config / "shortcuts.vdf") == after);
    fs::remove_all(root);
    std::puts("steam: ok");
}
