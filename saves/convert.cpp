// SPDX-License-Identifier: GPL-2.0-or-later
#include "convert.h"

#include <algorithm>
#include <cctype>
#include <cstdint>
#include <cstring>
#include <ctime>
#include <fstream>
#include <iterator>

namespace fs = std::filesystem;

namespace saves {

namespace {

// The game's save files (sceSaveData on PS4; its size table in eboot.bin): settings 50 KiB,
// progress 400 KiB. Replays (850 KiB) and quest data (5 KiB) are not converted yet.
constexpr size_t kSize[KindCount] = {51200, 409600};
// The PS4 and PC port folder names, the PS3 folder suffixes and the PS Vita file names.
constexpr const char* kPs4Dir[KindCount] = {"system0000", "game-auto"};
constexpr const char* kPs3Suffix[KindCount] = {"-SYSDATA-00", "-GAMEDATA-AUTO"};
constexpr const char* kVitaFile[KindCount] = {"app0000.dat", "app0001.dat"};
constexpr const char* kTitleId = "CUSA02859";
constexpr const char* kPs3Prefix = "NPUB31752"; // North America (PSN); another region's comes from its save
constexpr const char* kVitaId = "PCSE00743";
constexpr const char* kTitle = "DECEPTION IV: THE NIGHTMARE PRINCESS";

std::string Lower(std::string s) {
    for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
    return s;
}
std::string Upper(std::string s) {
    for (char& c : s) c = char(std::toupper(static_cast<unsigned char>(c)));
    return s;
}
bool EndsWith(const std::string& s, const std::string& end) {
    return s.size() >= end.size() && s.compare(s.size() - end.size(), end.size(), end) == 0;
}

std::vector<char> ReadFile(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>()};
}
bool WriteFile(const fs::path& p, const void* data, size_t size) {
    std::error_code ec;
    fs::create_directories(p.parent_path(), ec);
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out.write(static_cast<const char*>(data), std::streamsize(size));
    return bool(out);
}

// The file in `dir` named `name` whatever its case, else empty.
fs::path ChildNoCase(const fs::path& dir, const std::string& name) {
    std::error_code ec;
    for (const auto& e : fs::directory_iterator(dir, ec)) {
        if (Lower(Utf8(e.path().filename())) == Lower(name)) return e.path();
    }
    return {};
}

// Every folder under `root` (itself included), at most `depth` levels down.
std::vector<fs::path> Folders(const fs::path& root, int depth) {
    std::vector<fs::path> out{root};
    std::vector<int> level{0};
    std::error_code ec;
    for (size_t i = 0; i < out.size() && out.size() < 4000; ++i) {
        if (level[i] >= depth) continue;
        for (const auto& e : fs::directory_iterator(out[i], fs::directory_options::skip_permission_denied, ec)) {
            // Not the backups (the port's .sce_backup, this tool's savedata-backup-<time>).
            if (e.is_directory(ec) && !e.is_symlink(ec) && Lower(Utf8(e.path().filename())).find("backup") == std::string::npos) {
                out.push_back(e.path());
                level.push_back(level[i] + 1);
            }
        }
    }
    return out;
}

// A decrypted save of `kind`: its size, and the header the game writes (0 then 3.1 for progress,
// 0 for settings) with a payload length that fits. An encrypted file fails this.
bool LooksDecrypted(const std::vector<char>& d, Kind kind) {
    if (d.size() != kSize[kind]) return false;
    uint32_t header[3];
    std::memcpy(header, d.data(), sizeof(header));
    const bool start = header[0] == 0 && (header[1] == 0 || header[1] == 0x00010003u);
    return start && header[2] > 0 && header[2] < d.size();
}

// PARAM.SFO's text entries.
std::string SfoText(const fs::path& sfo, const char* key) {
    const std::vector<char> d = ReadFile(sfo);
    if (d.size() < 20 || std::memcmp(d.data(), "\0PSF", 4) != 0) return {};
    uint32_t keys, data, count;
    std::memcpy(&keys, &d[8], 4);
    std::memcpy(&data, &d[12], 4);
    std::memcpy(&count, &d[16], 4);
    for (uint32_t i = 0; i < count && 20 + i * 16 + 16 <= d.size(); ++i) {
        uint16_t key_rel, fmt;
        uint32_t len, max, data_rel;
        std::memcpy(&key_rel, &d[20 + i * 16], 2);
        std::memcpy(&fmt, &d[22 + i * 16], 2);
        std::memcpy(&len, &d[24 + i * 16], 4);
        std::memcpy(&max, &d[28 + i * 16], 4);
        std::memcpy(&data_rel, &d[32 + i * 16], 4);
        if (keys + key_rel >= d.size() || std::strcmp(&d[keys + key_rel], key) != 0) continue;
        if (fmt != 0x0204 || data + data_rel + len > d.size()) return {};
        return std::string(&d[data + data_rel], strnlen(&d[data + data_rel], len));
    }
    return {};
}

// The PC port's param.bin (libSceSaveData's SceSaveDataParam, src/runtime_savedata.c): title,
// subtitle, detail, user param, modification time.
std::vector<char> MakeParam(const std::string& title, const std::string& subtitle, const std::string& detail) {
    std::vector<char> p(1328, 0);
    std::memcpy(&p[0], title.data(), std::min<size_t>(title.size(), 127));
    std::memcpy(&p[128], subtitle.data(), std::min<size_t>(subtitle.size(), 127));
    std::memcpy(&p[256], detail.data(), std::min<size_t>(detail.size(), 1023));
    const int64_t now = int64_t(std::time(nullptr));
    std::memcpy(&p[1288], &now, 8);
    return p;
}

} // namespace

