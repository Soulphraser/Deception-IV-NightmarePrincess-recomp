// SPDX-License-Identifier: GPL-2.0-or-later
#include "deception_backup.h"

#include <algorithm>
#include <cstdio>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <string>
#include <vector>

namespace DeceptionBackup {
namespace fs = std::filesystem;
namespace {

constexpr size_t kKept = 10;

// Every file under `root`, by its path inside it, with its size.
std::map<fs::path, std::uintmax_t> Files(const fs::path& root) {
    std::map<fs::path, std::uintmax_t> files;
    for (const auto& entry : fs::recursive_directory_iterator(root)) {
        if (entry.is_regular_file()) files[entry.path().lexically_relative(root)] = entry.file_size();
    }
    return files;
}

std::string Read(const fs::path& path) {
    std::ifstream in(path, std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
}

bool Same(const fs::path& a, const fs::path& b) {
    const auto files = Files(a);
    if (files != Files(b)) return false;
    return std::all_of(files.begin(), files.end(), [&](const auto& f) { return Read(a / f.first) == Read(b / f.first); });
}

// "2026-12-21 20-34-57": only folders with such names are this function's to compare and remove.
bool IsBackupName(const std::string& name) {
    static const std::string shape = "0000-00-00 00-00-00";
    if (name.size() != shape.size()) return false;
    for (size_t i = 0; i < name.size(); ++i) {
        if (shape[i] == '0' ? name[i] < '0' || name[i] > '9' : name[i] != shape[i]) return false;
    }
    return true;
}

} // namespace

void Run(const char* save_dir) {
    try {
        const fs::path base{reinterpret_cast<const char8_t*>(save_dir)};
        const fs::path saves = base / "savedata", backups = base / "backups";
        if (!fs::is_directory(saves) || Files(saves).empty()) return;
        std::vector<std::string> kept;
        if (fs::is_directory(backups)) {
            for (const auto& entry : fs::directory_iterator(backups)) {
                const std::u8string u = entry.path().filename().u8string();
                const std::string name(u.begin(), u.end());
                if (entry.is_directory() && IsBackupName(name)) kept.push_back(name);
            }
        }
        std::sort(kept.begin(), kept.end());
        if (!kept.empty() && Same(saves, backups / kept.back())) return;
        const std::time_t now = std::time(nullptr);
        std::tm local{};
#ifdef _WIN32
        localtime_s(&local, &now);
#else
        localtime_r(&now, &local);
#endif
        char name[32];
        std::strftime(name, sizeof(name), "%Y-%m-%d %H-%M-%S", &local);
        if (fs::exists(backups / name)) return;
        // Under another name until it is whole: a copy cut short is never taken for a backup.
        const fs::path partial = backups / "unfinished";
        fs::remove_all(partial);
        fs::create_directories(backups);
        fs::copy(saves, partial, fs::copy_options::recursive);
        fs::rename(partial, backups / name);
        kept.push_back(name);
        for (; kept.size() > kKept; kept.erase(kept.begin())) fs::remove_all(backups / kept.front());
        std::printf("Saves: backed up to backups/%s (%zu kept)\n", name, kept.size());
    } catch (const std::exception& e) {
        std::printf("Saves: no backup made (%s)\n", e.what()); // the game starts all the same
    }
}

} // namespace DeceptionBackup
