// SPDX-License-Identifier: GPL-2.0-or-later
// User settings, read once at start from settings.ini (DECEPTION_CONFIG overrides the path) and then
// from environment variables, which win. One "key=value" per line, '#' starts a comment.
#pragma once

#include <algorithm>
#include <atomic>
#include <string>
#include <utility>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "deception_graphics.h"

namespace DeceptionSettings {

/// Speaker layout the game's 7.1 audio is mixed down to (src/runtime_audio.c): the playback
/// device's own, stereo, 5.1 or 7.1. settings.ini and DECEPTION_AUDIO_CHANNELS name them as below.
enum AudioChannels : int { AudioChannelsAuto = 0, AudioStereo, Audio51, Audio71, AudioChannelsCount };
inline constexpr std::string_view AudioChannelKeys[AudioChannelsCount] = {"auto", "stereo", "5.1", "7.1"};
/// A layout key (also "2.0", "6" and "8"); anything else is automatic.
inline int ParseAudioChannels(std::string_view value) {
    for (int c = 0; c < AudioChannelsCount; ++c) {
        if (value == AudioChannelKeys[c]) return c;
    }
    if (value == "2.0" || value == "2") return AudioStereo;
    if (value == "6") return Audio51;
    if (value == "8") return Audio71;
    return AudioChannelsAuto;
}


/// "21:9" and the like for a size (within 3%: 2560x1080 and 3440x1440 are 21:9), else "2.10:1".
inline std::string AspectLabel(int w, int h) {
    static constexpr struct { double ratio; const char* name; } known[] = {
        {5.0 / 4, "5:4"}, {4.0 / 3, "4:3"}, {16.0 / 10, "16:10"}, {16.0 / 9, "16:9"},
        {21.0 / 9, "21:9"}, {32.0 / 10, "32:10"}, {32.0 / 9, "32:9"},
    };
    if (w <= 0 || h <= 0) return "";
    const double ratio = double(w) / h;
    for (const auto& k : known) {
        if (std::abs(ratio / k.ratio - 1.0) <= 0.03) return k.name;
    }
    char text[16];
    std::snprintf(text, sizeof text, "%.2f:1", ratio);
    return text;
}

/// The picture's shape (key aspect_ratio, DECEPTION_ASPECT_RATIO): 16:9 (the PS4's, the default),
/// 4:3, 21:9 or 32:9. A window takes sizes of that shape; the fullscreen modes pick one from the screen.
enum AspectRatio : int { Aspect4x3, Aspect16x9, Aspect21x9, Aspect32x9, AspectRatioCount };
inline constexpr std::string_view AspectRatioKeys[AspectRatioCount] = {"4:3", "16:9", "21:9", "32:9"};
inline constexpr double AspectRatioValues[AspectRatioCount] = {4.0 / 3.0, 16.0 / 9.0, 21.0 / 9.0, 32.0 / 9.0};

/// The AspectRatio a size is (as AspectLabel names it: 2560x1080 and 3440x1440 are 21:9), -1 none.
inline int AspectRatioOf(int w, int h) {
    const std::string label = AspectLabel(w, h);
    for (int r = 0; r < AspectRatioCount; ++r) {
        if (label == AspectRatioKeys[r]) return r;
    }
    return -1;
}

/// The largest size of `ratio` within w x h, in even pixels: w x h itself when it has that shape.
inline std::pair<int, int> FitAspect(int w, int h, int ratio) {
    if (w <= 0 || h <= 0 || AspectRatioOf(w, h) == ratio) return {w, h};
    const double aspect = AspectRatioValues[std::clamp(ratio, 0, AspectRatioCount - 1)];
    if (double(w) / h > aspect) return {int(h * aspect / 2.0 + 0.5) * 2, h};
    return {w, int(w / aspect / 2.0 + 0.5) * 2};
}

/// What a fullscreen mode shows for `ratio` on a screen with this desktop and these fullscreen
/// modes: `mode` is the display mode to switch to ({0, 0}: keep the desktop's) and `picture` the
/// game's size within it. Borderless keeps the desktop and fits the shape in it; exclusive
/// fullscreen takes the largest mode of that shape, else the desktop's with the shape fitted.
struct FullscreenChoice {
    std::pair<int, int> mode, picture;
};
inline FullscreenChoice PickFullscreen(bool exclusive, int ratio, std::pair<int, int> desktop,
                                       const std::vector<std::pair<int, int>>& modes) {
    if (exclusive) {
        std::pair<int, int> best{0, 0};
        for (const auto& m : modes) {
            if (AspectRatioOf(m.first, m.second) == ratio && m.first * m.second > best.first * best.second) best = m;
        }
        if (best.first > 0) return {best, best};
    }
    return {{0, 0}, FitAspect(desktop.first, desktop.second, ratio)};
}

/// The size of `sizes` (all of one shape) nearest in height to `height`; {0, 0} when empty.
inline std::pair<int, int> NearestHeight(const std::vector<std::pair<int, int>>& sizes, int height) {
    std::pair<int, int> best{0, 0};
    for (const auto& s : sizes) {
        if (!best.first || std::abs(s.second - height) < std::abs(best.second - height)) best = s;
    }
    return best;
}

/// How the game's 1080p picture is scaled to a larger window (key upscaling, DECEPTION_UPSCALING):
/// bilinear filtering (the default, as before) or AMD FSR 1 EASU, an edge-adaptive upscaler.
enum Upscaling : int { UpscaleBilinear, UpscaleFsr1, UpscalingCount };
inline constexpr std::string_view UpscalingKeys[UpscalingCount] = {"bilinear", "fsr1"};

/// The size the game's 1920x1080 scene and interface are drawn at (key internal_resolution,
/// DECEPTION_INTERNAL_RESOLUTION), in lines; the shadow maps and blurs keep the game's sizes.
inline constexpr int InternalResolutions[] = {1080, 1440, 2160};
inline constexpr int InternalResolutionCount = 3;
inline constexpr std::string_view InternalResolutionNames[InternalResolutionCount] = {"1080p (game's)", "1440p", "4K"};

/// Names for the shadow_quality values 1 and 2.
inline constexpr int ShadowQualityCount = 2;
inline constexpr std::string_view ShadowQualityNames[ShadowQualityCount] = {"Normal (game's)", "High"};

/// Post-process anti-aliasing of the game's picture before it is scaled (key anti_aliasing,
/// DECEPTION_ANTI_ALIASING): none (the default), FXAA 3.11 quality or SMAA 1x (ultra preset).
/// The game's own filter (an early FXAA in its last pass) only works while this is Off (finish_step, src/runtime_game.c).
enum AntiAliasing : int { AntiAliasingOff, AntiAliasingFxaa, AntiAliasingSmaa, AntiAliasingCount };
inline constexpr std::string_view AntiAliasingKeys[AntiAliasingCount] = {"off", "fxaa", "smaa"};
inline constexpr std::string_view AntiAliasingNames[AntiAliasingCount] = {"Off", "FXAA", "SMAA"};

/// Anisotropic filtering levels (key anisotropic_filtering, DECEPTION_ANISOTROPIC_FILTERING):
/// 0 keeps the game's own, else the least ratio for its filtered textures.
inline constexpr int AnisotropyLevels[] = {0, 2, 4, 8, 16};
inline constexpr int AnisotropyLevelCount = 5;

/// Whose button symbols the game and the overlay show (key button_icons, DECEPTION_BUTTON_ICONS):
/// automatic (the connected controller's) or a DeceptionIcons::Family, in its order.
enum ButtonIcons : int { IconsAuto, IconsPlayStation, IconsXbox, IconsSteamDeck, IconsSwitch, ButtonIconsCount };
inline constexpr std::string_view ButtonIconKeys[ButtonIconsCount] = {"auto", "playstation", "xbox", "steamdeck", "switch"};
inline constexpr std::string_view ButtonIconNames[ButtonIconsCount] = {"Automatic", "PlayStation", "Xbox", "Steam Deck",
                                                                       "Nintendo Switch"};

struct Values {
    /// DeceptionGraphics::DisplayMode (key display_mode: windowed, borderless, fullscreen);
    /// borderless by default, so the picture is scaled to the desktop resolution.
    std::atomic<int> display_mode{DeceptionGraphics::Borderless};
    std::atomic<bool> vsync{true};
    /// With VSync off: present at once, tearing allowed (Vulkan Immediate), instead of the newest
    /// frame at each refresh (Mailbox, which some drivers hold to twice the refresh rate).
    std::atomic<bool> tearing{false};
    /// SDL display index the window opens on, -1 the primary (key monitor, DECEPTION_MONITOR).
    std::atomic<int> monitor{-1};
    int startup_monitor = -1;
    std::vector<int> monitors; ///< SDL indices, populated before the guest starts
    std::vector<std::string> monitor_names; ///< SDL's name of each of `monitors`
    /// AspectRatio (key aspect_ratio): the shape of the window's sizes and of what the fullscreen
    /// modes pick. The game takes the shape it starts with (startup_width_4k).
    std::atomic<int> aspect_ratio{Aspect16x9};
    int startup_aspect_ratio = Aspect16x9;
    /// Window size (key output_resolution, "1920x1080"), of aspect_ratio's shape (another is moved
    /// to the nearest of `resolutions` at start). The window follows changes.
    std::atomic<int> window_width{1920}, window_height{1080};
    /// Window sizes of each AspectRatio that fit the start display's desktop, largest first: its
    /// fullscreen modes of that shape and the common sizes of it. Listed before the guest starts.
    std::vector<std::pair<int, int>> resolutions[AspectRatioCount];
    /// The start display's fullscreen modes and desktop size (PickFullscreen's screen).
    std::vector<std::pair<int, int>> modes;
    int desktop_width = 0, desktop_height = 0;
    /// What the fullscreen modes show now (PickFullscreen's picture), set by the window thread.
    std::atomic<int> fullscreen_width{0}, fullscreen_height{0};
    /// Start at "Press ANY button", without the logos and the autosave notice (src/runtime_game.c).
    bool skip_intro = true;
    /// Log routine events and every counter too (key log_detail): Load() turns DECEPTION_VERBOSE on.
    bool log_detail = false;
    /// Speaker layout of the game's audio (AudioChannels), read when the game opens its ports.
    std::atomic<int> audio_channels{AudioChannelsAuto};
    /// FSR 1 RCAS sharpening of the picture as the window shows it (key sharpening,
    /// DECEPTION_SHARPENING; on by default): the presenter reads it at each frame.
    std::atomic<bool> sharpening{true};
    /// How strongly it sharpens, in percent (key sharpness, 10-100).
    std::atomic<int> sharpness{85};
    /// The picture's brightness, contrast (50-150) and saturation (0-200) in percent, 100 the game's
    /// own: read by the presenter at each frame.
    std::atomic<int> brightness{100}, contrast{100}, saturation{100};
    /// The game's volume in percent (key volume, 0-100), and silence while another window has the
    /// focus (key mute_unfocused): read by the audio ports at each buffer.
    std::atomic<int> volume{100};
    std::atomic<bool> mute_unfocused{false};
    std::atomic<bool> window_focused{true}; ///< set by the window thread
    /// Sticks closer to their centre than this, in percent, read as centred (key stick_deadzone, 0-40).
    std::atomic<int> stick_deadzone{0};
    /// The vibration's strength in percent (key vibration, 0 off).
    std::atomic<int> vibration{100};
    /// ButtonIcons (key button_icons).
    std::atomic<int> button_icons{IconsAuto};
    /// A copy of the saves is kept each time the game starts with new ones (key save_backups;
    /// deception_backup.cpp).
    std::atomic<bool> save_backups{true};
    /// Upscaling (key upscaling): read by the presenter at each frame.
    std::atomic<int> upscaling{UpscaleBilinear};
    /// One of InternalResolutions (key internal_resolution): read by the renderer at each pass.
    std::atomic<int> internal_resolution{1080};
    /// AntiAliasing (key anti_aliasing): read by the presenter at each frame.
    std::atomic<int> anti_aliasing{AntiAliasingOff};
    /// Anisotropic filtering (key anisotropic_filtering): 0 the game's, else 2-16. Samplers are made
    /// once and cached, so the renderer uses startup_anisotropy; a change applies after a restart.
    std::atomic<int> anisotropy{0};
    int startup_anisotropy = 0;
    /// FPS counter in the top-left corner (key fps_counter, DECEPTION_FPS_COUNTER; off by default).
    std::atomic<bool> fps_counter{false};
    /// Frames a second the game runs at (key game_fps): 30, the game's own, or 60, its engine's unused
    /// 60 FPS mode (src/runtime_game.c, sixty_fps): experimental, applied as the game starts.
    std::atomic<int> game_fps{30};
    int startup_game_fps = 30;
    /// Drawn size of the shadow map as a multiple of the game's 4096x4096 (key shadow_quality): 1 or 2.
    std::atomic<int> shadow_quality{1};
    /// The chime with a trophy's unlock card (key trophy_sound, DECEPTION_TROPHY_SOUND; on by default).
    std::atomic<bool> trophy_sound{true};
    /// Ask GitHub for a newer release as the game starts (key update_check; deception_update.cpp).
    std::atomic<bool> update_check{true};
    /// Keep the last 30 seconds of the game for a problem report (key recorder; src/runtime_recorder.c).
    std::atomic<bool> recorder{false};
    /// HDR output (key hdr, DECEPTION_HDR; off by default): the game is told the display takes
    /// BT.2020 PQ and switches its own output to HDR. Read once, before the game starts.
    bool startup_hdr = false;
    std::atomic<bool> hdr{false};
    /// Whether the window's display offers an HDR10 surface: -1 not known yet, set by the
    /// swapchain (vk_swapchain.cpp).
    std::atomic<int> hdr_display{-1};
};

Values& Get();

/// Every setting as settings.ini spells it, for the log.
std::vector<std::pair<std::string, std::string>> Current();

/// Lines the game's full-size passes draw with, for the renderer.
inline int InternalLines() {
    // DECEPTION_TEST_LINES: fewer than the game's 1080, for test machines without a graphics card.
    static const int test = [] { const char* env = std::getenv("DECEPTION_TEST_LINES"); return env ? std::atoi(env) : 0; }();
    return test > 0 ? test : Get().internal_resolution.load(std::memory_order_relaxed);
}
inline int ShadowScale() {
    return Get().shadow_quality.load(std::memory_order_relaxed);
}

/// Reads the file, then the environment overrides. Called once at start. When the save folder has
/// no settings.ini yet (Path()), the default file is copied there so it always holds one.
void Load();

/// Writes the display keys (display_mode, monitor, aspect_ratio, window, vsync, tearing,
/// sharpening, upscaling, internal_resolution, anti_aliasing, anisotropic_filtering, hdr) into Path() in place: their lines are replaced, missing ones
/// appended, the rest kept (from the default file until Path() exists).
void SaveDisplay();

/// SaveDisplay() when a display key differs from what Path() holds: called as the game closes, so
/// a change made on a page that was still open is not lost.
void SaveDisplayIfChanged();

/// Refresh rate of the window's display in Hz (0 unknown), looked up at most every 500 ms.
double DisplayRefresh();


} // namespace DeceptionSettings