fs::path Path(const std::string& utf8) {
    return fs::path(std::u8string(utf8.begin(), utf8.end()));
}
std::string Utf8(const fs::path& path) {
    const std::u8string s = path.generic_u8string();
    return std::string(s.begin(), s.end());
}

Scan Find(Platform platform, const fs::path& source) {
    Scan scan;
    std::error_code ec;
    // A save file chosen (or dropped) by itself: recognised by its contents.
    if (fs::is_regular_file(source, ec)) {
        const std::vector<char> d = ReadFile(source);
        for (int k = 0; k < KindCount; ++k) {
            if (!LooksDecrypted(d, Kind(k))) continue;
            Item item{Kind(k), source};
            if (platform == PS3) {
                item.sfo = ChildNoCase(source.parent_path(), "PARAM.SFO");
                item.icon = ChildNoCase(source.parent_path(), "ICON0.PNG");
            }
            scan.items.push_back(item);
        }
        return scan;
    }
    const fs::path& folder = source;
    if (!fs::is_directory(folder, ec)) return scan;
    bool have[KindCount] = {};
    const auto add = [&](Item item) {
        if (!have[item.kind]) {
            have[item.kind] = true;
            scan.items.push_back(std::move(item));
        }
    };
    for (const fs::path& dir : Folders(folder, platform == PC ? 5 : 3)) {
        const std::string name = Utf8(dir.filename());
        switch (platform) {
        case PS4:
        case PC:
            for (int k = 0; k < KindCount; ++k) {
                const fs::path data = ChildNoCase(dir, std::string(kPs4Dir[k]) + ".dat");
                if (data.empty()) continue;
                Item item{Kind(k), data};
                if (platform == PC) { // <dir>/<dir>.dat with <dir>.sce_sys beside it
                    const fs::path meta = dir.parent_path() / (std::string(kPs4Dir[k]) + ".sce_sys");
                    if (fs::is_regular_file(meta / "param.bin", ec)) item.param = meta / "param.bin";
                    if (fs::is_regular_file(meta / "icon0.png", ec)) item.icon = meta / "icon0.png";
                }
                add(item);
            }
            break;
        case PS3: {
            const std::string upper = Upper(name);
            for (int k = 0; k < KindCount; ++k) {
                if (!EndsWith(upper, kPs3Suffix[k])) continue;
                const fs::path data = ChildNoCase(dir, "DATA.BIN");
                if (data.empty()) continue;
                Item item{Kind(k), data, ChildNoCase(dir, "PARAM.SFO"), {}, ChildNoCase(dir, "ICON0.PNG")};
                item.prefix = name.substr(0, name.size() - std::strlen(kPs3Suffix[k]));
                add(item);
            }
            if (upper.find("-REPLAYDATA-") != std::string::npos || upper.find("-QUESTDATA-") != std::string::npos)
                scan.notes.push_back(name + " (replay or quest data)");
            break;
        }
        case Vita:
            for (const auto& e : fs::directory_iterator(dir, ec)) {
                const std::string file = Lower(Utf8(e.path().filename()));
                if (file.size() != 11 || file.rfind("app", 0) != 0 || !EndsWith(file, ".dat")) continue;
                if (file == kVitaFile[Settings]) add(Item{Settings, e.path()});
                else if (file == kVitaFile[Progress]) add(Item{Progress, e.path()});
                else scan.notes.push_back(file + " (replay or quest data)");
            }
            break;
        default: break;
        }
    }
    // Renamed files and folders (a copy called "backup", "DATA (1).BIN", an Apollo export): any file
    // of a save's size whose contents are a decrypted save of that kind, for what is still missing.
    if (!have[Settings] || !have[Progress]) {
        for (const fs::path& dir : Folders(folder, 3)) {
            for (const auto& e : fs::directory_iterator(dir, ec)) {
                if (!e.is_regular_file(ec)) continue;
                const uintmax_t size = e.file_size(ec);
                for (int k = 0; k < KindCount; ++k) {
                    if (have[k] || size != kSize[k] || !LooksDecrypted(ReadFile(e.path()), Kind(k))) continue;
                    Item item{Kind(k), e.path()};
                    if (platform == PS3) {
                        item.sfo = ChildNoCase(dir, "PARAM.SFO");
                        item.icon = ChildNoCase(dir, "ICON0.PNG");
                    }
                    add(item);
                }
            }
        }
    }
    std::sort(scan.items.begin(), scan.items.end(), [](const Item& a, const Item& b) { return a.kind > b.kind; });
    std::sort(scan.notes.begin(), scan.notes.end());
    scan.notes.erase(std::unique(scan.notes.begin(), scan.notes.end()), scan.notes.end());
    return scan;
}

