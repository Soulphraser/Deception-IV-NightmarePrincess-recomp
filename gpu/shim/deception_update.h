// SPDX-License-Identifier: GPL-2.0-or-later
// deception: the update notice (key update_check). As the game starts, a thread of its own asks GitHub
// for this project's releases and compares them with the one running (DECEPTION_RELEASE). Nothing is
// downloaded or installed, and nothing is sent but the request. Offline, it stays quiet.
#pragma once

#include <string>
#include <string_view>

namespace DeceptionUpdate {

enum State : int {
    Unchecked, ///< not asked: turned off, or a development build
    Checking,
    UpToDate,
    Available,
    Failed, ///< no connection, or GitHub's answer made no sense
};

/// At start: checks when the setting is on and this is a release, with a notice when there is a newer one.
void Start();
/// Any thread: checks now (the settings page's row). Does nothing while a check runs.
void Check();
State Now();
/// The newer release ("v0.5.1") while Available, else empty.
std::string Newer();
/// Its page on GitHub, made here from its version.
std::string Page();

/// The newest release in GitHub's list `releases` (JSON) that is newer than `running`, else empty.
/// Pre-releases count only when `running` is one itself. `valid`: the list had at least one release.
std::string Newest(std::string_view releases, std::string_view running, bool& valid);

} // namespace DeceptionUpdate
