// SPDX-License-Identifier: GPL-2.0-or-later
// deception: copies of the saves (key save_backups), made as the game starts.
#pragma once

namespace DeceptionBackup {

/// Copies <save_dir>/savedata to <save_dir>/backups/<date and time> when it differs from the newest
/// copy there, and removes the oldest copies beyond ten. The saves themselves are only read.
/// `save_dir` is UTF-8.
void Run(const char* save_dir);

} // namespace DeceptionBackup