// Whether `folder` holds `platform`'s saves under their usual names (not only by contents).
bool Named(Platform platform, const fs::path& folder) {
    for (const Item& item : Find(platform, folder).items) {
        const std::string file = Lower(Utf8(item.data.filename()));
        const std::string dir = Upper(Utf8(item.data.parent_path().filename()));
        switch (platform) {
        case PS3: if (file == "data.bin" && (EndsWith(dir, kPs3Suffix[0]) || EndsWith(dir, kPs3Suffix[1]))) return true; break;
        case Vita: if (file == kVitaFile[0] || file == kVitaFile[1]) return true; break;
        default: if (file == std::string(kPs4Dir[0]) + ".dat" || file == std::string(kPs4Dir[1]) + ".dat") return true; break;
        }
    }
    return false;
}

int Detect(const fs::path& source) {
    std::error_code ec;
    const fs::path folder = fs::is_regular_file(source, ec) ? source.parent_path() : source;
    if (fs::is_directory(folder / "savedata", ec) || fs::is_regular_file(folder / "paths.ini", ec)) {
        if (!Find(PC, folder).items.empty()) return PC;
    }
    for (const Platform p : {PS3, Vita, PS4}) {
        if (Named(p, folder)) return p;
    }
    // Renamed files: the console from what lies around them (PARAM.SFO is the PS3's, sce_sys/param.sfo
    // or sdslot.dat the PS Vita's), else the PS4 (an Apollo export has only the files).
    if (Find(PS4, source).items.empty()) return -1;
    for (const fs::path& dir : Folders(folder, 3)) {
        if (!ChildNoCase(dir, "sdslot.dat").empty() || !ChildNoCase(dir / "sce_sys", "param.sfo").empty()) return Vita;
        if (!ChildNoCase(dir, "PARAM.SFO").empty() && ChildNoCase(dir, "sce_sys").empty()) return PS3;
    }
    return PS4;
}

fs::path PortSaveFolder(const fs::path& release) {
    std::ifstream ini(release / "paths.ini");
    for (std::string line; std::getline(ini, line);) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (Lower(line.substr(0, 5)) == "save=") return Path(line.substr(5));
    }
    std::error_code ec;
    return fs::is_directory(release / "save", ec) ? release / "save" : fs::path{};
}

