// SPDX-License-Identifier: GPL-2.0-or-later
#include "deception_art.h"

#include <cstdio>
#include <cstring>
#include <mutex>
#include <optional>
#include <thread>

#include <miniz.h>

#include "deception_icons.h"

namespace DeceptionArt {
namespace {

using Bytes = std::vector<u8>;
struct File {
    std::FILE* f;
    ~File() { if (f) std::fclose(f); }
};

u32 U32(const Bytes& b, size_t at) {
    u32 v = 0;
    if (at + 4 <= b.size()) std::memcpy(&v, &b[at], 4);
    return v;
}

// archive00.lnk: "K300", the number of files, then for each 32 bytes: where it is, its size, its size
// in the archive and whether it is compressed. Compressed files are zlib streams of 16 KiB, each after a
// 32-bit size (bit 15: compressed) and padded to 16 bytes. `most` stops early.
Bytes ReadEntry(std::FILE* f, u32 index, u64 size, u64 most) {
    u64 entry[4];
    u32 head[4];
    if (std::fseek(f, 0, SEEK_SET) || std::fread(head, 4, 4, f) != 4 || std::memcmp(head, "K300", 4) || index >= head[2]) return {};
    if (std::fseek(f, long(32 + index * 32), SEEK_SET) || std::fread(entry, 8, 4, f) != 4) return {};
    if (entry[1] != size || entry[2] > 64_MB || entry[3] != 1 || entry[0] > 0x7fffffff) return {};
    Bytes packed(entry[2]), out;
    if (std::fseek(f, long(entry[0]), SEEK_SET) || std::fread(packed.data(), 1, packed.size(), f) != packed.size()) return {};
    for (size_t at = 0; at + 4 <= packed.size() && out.size() < most;) {
        const u32 chunk = U32(packed, at), bytes = chunk & 0x7fff;
        if (!chunk || at + 4 + bytes > packed.size()) break;
        const u8* from = &packed[at + 4];
        if (chunk & 0x8000) {
            const size_t before = out.size();
            out.resize(before + 0x4000);
            mz_ulong got = 0x4000;
            if (mz_uncompress(&out[before], &got, from, bytes) != MZ_OK) return {};
            out.resize(before + got);
        } else {
            out.insert(out.end(), from, from + bytes);
        }
        at = (at + 4 + bytes + 15) & ~size_t(15);
    }
    return out;
}

// The picture `index` of a G1T: a BC3 one without mipmaps.
bool Picture(const Bytes& g1t, u32 index, DeceptionPng::Image& out) {
    if (g1t.size() < 32 || std::memcmp(g1t.data(), "GT1G", 4)) return false;
    const u32 table = U32(g1t, 12);
    if (index >= U32(g1t, 16)) return false;
    const size_t at = size_t(table) + U32(g1t, size_t(table) + index * 4);
    if (at + 12 > g1t.size() || g1t[at + 1] != 0x62) return false;
    const u32 width = 1u << (g1t[at + 2] & 15), height = 1u << (g1t[at + 2] >> 4);
    const size_t data = at + 8 + (g1t[at + 7] >> 4 ? U32(g1t, at + 8) : 0);
    if (width < 4 || height < 4 || width > 4096 || height > 4096) return false;
    return DeceptionIcons::DecodeBc3(g1t.data() + std::min(data, g1t.size()), data < g1t.size() ? g1t.size() - data : 0, width, height, out);
}

struct Art {
    std::array<DeceptionPng::Image, PieceCount> pieces;
    std::array<Letter, 128> letters;
};
std::mutex mutex;
std::optional<Art> ready;

bool Load(const std::string& path, Art& art) {
    File file{std::fopen(path.c_str(), "rb")};
    if (!file.f) return false;
    enum : u32 { WINDOW = 2329, FONT = 13, FONT_TABLE = 14 }; // COMMON_WINDOW and FONT_TSUKUBRDGOTHICSTD_D (archive00.h)
    const Bytes window = ReadEntry(file.f, WINDOW, 662064, ~0ull), font = ReadEntry(file.f, FONT, 19399216, 200 + 1_MB);
    const Bytes table = ReadEntry(file.f, FONT_TABLE, 189952, ~0ull);
    constexpr u32 from[] = {0, 1, 4, 5, 7, 9, 13, 14};
    for (int i = 0; i < Letters; ++i)
        if (!Picture(window, from[i], art.pieces[size_t(i)])) return false;
    if (!Picture(font, 0, art.pieces[Letters])) return false;
    // The table: 8 bytes a letter (sheet, column, row, width), then the letter of each character.
    const size_t letters = 32, characters = U32(table, 12);
    if (table.size() < characters + 256) return false;
    for (u32 c = 33; c < 127; ++c) {
        u16 letter;
        std::memcpy(&letter, &table[characters + c * 2], 2);
        const size_t at = letters + letter * 8;
        if (letter == 0xffff || at + 8 > characters || table[at] != 0) continue;
        art.letters[c] = {table[at + 1], table[at + 2], table[at + 3]};
    }
    return art.letters['A'].width != 0;
}

} // namespace

void Start(const std::string& game_dir) {
    std::thread([path = game_dir + "/FILE_PS4/archive00.lnk"] {
        Art art;
        if (!Load(path, art)) {
            std::printf("Overlay: the game's window pictures were not found; the pages are drawn without them\n");
            return;
        }
        std::scoped_lock lock{mutex};
        ready = std::move(art);
    }).detach();
}

bool Take(std::array<DeceptionPng::Image, PieceCount>& pieces, std::array<Letter, 128>& letters) {
    std::scoped_lock lock{mutex};
    if (!ready) return false;
    pieces = std::move(ready->pieces);
    letters = ready->letters;
    ready.reset();
    return true;
}

} // namespace DeceptionArt
