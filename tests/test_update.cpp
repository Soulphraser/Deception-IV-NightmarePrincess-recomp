// SPDX-License-Identifier: GPL-2.0-or-later
// gpu/shim/deception_update.cpp: which release the update notice names, from GitHub's list.
#include "deception_log.h"
#include "deception_overlay.h"
#include "deception_settings.h"
#include "deception_update.h"

#include <cassert>
#include <cstdio>

// What the module uses of the rest.
namespace DeceptionLog { std::string Time() { return {}; } }
namespace DeceptionOverlay {
bool SplashWaiting() { return false; }
void ShowNotice(const std::string&, int) {}
}
namespace DeceptionSettings { Values& Get() { static Values v; return v; } }

int main() {
    using DeceptionUpdate::Newest;
    bool valid = false;
    const std::string list = R"([{"url":"x","tag_name":"v0.6.0","draft":true,"prerelease":false,"body":""},
      {"tag_name": "v0.5.1", "name":"v0.5.1", "draft": false, "author":{"login":"a"}, "prerelease": true, "body":"\"tag_name\":\"v9.9\""},
      {"tag_name":"v0.10.0","draft":false,"prerelease":true},
      {"tag_name":"v0.5","draft":false,"prerelease":false},
      {"tag_name":"v0.4.1","draft":false,"prerelease":false},{"tag_name":"v0.4.2-x","draft":false,"prerelease":false},
      {"tag_name":"v0.4.9","draft":false,"prerelease":true}])";
    assert(Newest(list, "v0.4.1", valid) == "v0.5" && valid); // full releases only
    assert(Newest(list, "v0.5", valid).empty() && valid);
    assert(Newest(list, "v0.5.0", valid).empty()); // the same version
    assert(Newest(list, "v0.4.9", valid) == "v0.10.0"); // a pre-release hears of pre-releases too
    assert(Newest(list, "v0.10.0", valid).empty());
    assert(Newest(list, "v0.7", valid).empty()); // not on the list
    assert(Newest("[]", "v0.4.1", valid).empty() && !valid);
    assert(Newest("{\"message\":\"API rate limit exceeded\"}", "v0.4.1", valid).empty() && !valid);
    std::puts("update: ok");
}
