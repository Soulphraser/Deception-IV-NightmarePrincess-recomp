// SPDX-License-Identifier: GPL-2.0-or-later
#include "deception_update.h"

#include "deception_log.h"
#include "deception_overlay.h"
#include "deception_settings.h"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <optional>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#else
#include <dlfcn.h>
#endif

namespace DeceptionUpdate {

namespace {

#define DECEPTION_REPOSITORY "Soulphraser/Deception-IV-NightmarePrincess-recomp"
constexpr char kReleases[] = "https://api.github.com/repos/" DECEPTION_REPOSITORY "/releases?per_page=30";
constexpr char kPages[] = "https://github.com/" DECEPTION_REPOSITORY "/releases";
constexpr size_t kMostBytes = 4u << 20;

std::atomic<int> state{Unchecked};
std::mutex newer_mutex;
std::string newer;

// "v0.4.1" as {0, 4, 1, 0}; nullopt for anything else.
std::optional<std::array<int, 4>> Parse(std::string_view tag) {
    std::array<int, 4> parts{};
    if (tag.size() < 2 || tag.size() > 24 || tag[0] != 'v') return std::nullopt;
    size_t part = 0;
    bool digit = false;
    for (const char c : tag.substr(1)) {
        if (c >= '0' && c <= '9') {
            if (parts[part] > 99999) return std::nullopt;
            parts[part] = parts[part] * 10 + (c - '0');
            digit = true;
        } else if (c == '.' && digit && part + 1 < parts.size()) {
            ++part;
            digit = false;
        } else {
            return std::nullopt;
        }
    }
    return digit ? std::optional(parts) : std::nullopt;
}

// The JSON text after `"key":` in `object`, blanks skipped; empty when it has none. A quoted key inside a
// string value has its quotes escaped, so it never matches.
std::string_view After(std::string_view object, std::string_view key) {
    const std::string quoted = '"' + std::string(key) + '"';
    for (size_t at = 0; (at = object.find(quoted, at)) != std::string_view::npos;) {
        at += quoted.size();
        size_t p = object.find_first_not_of(" \t\r\n", at);
        if (p == std::string_view::npos || object[p] != ':') continue;
        p = object.find_first_not_of(" \t\r\n", p + 1);
        return p == std::string_view::npos ? std::string_view{} : object.substr(p);
    }
    return {};
}

// "deception-pc-v0.4.1" (the launcher's release.txt): "v0.4.1"; empty for a development build.
std::string Running() {
    const char* env = std::getenv("DECEPTION_RELEASE");
    const std::string release = env ? env : "";
    const auto v = release.rfind("-v");
    return v == std::string::npos || !Parse(release.substr(v + 1)) ? std::string() : release.substr(v + 1);
}

// DECEPTION_UPDATE_URL: another list to read, for checks.
std::string Url() {
    const char* env = std::getenv("DECEPTION_UPDATE_URL");
    return env && env[0] ? env : kReleases;
}

#ifdef _WIN32
std::optional<std::string> Fetch(const std::string& url) {
    const std::wstring wide(url.begin(), url.end());
    wchar_t host[256], path[1024];
    URL_COMPONENTS parts{};
    parts.dwStructSize = sizeof(parts);
    parts.lpszHostName = host;
    parts.dwHostNameLength = 256;
    parts.lpszUrlPath = path;
    parts.dwUrlPathLength = 1024;
    if (!WinHttpCrackUrl(wide.c_str(), 0, 0, &parts)) return std::nullopt;
    std::optional<std::string> result;
    HINTERNET session = WinHttpOpen(L"deception-pc", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, nullptr, nullptr, 0);
    if (session) WinHttpSetTimeouts(session, 10000, 10000, 10000, 15000);
    HINTERNET connection = session ? WinHttpConnect(session, host, parts.nPort, 0) : nullptr;
    HINTERNET request = connection ? WinHttpOpenRequest(connection, L"GET", path, nullptr, nullptr, nullptr,
                                                        parts.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0)
                                   : nullptr;
    DWORD status = 0, size = sizeof(status);
    if (request && WinHttpSendRequest(request, nullptr, 0, nullptr, 0, 0, 0) && WinHttpReceiveResponse(request, nullptr) &&
        WinHttpQueryHeaders(request, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, nullptr, &status, &size, nullptr) &&
        status == 200) {
        std::string body;
        char buffer[16384];
        DWORD got = 0;
        bool ok = true;
        while ((ok = WinHttpReadData(request, buffer, sizeof(buffer), &got)) && got && body.size() < kMostBytes) body.append(buffer, got);
        if (ok) result = std::move(body);
    }
    if (request) WinHttpCloseHandle(request);
    if (connection) WinHttpCloseHandle(connection);
    if (session) WinHttpCloseHandle(session);
    return result;
}
#else
size_t Collect(char* data, size_t size, size_t count, void* out) {
    auto& body = *static_cast<std::string*>(out);
    if (body.size() > kMostBytes) return 0;
    body.append(data, size * count);
    return size * count;
}

// With the system's libcurl, found at run time so the game starts without it too.
std::optional<std::string> Fetch(const std::string& url) {
    void* lib = nullptr;
    for (const char* name : {"libcurl.so.4", "libcurl-gnutls.so.4"}) {
        if ((lib = dlopen(name, RTLD_NOW | RTLD_LOCAL))) break;
    }
    if (!lib) return std::nullopt;
    const auto init = reinterpret_cast<void* (*)()>(dlsym(lib, "curl_easy_init"));
    const auto setopt = reinterpret_cast<int (*)(void*, int, ...)>(dlsym(lib, "curl_easy_setopt"));
    const auto perform = reinterpret_cast<int (*)(void*)>(dlsym(lib, "curl_easy_perform"));
    const auto cleanup = reinterpret_cast<void (*)(void*)>(dlsym(lib, "curl_easy_cleanup"));
    void* curl = init && setopt && perform && cleanup ? init() : nullptr;
    if (!curl) return std::nullopt;
    std::string body;
    setopt(curl, 10002 /* CURLOPT_URL */, url.c_str());
    setopt(curl, 10018 /* CURLOPT_USERAGENT */, "deception-pc");
    setopt(curl, 20011 /* CURLOPT_WRITEFUNCTION */, &Collect);
    setopt(curl, 10001 /* CURLOPT_WRITEDATA */, &body);
    setopt(curl, 45 /* CURLOPT_FAILONERROR */, 1L);
    setopt(curl, 99 /* CURLOPT_NOSIGNAL */, 1L);
    setopt(curl, 13 /* CURLOPT_TIMEOUT */, 20L);
    const int code = perform(curl);
    cleanup(curl); // the library stays loaded: its TLS library does not like to go
    return code == 0 ? std::optional(std::move(body)) : std::nullopt;
}
#endif

void Run(bool notice) {
    const std::string running = Running();
    const auto body = Fetch(Url());
    bool valid = false;
    const std::string found = body ? Newest(*body, running, valid) : std::string();
    {
        std::scoped_lock lock{newer_mutex};
        newer = found;
    }
    state = !valid ? Failed : found.empty() ? UpToDate : Available;
    std::printf("%s Update: %s\n", DeceptionLog::Time().c_str(),
                !valid ? "could not ask GitHub for the newest release" : found.empty() ? "this is the newest release" : (found + " is available").c_str());
    if (!notice || found.empty()) return;
    // Over the game, not its start-up picture.
    for (int i = 0; i < 600 && DeceptionOverlay::SplashWaiting(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(100));
    std::this_thread::sleep_for(std::chrono::seconds(3));
    DeceptionOverlay::ShowNotice("Update available: " + found + "\nOpen the settings (Esc or F10) and choose Extras to get it.", 15000);
}

void Begin(bool notice) {
    if (Running().empty()) return;
    int was = state;
    do {
        if (was == Checking) return;
    } while (!state.compare_exchange_weak(was, Checking));
    std::thread(Run, notice).detach();
}

} // namespace

void Start() {
    if (DeceptionSettings::Get().update_check) Begin(true);
}

void Check() {
    Begin(false);
}

State Now() {
    return State(state.load());
}

std::string Newer() {
    std::scoped_lock lock{newer_mutex};
    return state == Available ? newer : std::string();
}

std::string Page() {
    const std::string tag = Newer();
    return tag.empty() ? std::string(kPages) : std::string(kPages) + "/tag/" + tag;
}

std::string Newest(std::string_view releases, std::string_view running, bool& valid) {
    valid = false;
    struct Release {
        std::string tag;
        std::array<int, 4> version;
        bool pre;
    };
    std::vector<Release> list;
    constexpr std::string_view key = "\"tag_name\"";
    for (size_t at = releases.find(key); at != std::string_view::npos;) {
        const size_t next = releases.find(key, at + key.size());
        const std::string_view object = releases.substr(at, next == std::string_view::npos ? next : next - at);
        at = next;
        std::string_view tag = After(object, "tag_name");
        if (tag.empty() || tag[0] != '"') continue;
        tag = tag.substr(1, tag.find('"', 1) - 1);
        const auto version = Parse(tag);
        if (!version || !After(object, "draft").starts_with("false")) continue;
        list.push_back({std::string(tag), *version, !After(object, "prerelease").starts_with("false")});
    }
    valid = !list.empty();
    const auto mine = Parse(running);
    if (!mine) return {};
    bool pre = false;
    for (const Release& r : list) pre |= r.version == *mine && r.pre;
    const Release* best = nullptr;
    for (const Release& r : list) {
        if (r.version > *mine && (pre || !r.pre) && (!best || r.version > best->version)) best = &r;
    }
    return best ? best->tag : std::string();
}

} // namespace DeceptionUpdate