std::vector<std::string> Write(Platform target, const fs::path& out, const std::vector<Item>& items, std::string& error) {
    std::vector<std::string> done;
    std::error_code ec;
    if (out.empty()) {
        error = "Choose where the converted saves go.";
        return done;
    }
    // Read and check everything first: nothing is written when a file is not a decrypted save.
    std::vector<std::vector<char>> data;
    for (const Item& item : items) {
        data.push_back(ReadFile(item.data));
        if (!LooksDecrypted(data.back(), item.kind)) {
            error = Utf8(item.data.filename()) + " is not a decrypted " + KindNames[item.kind] +
                    " save (it is encrypted, or from another game).";
            return {};
        }
    }
    fs::path pc_root;
    if (target == PC) {
        // <save>/savedata/<user>/CUSA02859, after a copy of savedata/ to savedata-backup-<time>.
        const fs::path savedata = out / "savedata";
        if (fs::is_directory(savedata, ec)) {
            char stamp[32];
            const std::time_t now = std::time(nullptr);
            std::strftime(stamp, sizeof(stamp), "%Y%m%d-%H%M%S", std::localtime(&now));
            const fs::path backup = out / (std::string("savedata-backup-") + stamp);
            fs::copy(savedata, backup, fs::copy_options::recursive, ec);
            if (ec) {
                error = "Could not back up " + Utf8(savedata) + ": " + ec.message();
                return {};
            }
            done.push_back("Backup of your PC saves: " + Utf8(backup.filename()));
        }
        std::string user = "1";
        for (const auto& e : fs::directory_iterator(savedata, ec)) {
            if (e.is_directory(ec)) {
                user = Utf8(e.path().filename());
                break;
            }
        }
        pc_root = savedata / Path(user) / kTitleId;
    }
    for (size_t i = 0; i < items.size(); ++i) {
        const Item& item = items[i];
        const Kind k = item.kind;
        const std::vector<char>& d = data[i];
        bool ok = true;
        fs::path written;
        switch (target) {
        case PC: {
            const fs::path dir = pc_root / kPs4Dir[k], meta = pc_root / (std::string(kPs4Dir[k]) + ".sce_sys");
            written = dir / (std::string(kPs4Dir[k]) + ".dat");
            ok = WriteFile(written, d.data(), d.size());
            std::vector<char> param = item.param.empty() ? std::vector<char>{} : ReadFile(item.param);
            if (param.size() != 1328) {
                const std::string detail = item.sfo.empty() ? "" : SfoText(item.sfo, "DETAIL");
                param = MakeParam(kTitle, k == Progress ? "GAME DATA" : "SYSTEM DATA",
                                  detail.empty() ? "Converted save" : detail);
            }
            ok = ok && WriteFile(meta / "param.bin", param.data(), param.size());
            if (!item.icon.empty()) fs::copy_file(item.icon, meta / "icon0.png", fs::copy_options::overwrite_existing, ec);
            // The port's own backup of this save would bring the old one back after a failed load.
            fs::remove_all(pc_root / (std::string(kPs4Dir[k]) + ".sce_backup"), ec);
            break;
        }
        case PS4:
            written = out / kTitleId / kPs4Dir[k] / (std::string(kPs4Dir[k]) + ".dat");
            ok = WriteFile(written, d.data(), d.size());
            break;
        case PS3: {
            const std::string prefix = item.prefix.empty() ? kPs3Prefix : item.prefix;
            const fs::path dir = out / (prefix + kPs3Suffix[k]);
            written = dir / "DATA.BIN";
            ok = WriteFile(written, d.data(), d.size());
            if (!item.sfo.empty()) fs::copy_file(item.sfo, dir / "PARAM.SFO", fs::copy_options::overwrite_existing, ec);
            if (!item.icon.empty()) fs::copy_file(item.icon, dir / "ICON0.PNG", fs::copy_options::overwrite_existing, ec);
            break;
        }
        case Vita:
            written = out / kVitaId / kVitaFile[k];
            ok = WriteFile(written, d.data(), d.size());
            break;
        default: break;
        }
        if (!ok) {
            error = "Could not write " + Utf8(written);
            return done;
        }
        done.push_back(std::string(KindNames[k]) + " -> " + Utf8(fs::relative(written, out, ec)));
    }
    return done;
}

const char* HowToUse(Platform target) {
    switch (target) {
    case PC: return "Written straight into the PC port's save folder (your old saves are backed up first). Start the game and choose CONTINUE.";
    case PS4: return "Import each .dat with Apollo Save Tool (decrypted import) onto your PS4 save of the game.";
    case PS3: return "RPCS3: copy the folders into its savedata folder. A PS3: import DATA.BIN with Apollo onto your save of the game.";
    case Vita: return "Restore app0000.dat / app0001.dat with savemgr or VitaShell onto your PS Vita save of the game.";
    default: return "";
    }
}

} // namespace saves
