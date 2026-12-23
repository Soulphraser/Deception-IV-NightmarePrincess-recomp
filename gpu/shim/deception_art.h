// SPDX-License-Identifier: GPL-2.0-or-later
// deception: the pieces the game draws its message windows with ("You will lose your current save data.
// Continue?") and the letters of its text, read from the player's own copy of the game
// (FILE_PS4/archive00.lnk) when it starts, for the overlay's pages. Nothing of them is in this project or
// written anywhere; without them (another version, an unreadable file) the overlay draws its own.
#pragma once

#include <array>
#include <string>
#include <vector>

#include "common/types.h"
#include "deception_png.h"

namespace DeceptionArt {

/// In the archive's order. Sizes are for a 1280x720 screen: 1.5 pixels to one at 1080.
enum Piece : int {
    FrameTop,     ///< the window's upper part, 714x162: gold edges, hollowed corners, black inside
    FrameBottom,  ///< its lower part, 714x172: scrollwork in the corners over dark marble
    OrnamentLit,  ///< the ornament at the left of the chosen answer (71x57), glowing
    Ornament,     ///< the same, dimmer: the game fades between the two
    Bar,          ///< an answer, 434x32: black with hollowed ends
    BarChosen,    ///< the chosen answer, amber
    Line,         ///< a worn gold line, 413x2
    Arrow,        ///< a double arrow to the left, 30x40
    Letters,      ///< the first sheet of the game's text, 1024x1024, white
    PieceCount
};

struct Letter {
    u8 column = 0, row = 0; ///< in Letters, in cells of LetterCell pixels
    u8 width = 0;           ///< 0: not there
};
constexpr int LetterCell = 49, LetterTop = 10, LetterBase = 37; ///< a capital's top and foot in its cell
constexpr float LetterGap = 1.5f, LetterSpace = 21.8f;          ///< between letters, and a space, as the game sets them

/// Reads them in the background from the game's folder (the one with eboot.bin).
void Start(const std::string& game_dir);
/// True once, when they are there: the pictures are handed over.
bool Take(std::array<DeceptionPng::Image, PieceCount>& pieces, std::array<Letter, 128>& letters);

} // namespace DeceptionArt
