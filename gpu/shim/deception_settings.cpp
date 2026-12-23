// SPDX-License-Identifier: GPL-2.0-or-later
#include "deception_settings.h"
#include "deception_graphics.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>
#include <utility>

double DeceptionWindowRefreshRate(); // deception_gpu.cpp: the window's display, 0 when unknown

namespace DeceptionSettings {

namespace {

const char* Path() {
    const char* env = std::getenv("DECEPTION_CONFIG");
    return env && env[0] ? env : "settings.ini";
}

// The file read: Path() when it exists, else DECEPTION_CONFIG_DEFAULT (the launcher's: the one the
// setup wrote next to the exe, while Path() is the save folder's). Writes always go to Path().
const char* ReadPath() {
    if (FILE* file = std::fopen(Path(), "r")) {
        std::fclose(file);
        return Path();
    }
    const char* fallback = std::getenv("DECEPTION_CONFIG_DEFAULT");
    return fallback && fallback[0] ? fallback : Path();
}

bool Truthy(std::string_view value) {
    std::string lower;
    for (const char c : value) lower += char(std::tolower(static_cast<unsigned char>(c)));
    return lower == "1" || lower == "true" || lower == "yes" || lower == "on";
}

void Set(Values& v, const std::string& key, const std::string& value) {
    const int i = std::atoi(value.c_str());
    if (key == "display_mode") {
        v.display_mode = DeceptionGraphics::ParseDisplayMode(value);
    } else if (key == "vsync") {
        v.vsync = Truthy(value);
    } else if (key == "tearing") {
        v.tearing = Truthy(value);
    } else if (key == "monitor") {
        v.monitor = DeceptionGraphics::ParseMonitor(value);
    } else if (key == "output_resolution" || key == "window") { // window: its name before Deception
        const auto [w, h] = DeceptionGraphics::ParseWindowSize(value);
        v.window_width = w;
        v.window_height = h;
    } else if (key == "aspect_ratio") {
        // An older settings.ini's key: the game is 16:9 only, so the window is too; the line is
        // dropped on the next save.
    } else if (key == "skip_intro") {
        v.skip_intro = Truthy(value);
    } else if (key == "log_detail") {
        v.log_detail = Truthy(value);
    } else if (key == "sharpening") {
        v.sharpening = Truthy(value);
    } else if (key == "sharpness") {
        v.sharpness = std::clamp(i, 10, 100);
    } else if (key == "brightness") {
        v.brightness = std::clamp(i, 50, 150);
    } else if (key == "contrast") {
        v.contrast = std::clamp(i, 50, 150);
    } else if (key == "saturation") {
        v.saturation = std::clamp(i, 0, 200);
    } else if (key == "volume") {
        v.volume = std::clamp(i, 0, 100);
    } else if (key == "mute_unfocused") {
        v.mute_unfocused = Truthy(value);
    } else if (key == "stick_deadzone") {
        v.stick_deadzone = std::clamp(i, 0, 40);
    } else if (key == "vibration") {
        v.vibration = std::clamp(i, 0, 100);
    } else if (key == "button_icons") {
        v.button_icons = IconsAuto;
        for (int b = 0; b < ButtonIconsCount; ++b) {
            if (value == ButtonIconKeys[b]) v.button_icons = b;
        }
    } else if (key == "save_backups") {
        v.save_backups = Truthy(value);
    } else if (key == "upscaling") {
        v.upscaling = UpscaleBilinear;
        for (int u = 0; u < UpscalingCount; ++u) {
            if (value == UpscalingKeys[u]) v.upscaling = u;
        }
        if (value == "fsr" || value == "easu") v.upscaling = UpscaleFsr1;
    } else if (key == "internal_resolution") {
        // 1080, 1440 or 2160, with or without a p; 4k too.
        v.internal_resolution = 1080;
        const int lines = value == "4k" || value == "4K" ? 2160 : std::atoi(std::string(value).c_str());
        for (const int known : InternalResolutions) {
            if (lines == known) v.internal_resolution = known;
        }
    } else if (key == "anti_aliasing") {
        v.anti_aliasing = AntiAliasingOff;
        for (int a = 0; a < AntiAliasingCount; ++a) {
            if (value == AntiAliasingKeys[a]) v.anti_aliasing = a;
        }
    } else if (key == "anisotropic_filtering") {
        // The nearest listed level at or below the value; "off" and anything below 2 is the game's.
        int level = 0;
        for (const int l : AnisotropyLevels) {
            if (i >= l) level = l;
        }
        v.anisotropy = level;
    } else if (key == "shadow_quality") {
        v.shadow_quality = value == "2" || value == "high" ? 2 : 1;
    } else if (key == "recorder") {
        v.recorder = Truthy(value);
    } else if (key == "update_check") {
        v.update_check = Truthy(value);
    } else if (key == "game_fps") {
        v.startup_game_fps = i == 60 ? 60 : 30;
        v.game_fps = v.startup_game_fps;
    } else if (key == "trophy_sound") {
        v.trophy_sound = Truthy(value);
    } else if (key == "fps_counter") {
        v.fps_counter = Truthy(value);
    } else if (key == "hdr") {
        v.startup_hdr = v.hdr = Truthy(value);
    } else if (key == "frame_rate") {
        // An older settings.ini's key: the game runs at its native 30 FPS (its logic steps once
        // per flip), so the line is dropped on the next save.
    } else if (key == "audio_channels") {
        v.audio_channels = ParseAudioChannels(value);
    } else if (key == "render_resolution") {
        // An older settings.ini's key: the game renders 1080p only (its engine sizes every target
        // at 1920x1080), so the line is dropped on the next save.
    } else {
        std::printf("Settings: unknown key %s\n", key.c_str());
    }
}

std::vector<std::pair<std::string, std::string>> DisplayKeys() {
    const auto& v = Get();
    const int monitor = v.monitor;
    return {
        {"display_mode", std::string(DeceptionGraphics::DisplayModeKeys[std::clamp(v.display_mode.load(), 0, 2)])},
        {"monitor", monitor < 0 ? std::string() : std::to_string(monitor)},
        {"output_resolution", std::to_string(v.window_width.load()) + "x" + std::to_string(v.window_height.load())},
        {"vsync", v.vsync ? "1" : "0"},
        {"tearing", v.tearing ? "1" : "0"},
        {"sharpening", v.sharpening ? "1" : "0"},
        {"sharpness", std::to_string(v.sharpness.load())},
        {"brightness", std::to_string(v.brightness.load())},
        {"contrast", std::to_string(v.contrast.load())},
        {"saturation", std::to_string(v.saturation.load())},
        {"audio_channels", std::string(AudioChannelKeys[std::clamp(v.audio_channels.load(), 0, AudioChannelsCount - 1)])},
        {"volume", std::to_string(v.volume.load())},
        {"mute_unfocused", v.mute_unfocused ? "1" : "0"},
        {"stick_deadzone", std::to_string(v.stick_deadzone.load())},
        {"vibration", std::to_string(v.vibration.load())},
        {"button_icons", std::string(ButtonIconKeys[std::clamp(v.button_icons.load(), 0, ButtonIconsCount - 1)])},
        {"save_backups", v.save_backups ? "1" : "0"},
        {"upscaling", std::string(UpscalingKeys[std::clamp(v.upscaling.load(), 0, UpscalingCount - 1)])},
        {"internal_resolution", std::to_string(v.internal_resolution.load())},
        {"anti_aliasing", std::string(AntiAliasingKeys[std::clamp(v.anti_aliasing.load(), 0, AntiAliasingCount - 1)])},
        {"anisotropic_filtering", std::to_string(v.anisotropy.load())},
        {"fps_counter", v.fps_counter ? "1" : "0"},
        {"shadow_quality", std::to_string(v.shadow_quality.load())},
        {"game_fps", std::to_string(v.game_fps.load())},
        {"trophy_sound", v.trophy_sound ? "1" : "0"},
        {"update_check", v.update_check ? "1" : "0"},
        {"recorder", v.recorder ? "1" : "0"},
        {"hdr", v.hdr ? "1" : "0"},
    };
}

std::mutex save_mutex;
// The display keys as Path() holds them: loaded at start, updated by each save.
std::vector<std::pair<std::string, std::string>> saved_keys;

bool Exists(const char* path) {
    FILE* file = std::fopen(path, "r");
    if (file) std::fclose(file);
    return file != nullptr;
}

// save_mutex held. Writes the display keys into Path() in place, from ReadPath()'s lines.
void WriteDisplay() {
    auto keys = DisplayKeys();
    saved_keys = keys;
    std::vector<std::string> lines;
    if (FILE* file = std::fopen(ReadPath(), "r")) {
        char line[1024];
        while (std::fgets(line, sizeof(line), file)) {
            std::string text{line};
            text.erase(text.find_last_not_of("\r\n") + 1);
            lines.push_back(text);
        }
        std::fclose(file);
    }
    for (std::string& line : lines) {
        const auto eq = line.find('=');
        if (line.empty() || line[0] == '#' || eq == std::string::npos) continue;
        // An old window= line becomes output_resolution= (the same setting, renamed).
        const std::string name = line.substr(0, eq) == "window" ? "output_resolution" : line.substr(0, eq);
        const auto key = std::find_if(keys.begin(), keys.end(), [&](const auto& k) { return name == k.first; });
        if (key == keys.end()) continue;
        line = key->first + "=" + key->second;
        keys.erase(key);
    }
    for (const auto& [key, value] : keys) lines.push_back(key + "=" + value);
    FILE* file = std::fopen(Path(), "wb");
    if (!file) {
        std::printf("Settings: cannot write %s\n", Path());
        return;
    }
    for (const std::string& line : lines) std::fprintf(file, "%s\n", line.c_str());
    std::fclose(file);
    std::printf("Settings: saved display settings to %s\n", Path());
}

// Gives the save folder its own settings.ini at start: the default file copied as it is (the
// environment overrides stay out of it), or the display keys when there is none.
void CopyToSaveFolder() {
    const char* env = std::getenv("DECEPTION_CONFIG"); /* the launcher's or run.py's save folder */
    if (!env || !env[0] || Exists(Path())) return;
    const char* source = ReadPath();
    if (std::string_view(source) == Path()) {
        WriteDisplay();
        return;
    }
    FILE* in = std::fopen(source, "rb");
    if (!in) return;
    std::string data;
    char buffer[4096];
    for (size_t n; (n = std::fread(buffer, 1, sizeof(buffer), in)) > 0;) data.append(buffer, n);
    std::fclose(in);
    FILE* out = std::fopen(Path(), "wb");
    if (!out) {
        std::printf("Settings: cannot write %s\n", Path());
        return;
    }
    const bool ok = std::fwrite(data.data(), 1, data.size(), out) == data.size();
    if (std::fclose(out) != 0 || !ok) {
        std::printf("Settings: cannot write %s\n", Path());
        std::remove(Path());
        return;
    }
    std::printf("Settings: copied %s to %s\n", source, Path());
}

} // namespace

Values& Get() {
    static Values values;
    return values;
}

std::vector<std::pair<std::string, std::string>> Current() {
    auto keys = DisplayKeys();
    keys.emplace_back("skip_intro", Get().skip_intro ? "1" : "0");
    return keys;
}

void Load() {
    auto& v = Get();
    const char* path = ReadPath();
    if (FILE* file = std::fopen(path, "r")) {
        char line[1024];
        while (std::fgets(line, sizeof(line), file)) {
            std::string text{line};
            text.erase(text.find_last_not_of(" \t\r\n") + 1);
            const auto eq = text.find('=');
            if (text.empty() || text[0] == '#' || eq == std::string::npos) {
                continue;
            }
            Set(v, text.substr(0, eq), text.substr(eq + 1));
        }
        std::fclose(file);
        std::printf("Settings: %s\n", path);
        if (std::string_view(path) != Path()) std::printf("Settings: changes are saved to %s\n", Path());
    }
    const std::pair<const char*, const char*> env_keys[] = {
        {"DECEPTION_DISPLAY_MODE", "display_mode"}, {"DECEPTION_VSYNC", "vsync"},
        {"DECEPTION_TEARING", "tearing"},
        {"DECEPTION_MONITOR", "monitor"},           {"DECEPTION_WINDOW", "output_resolution"},
        {"DECEPTION_OUTPUT_RESOLUTION", "output_resolution"},
        {"DECEPTION_AUDIO_CHANNELS", "audio_channels"},
        {"DECEPTION_SKIP_INTRO", "skip_intro"},
        {"DECEPTION_HDR", "hdr"},
        {"DECEPTION_SHARPENING", "sharpening"},
        {"DECEPTION_SHARPNESS", "sharpness"},
        {"DECEPTION_BRIGHTNESS", "brightness"},
        {"DECEPTION_CONTRAST", "contrast"},
        {"DECEPTION_SATURATION", "saturation"},
        {"DECEPTION_VOLUME", "volume"},
        {"DECEPTION_MUTE_UNFOCUSED", "mute_unfocused"},
        {"DECEPTION_STICK_DEADZONE", "stick_deadzone"},
        {"DECEPTION_VIBRATION", "vibration"},
        {"DECEPTION_BUTTON_ICONS", "button_icons"},
        {"DECEPTION_SAVE_BACKUPS", "save_backups"},
        {"DECEPTION_UPSCALING", "upscaling"},
        {"DECEPTION_INTERNAL_RESOLUTION", "internal_resolution"},
        {"DECEPTION_ANTI_ALIASING", "anti_aliasing"},
        {"DECEPTION_ANISOTROPIC_FILTERING", "anisotropic_filtering"},
        {"DECEPTION_FPS_COUNTER", "fps_counter"},
        {"DECEPTION_SHADOW_QUALITY", "shadow_quality"},
        {"DECEPTION_TROPHY_SOUND", "trophy_sound"},
        {"DECEPTION_GAME_FPS", "game_fps"},
        {"DECEPTION_UPDATE_CHECK", "update_check"},
        {"DECEPTION_RECORDER", "recorder"},
    };
    for (const auto& [env, key] : env_keys) {
        if (const char* value = std::getenv(env); value && value[0]) {
            Set(v, key, value);
        }
    }
    if (v.log_detail && !std::getenv("DECEPTION_VERBOSE")) {
#ifdef _WIN32
        _putenv_s("DECEPTION_VERBOSE", "1");
#else
        setenv("DECEPTION_VERBOSE", "1", 1);
#endif
    }
    v.startup_monitor = v.monitor;
    v.startup_anisotropy = v.anisotropy;
    std::scoped_lock lock{save_mutex};
    saved_keys = DisplayKeys();
    CopyToSaveFolder();
}

void SaveDisplay() {
    std::scoped_lock lock{save_mutex};
    WriteDisplay();
}

void SaveDisplayIfChanged() {
    std::scoped_lock lock{save_mutex};
    if (DisplayKeys() != saved_keys) WriteDisplay();
}

double DisplayRefresh() {
    static std::atomic<double> refresh{0.0};
    static std::atomic<long long> next_check{0};
    const long long now = std::chrono::duration_cast<std::chrono::milliseconds>(
                        std::chrono::steady_clock::now().time_since_epoch())
                        .count();
    if (now >= next_check.load(std::memory_order_relaxed)) {
        next_check.store(now + 500, std::memory_order_relaxed);
        refresh.store(DeceptionWindowRefreshRate(), std::memory_order_relaxed);
    }
    return refresh.load(std::memory_order_relaxed);
}

} // namespace DeceptionSettings

extern "C" int deception_skip_intro(void) {
    return DeceptionSettings::Get().skip_intro ? 1 : 0;
}

extern "C" int deception_game_fps(void) {
    return DeceptionSettings::Get().startup_game_fps;
}

extern "C" int deception_anti_aliasing(void) {
    return DeceptionSettings::Get().anti_aliasing.load(std::memory_order_relaxed) != DeceptionSettings::AntiAliasingOff;
}

extern "C" int deception_recorder(void) {
    return DeceptionSettings::Get().recorder.load(std::memory_order_relaxed) ? 1 : 0;
}

extern "C" int deception_hdr(void) {
    return DeceptionSettings::Get().startup_hdr ? 1 : 0;
}

