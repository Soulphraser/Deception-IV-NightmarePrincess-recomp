// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// "Add to Steam": writes the game into the Steam library as a non-Steam game, as Steam's own "Add a
// Non-Steam Game" does (userdata/<account>/config/shortcuts.vdf), with pictures made from the player's
// own copy (sce_sys). Steam rewrites that file when it closes, so it must not be running meanwhile.

#include "setup.h"

#include <cstdint>
#include <string>

namespace setup {

// Steam's folder; empty when Steam is not installed. DECEPTION_STEAM_DIR names one instead (checks);
// Steam then counts as closed.
std::filesystem::path steam_folder();
bool steam_running();

enum class SteamResult { Added, AlreadyThere };

// Adds the game `exe` to the library of the account that signed in last. A running Steam is closed first
// and started again afterwards: ask the player before. `game` is the dump folder, for the pictures. The
// old shortcuts.vdf stays beside it as shortcuts.vdf.before-deception. Throws Error, with nothing changed.
SteamResult add_to_steam(const std::filesystem::path& exe, const std::filesystem::path& game, const Log& log);

// --- the parts of it (tests/test_steam.cpp) ---

struct SteamShortcut {
    std::string name, exe, folder, icon; // UTF-8, unquoted
};
// The id Steam names a shortcut's pictures by.
std::uint32_t steam_app_id(const SteamShortcut& s);
// True when `vdf` (shortcuts.vdf) has a shortcut to `exe`. Throws Error when it cannot be read.
bool vdf_has(const std::string& vdf, const std::string& exe);
// `vdf` (empty: a new file) with the shortcut added at its end, the rest unchanged. Throws Error.
std::string vdf_add(const std::string& vdf, const SteamShortcut& s);
// The account folder's name (the 32-bit id) of loginusers.vdf's most recent user; empty when it has none.
std::string recent_account(const std::string& loginusers);

struct Picture {
    int width = 0, height = 0;
    std::vector<unsigned char> rgb; // width * height * 3
};
// 8-bit RGB and RGBA PNGs without interlacing (what the game has); false for anything else.
bool read_png(const std::string& data, Picture& out);
std::string write_png(const Picture& p);
// The library's tall (600x900) and wide (920x430) pictures, of the game's key art and its logo.
Picture steam_portrait(const Picture& art, const Picture& logo);
Picture steam_wide(const Picture& art, const Picture& logo);

} // namespace setup
