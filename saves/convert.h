// SPDX-License-Identifier: GPL-2.0-or-later
// Deception IV: The Nightmare Princess saves between the PS4, PS3 and PS Vita versions and the PC
// port. All three consoles write the same save files (same sizes, same little-endian layout);
// only the folder names and the metadata around them differ, so converting is renaming plus that
// metadata. Saves must be decrypted (Apollo Save Tool, RPCS3, VitaShell / savemgr).
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace saves {

enum Platform : int { PS4, PS3, Vita, PC, PlatformCount };
inline constexpr const char* PlatformNames[PlatformCount] = {"PS4", "PS3", "PS Vita", "PC port"};

/// What a save file holds: the settings (system data) or the game's progress (its autosave).
enum Kind : int { Settings, Progress, KindCount };
inline constexpr const char* KindNames[KindCount] = {"Settings", "Game progress"};

/// One save file found in a source folder.
struct Item {
    Kind kind;
    std::filesystem::path data;  ///< the save file itself
    std::filesystem::path sfo = {};   ///< PS3 PARAM.SFO, else empty
    std::filesystem::path param = {}; ///< PC port param.bin, else empty
    std::filesystem::path icon = {};  ///< ICON0.PNG / icon0.png, else empty
    std::string prefix = {};          ///< PS3 folder prefix (NPUB31752), else empty
};

struct Scan {
    std::vector<Item> items;        ///< at most one of each Kind
    std::vector<std::string> notes; ///< files found but not converted (replays, quest data)
};

std::filesystem::path Path(const std::string& utf8);
std::string Utf8(const std::filesystem::path& path);

/// The saves of `platform` in `folder` (searched a few levels deep; by their usual names, else by
/// their contents), or the one save file `folder` names.
Scan Find(Platform platform, const std::filesystem::path& source);

/// The platform whose saves `source` (a folder or one save file) holds, or -1.
int Detect(const std::filesystem::path& source);

/// The PC port's save folder from paths.ini in `release` (the folder of deception.exe), else empty.
std::filesystem::path PortSaveFolder(const std::filesystem::path& release);

/// Writes `items` as `target`'s saves into `out` (for the PC port: its save folder, backed up
/// first). Returns what was written, one line each; `error` set on failure.
std::vector<std::string> Write(Platform target, const std::filesystem::path& out, const std::vector<Item>& items,
                               std::string& error);

/// One sentence on how to bring `target`'s converted files onto that system.
const char* HowToUse(Platform target);

} // namespace saves
