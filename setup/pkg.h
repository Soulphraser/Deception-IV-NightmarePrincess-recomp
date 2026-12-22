// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// PS4 packages (.pkg) for the setup: what one holds, and its files unpacked into a dump folder laid
// out as shadPS4 and this port expect (eboot.bin, sce_sys, ...). Only packages made from a dump
// ("fake" packages, the decrypted kind) open: their contents are locked with the all-zero passcode and
// their content ID, which is all this uses. A package as the store sends it stays closed; there are
// no console keys here.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <stdexcept>
#include <string>
#include <vector>

namespace pkg {

// Why a package cannot be used; ASCII or UTF-8 text for the user.
struct Error : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct Info {
    std::string content_id; // UP4108-CUSA02859_00-DECEPTIONNP00000
    std::string title_id;   // CUSA02859
    std::string label;      // the content ID's last part: DLC0000000000001 for an add-on
    std::string category;   // param.sfo CATEGORY: gd a game, gp its update, ac an add-on
    std::string version;    // param.sfo APP_VER (01.01), empty for an add-on
    bool open = false;      // its files can be unpacked (see above)
    bool game() const { return category == "gd"; }
    bool update() const { return category == "gp"; }
    bool addon() const { return category == "ac"; }
};

// True for a file that starts as a package does.
bool is_package(const std::filesystem::path& file);
// What `file` holds; nullopt when it is no package, or one that cannot be read.
std::optional<Info> info(const std::filesystem::path& file);

// Called with the bytes written so far and the total; return false to stop (extract then throws).
using Progress = std::function<bool(uint64_t done, uint64_t total)>;
// Writes the package's files under `folder` (created). Throws Error. `file` is only read.
void extract(const std::filesystem::path& file, const std::filesystem::path& folder, const Progress& progress);

} // namespace pkg
