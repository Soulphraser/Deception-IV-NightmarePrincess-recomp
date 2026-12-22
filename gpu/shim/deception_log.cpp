// SPDX-License-Identifier: GPL-2.0-or-later
#include "deception_log.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <mutex>
#include <utility>
#include <vector>

#include <SDL3/SDL.h>
#ifdef _WIN32
#include <windows.h>
#endif

#include "deception_settings.h"

namespace DeceptionLog {
namespace {

using Clock = std::chrono::steady_clock;
using Settings = std::vector<std::pair<std::string, std::string>>;

/// A frame longer than this is counted as slow: the game's own is 33 ms.
constexpr double SlowMs = 50.0;
/// A longer gap is a pause (a loading screen without frames, the window being dragged), not a frame.
constexpr double PauseMs = 1000.0;

std::atomic<std::uint64_t> drawn{0};

/// Frames over a stretch of time.
struct Span {
    std::uint64_t frames = 0, slow = 0;
    double ms = 0.0, slowest = 0.0;

    void Add(double frame_ms) {
        ++frames;
        ms += frame_ms;
        slowest = std::max(slowest, frame_ms);
        slow += frame_ms > SlowMs;
    }
    double Fps() const {
        return ms > 0.0 ? double(frames) * 1000.0 / ms : 0.0;
    }
};

std::mutex mutex; ///< the rest
Settings logged;
Span minute, session;
Clock::time_point started, last_frame, last_check, last_status;

std::string System() {
#ifdef _WIN32
    // GetVersionEx answers for the manifest's Windows; RtlGetVersion for the one that runs.
    RTL_OSVERSIONINFOW version{.dwOSVersionInfoSize = sizeof(version)};
    using GetVersion = LONG(WINAPI*)(RTL_OSVERSIONINFOW*);
    const auto get = reinterpret_cast<GetVersion>(
        reinterpret_cast<void*>(GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "RtlGetVersion")));
    if (!get || get(&version) != 0) return "Windows";
    const int name = version.dwMajorVersion == 10 && version.dwBuildNumber >= 22000 ? 11 : int(version.dwMajorVersion);
    return "Windows " + std::to_string(name) + " (build " + std::to_string(version.dwBuildNumber) + ")";
#else
    std::string name = "Linux";
    if (FILE* file = std::fopen("/etc/os-release", "r")) {
        char line[256];
        while (std::fgets(line, sizeof(line), file)) {
            if (std::strncmp(line, "PRETTY_NAME=", 12) != 0) continue;
            name = line + 12;
            std::erase_if(name, [](char c) { return c == '"' || c == '\n'; });
        }
        std::fclose(file);
    }
    return name;
#endif
}

std::string Processor() {
    unsigned words[12]{};
    for (unsigned i = 0; i < 3; ++i) {
        unsigned* w = words + i * 4;
        // (<cpuid.h> and <windows.h> don't go together; every CPU that runs the game has these leaves.)
        __asm__ volatile("cpuid" : "=a"(w[0]), "=b"(w[1]), "=c"(w[2]), "=d"(w[3]) : "a"(0x80000002u + i), "c"(0));
    }
    char name[49]{};
    std::memcpy(name, words, 48);
    const std::string text{name};
    const auto from = text.find_first_not_of(' ');
    return from == std::string::npos ? "unknown" : text.substr(from, text.find_last_not_of(' ') - from + 1);
}

std::string Duration(double seconds) {
    const long total = long(seconds + 0.5);
    char text[48];
    if (total >= 3600) {
        std::snprintf(text, sizeof(text), "%ld h %ld min", total / 3600, total / 60 % 60);
    } else if (total >= 60) {
        std::snprintf(text, sizeof(text), "%ld min %ld s", total / 60, total % 60);
    } else {
        std::snprintf(text, sizeof(text), "%ld s", total);
    }
    return text;
}

} // namespace

std::string Time() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
#ifdef _WIN32
    localtime_s(&local, &now);
#else
    localtime_r(&now, &local);
#endif
    char text[16];
    std::strftime(text, sizeof(text), "[%H:%M:%S]", &local);
    return text;
}

