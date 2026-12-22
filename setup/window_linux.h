// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <filesystem>

// The setup's window (window_linux.cpp) for the release folder `root`; `code` is the exit code. False
// when there is no display to open it on.
bool run_window(const std::filesystem::path& root, int& code);
