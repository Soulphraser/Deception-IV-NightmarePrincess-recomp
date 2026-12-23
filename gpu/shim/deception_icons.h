// SPDX-License-Identifier: GPL-2.0-or-later
// deception: the game's button symbols in the style of the player's controller (key button_icons),
// and the title menu's UPLOAD DATA / DOWNLOAD DATA as SETTINGS / EXIT GAME (src/runtime_game.c).
//
// The game draws each symbol from a small BC3 texture of its own. When one is uploaded, its pixels
// (recognised by their hash) are decoded, the old symbol is painted out, the new one is drawn in its
// place and the changed blocks are encoded again. Everything is made from the player's own game data
// as it loads: nothing of the game's is stored or shipped, and its files are never changed.
#pragma once

#include <utility>
#include <vector>

#include "common/types.h"
#include "deception_png.h"

namespace DeceptionIcons {

/// A controller's symbols. The buttons keep their places: Cross is the bottom one, and so on.
enum Family : int { PlayStation, Xbox, SteamDeck, Switch, FamilyCount };

/// The four face buttons, the shoulder buttons, OPTIONS and the touch pad's click, by their PS4 names.
enum Button : int { Cross, Circle, Square, Triangle, L1, R1, L2, R2, Options, TouchPad, ButtonCount };

/// Any thread: the family of the controller in use (runtime_pad.c), for button_icons=auto.
void SetController(Family family);
/// Any thread: the title menu's two entries do what the new labels say from now on.
void EnableLabels();
/// The family drawn now: the setting, or the controller's with auto.
Family Current();
/// The button's name in a family other than PlayStation's shapes ("A", "LB", "ZL").
const char* Name(Family family, Button button);

/// GPU thread: the texture's bytes with the symbols of Current(), or nullptr to upload the game's
/// own. `data` is the whole tiled BC3 texture of `width` x `height` at guest address `address`.
const std::vector<u8>* Replace(const u8* data, u64 size, u32 width, u32 height, VAddr address);

/// GPU thread, each frame: the textures to upload again (address, size) after the family changed.
std::vector<std::pair<VAddr, u64>> TakeStale();
/// Any thread: a tiled BC3 texture's pixels (deception_art.cpp); false when `data` is too short.
bool DecodeBc3(const u8* data, u64 size, u32 width, u32 height, DeceptionPng::Image& out);
/// Changes with Current(): part of an uploaded texture's identity.
u64 Salt();

} // namespace DeceptionIcons