bool Verbose() {
    const char* env = std::getenv("DECEPTION_VERBOSE");
    return env && env[0] == '1';
}

void Start() {
    std::printf("System: %s, %s, %d threads, %.0f GB memory\n", System().c_str(), Processor().c_str(),
                SDL_GetNumLogicalCPUCores(), SDL_GetSystemRAM() / 1024.0);
    std::scoped_lock lock{mutex};
    logged = DeceptionSettings::Current();
    std::string line;
    for (const auto& [key, value] : logged) line += " " + key + "=" + value;
    std::printf("Settings:%s\n", line.c_str());
    started = Clock::now();
}

void NotePicture(const Picture& p) {
    static Picture last;
    if (p == last) return;
    last = p;
    drawn = std::uint64_t(p.drawn_width) << 32 | p.drawn_height;
    const char* const fit = p.shown_height > p.drawn_height   ? "enlarged"
                            : p.shown_height < p.drawn_height ? "scaled down"
                                                              : "as it is";
    std::string how = fit;
    if (p.shown_height > p.drawn_height) {
        how += p.upscaling == DeceptionSettings::UpscaleFsr1 ? " with FSR 1" : " with bilinear filtering";
    }
    how += ", anti-aliasing " + std::string(DeceptionSettings::AntiAliasingNames[std::clamp(
                                    p.anti_aliasing, 0, DeceptionSettings::AntiAliasingCount - 1)]);
    how += p.sharpness ? ", sharpening " + std::to_string(p.sharpness) + "%" : ", sharpening off";
    std::printf("%s Picture: the game is drawn at %ux%u, shown at %ux%u (%s)\n", Time().c_str(), p.drawn_width,
                p.drawn_height, p.shown_width, p.shown_height, how.c_str());
}

void Drawn(std::uint32_t& width, std::uint32_t& height) {
    const std::uint64_t size = drawn;
    width = std::uint32_t(size >> 32);
    height = std::uint32_t(size);
}

bool NoteFrame() {
    std::scoped_lock lock{mutex};
    const auto now = Clock::now();
    if (last_frame == Clock::time_point{}) {
        last_status = now;
    } else if (const double ms = std::chrono::duration<double, std::milli>(now - last_frame).count(); ms < PauseMs) {
        minute.Add(ms);
        session.Add(ms);
    }
    last_frame = now;
    // Twice a second: a slider being held gives a few lines, not one per step.
    if (now - last_check >= std::chrono::milliseconds(500)) {
        last_check = now;
        const Settings current = DeceptionSettings::Current();
        for (std::size_t i = 0; i < current.size() && i < logged.size(); ++i) {
            if (current[i].second != logged[i].second) {
                std::printf("%s Setting: %s %s -> %s\n", Time().c_str(), current[i].first.c_str(),
                            logged[i].second.c_str(), current[i].second.c_str());
            }
        }
        logged = current;
    }
    if (now - last_status < std::chrono::minutes(1)) return false;
    last_status = now;
    return true;
}

void Status(std::uint64_t video_memory, std::uint64_t video_memory_budget) {
    std::uint32_t width, height;
    Drawn(width, height);
    std::scoped_lock lock{mutex};
    constexpr double GB = 1024.0 * 1024.0 * 1024.0;
    std::printf("%s Status: %.1f FPS, slowest frame %.0f ms, %llu over %.0f ms; drawn at %ux%u; video memory "
                "%.1f of %.1f GB\n",
                Time().c_str(), minute.Fps(), minute.slowest, static_cast<unsigned long long>(minute.slow), SlowMs,
                width, height, double(video_memory) / GB, double(video_memory_budget) / GB);
    minute = {};
}

void End(bool restart) {
    std::scoped_lock lock{mutex};
    std::printf("%s %s by the player after %s: %.1f FPS on average, %llu of %llu frames over %.0f ms\n",
                Time().c_str(), restart ? "Restarted" : "Closed",
                Duration(std::chrono::duration<double>(Clock::now() - started).count()).c_str(),
                session.Fps(), static_cast<unsigned long long>(session.slow),
                static_cast<unsigned long long>(session.frames), SlowMs);
}

} // namespace DeceptionLog
