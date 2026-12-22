// SPDX-License-Identifier: GPL-2.0-or-later
// The lines of deception.log a player's report needs: the PC, the settings and each change of them,
// the size the game is drawn at, and how it runs. Lines about something that happens while playing
// start with the time of day.
#pragma once

#include <cstdint>
#include <string>

namespace DeceptionLog {

/// "[14:03:59]", the local time.
std::string Time();

/// DECEPTION_VERBOSE=1 or log_detail=1: routine events and every counter are logged too.
bool Verbose();

/// Once, after the settings are loaded: the system, processor, memory and settings.
void Start();

/// How a frame gets to the window. Logged when it differs from the last one (PrepareFrame).
struct Picture {
    std::uint32_t drawn_width = 0, drawn_height = 0; ///< what the game's scene is drawn at
    std::uint32_t shown_width = 0, shown_height = 0; ///< its size in the window
    int anti_aliasing = 0, upscaling = 0, sharpness = 0; ///< sharpness 0 with sharpening off
    bool operator==(const Picture&) const = default;
};
void NotePicture(const Picture& picture);

/// Any thread: the size the game is drawn at, for the FPS counter; 0x0 before the first frame.
void Drawn(std::uint32_t& width, std::uint32_t& height);

/// Present thread, at each game frame. Logs changed settings; true once a minute, when Status()
/// is due.
bool NoteFrame();
void Status(std::uint64_t video_memory, std::uint64_t video_memory_budget);

/// The player closes or restarts the game: how long it ran, and how well.
void End(bool restart);

} // namespace DeceptionLog
