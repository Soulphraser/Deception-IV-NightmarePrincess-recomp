// SPDX-License-Identifier: GPL-2.0-or-later
// The layers of a package, outermost first:
//   CNT  a big-endian header and a table of entries; the plain ones are the sce_sys files.
//   PFS  "outer" file system, AES-128-XTS, whose one file is pfs_image.dat.
//   PFSC pfs_image.dat: 64 KiB blocks, each stored or a zlib stream.
//   PFS  "inner" file system inside those blocks: the game's files.
// Written from the format's public descriptions (psdevwiki, LibOrbisPkg's documentation) and checked
// against packages of this game.
#include "pkg.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>

#include <miniz.h>

#if defined(__x86_64__)
#include <immintrin.h>
#endif

namespace fs = std::filesystem;

namespace pkg {
namespace {

using Bytes = std::vector<uint8_t>;

uint64_t be(const uint8_t* p, int n) {
    uint64_t v = 0;
    while (n--) v = v << 8 | *p++;
    return v;
}
uint64_t le(const uint8_t* p, int n) {
    uint64_t v = 0;
    while (n--) v = v << 8 | p[n];
    return v;
}
int32_t le32s(const uint8_t* p) { return int32_t(uint32_t(le(p, 4))); }

// --- SHA-256 and its HMAC (the keys of a package's file system) ---------------------------------

using Digest = std::array<uint8_t, 32>;

Digest sha256(const Bytes& data) {
    static constexpr uint32_t K[64] = {
        0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
        0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
        0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
        0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
        0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
        0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
        0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
        0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
    uint32_t h[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    Bytes m = data;
    m.push_back(0x80);
    while (m.size() % 64 != 56) m.push_back(0);
    for (int i = 7; i >= 0; --i) m.push_back(uint8_t(uint64_t(data.size()) * 8 >> (8 * i)));
    auto ror = [](uint32_t x, int n) { return x >> n | x << (32 - n); };
    for (size_t at = 0; at < m.size(); at += 64) {
        uint32_t w[64], s[8];
        for (int i = 0; i < 16; ++i) w[i] = uint32_t(be(&m[at + 4 * size_t(i)], 4));
        for (int i = 16; i < 64; ++i)
            w[i] = w[i - 16] + (ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ w[i - 15] >> 3) + w[i - 7] +
                   (ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ w[i - 2] >> 10);
        std::copy(h, h + 8, s);
        for (int i = 0; i < 64; ++i) {
            const uint32_t a = s[7] + (ror(s[4], 6) ^ ror(s[4], 11) ^ ror(s[4], 25)) + ((s[4] & s[5]) ^ (~s[4] & s[6])) + K[i] + w[i];
            const uint32_t b = (ror(s[0], 2) ^ ror(s[0], 13) ^ ror(s[0], 22)) + ((s[0] & s[1]) ^ (s[0] & s[2]) ^ (s[1] & s[2]));
            std::copy_backward(s, s + 7, s + 8);
            s[4] += a;
            s[0] = a + b;
        }
        for (int i = 0; i < 8; ++i) h[i] += s[i];
    }
    Digest d;
    for (size_t i = 0; i < 32; ++i) d[i] = uint8_t(h[i / 4] >> (24 - 8 * (i % 4)));
    return d;
}

// HMAC-SHA-256 with a 32-byte key.
Digest hmac(const Digest& key, const Bytes& data) {
    Bytes inner(64, 0x36), outer(64, 0x5c);
    for (size_t i = 0; i < key.size(); ++i) inner[i] ^= key[i], outer[i] ^= key[i];
    inner.insert(inner.end(), data.begin(), data.end());
    const Digest d = sha256(inner);
    outer.insert(outer.end(), d.begin(), d.end());
    return sha256(outer);
}

// --- AES-128-XTS decryption, in 4 KiB sectors ---------------------------------------------------

struct Tables {
    uint8_t box[256], inv[256];
    Tables() {
        // The S-box: the inverse in GF(2^8), then an affine map.
        uint8_t p = 1, q = 1;
        do {
            p = uint8_t(p ^ p << 1 ^ (p & 0x80 ? 0x1b : 0));
            q ^= uint8_t(q << 1), q ^= uint8_t(q << 2), q ^= uint8_t(q << 4);
            if (q & 0x80) q ^= 0x09;
            auto rol = [&](int n) { return uint8_t(q << n | q >> (8 - n)); };
            box[p] = uint8_t(q ^ rol(1) ^ rol(2) ^ rol(3) ^ rol(4) ^ 0x63);
        } while (p != 1);
        box[0] = 0x63;
        for (int i = 0; i < 256; ++i) inv[box[i]] = uint8_t(i);
    }
};
const Tables& tables() {
    static const Tables t;
    return t;
}

uint8_t times(uint8_t a, uint8_t b) {
    uint8_t r = 0;
    for (; b; b >>= 1, a = uint8_t(a << 1 ^ (a & 0x80 ? 0x1b : 0)))
        if (b & 1) r ^= a;
    return r;
}

class Aes {
public:
    explicit Aes(const uint8_t* key) {
        const uint8_t* box = tables().box;
        std::memcpy(k_, key, 16);
        uint8_t rcon = 1;
        for (int i = 16; i < 176; i += 4) {
            uint8_t t[4];
            std::memcpy(t, k_ + i - 4, 4);
            if (i % 16 == 0) {
                const uint8_t first = t[0];
                t[0] = box[t[1]] ^ rcon, t[1] = box[t[2]], t[2] = box[t[3]], t[3] = box[first];
                rcon = times(rcon, 2);
            }
            for (int j = 0; j < 4; ++j) k_[i + j] = k_[i + j - 16] ^ t[j];
        }
    }
    void encrypt(uint8_t* s) const {
        const uint8_t* box = tables().box;
        add(s, 0);
        for (int r = 1; r <= 10; ++r) {
            uint8_t t[16];
            for (int i = 0; i < 16; ++i) t[i] = box[s[(i + 4 * (i % 4)) % 16]];
            for (int c = 0; c < 16; c += 4) {
                const uint8_t all = t[c] ^ t[c + 1] ^ t[c + 2] ^ t[c + 3];
                for (int i = 0; i < 4; ++i)
                    s[c + i] = r == 10 ? t[c + i] : uint8_t(t[c + i] ^ all ^ times(t[c + i] ^ t[c + (i + 1) % 4], 2));
            }
            add(s, r);
        }
    }
    void decrypt(uint8_t* s) const {
        const uint8_t* inv = tables().inv;
        add(s, 10);
        for (int r = 9; r >= 0; --r) {
            uint8_t t[16];
            for (int i = 0; i < 16; ++i) t[(i + 4 * (i % 4)) % 16] = inv[s[i]];
            std::memcpy(s, t, 16);
            add(s, r);
            for (int c = 0; r && c < 16; c += 4) {
                std::memcpy(t, s + c, 4);
                for (int i = 0; i < 4; ++i)
                    s[c + i] = uint8_t(times(t[i], 14) ^ times(t[(i + 1) % 4], 11) ^ times(t[(i + 2) % 4], 13) ^ times(t[(i + 3) % 4], 9));
            }
        }
    }
    const uint8_t* round(int r) const { return k_ + 16 * r; }

private:
    void add(uint8_t* s, int r) const {
        for (int i = 0; i < 16; ++i) s[i] ^= k_[16 * r + i];
    }
    uint8_t k_[176];
};

class Xts {
public:
    static constexpr size_t Sector = 0x1000;
    // `keys`: the tweak key, then the data key.
    explicit Xts(const Digest& keys) : tweak_(keys.data()), data_(keys.data() + 16) {
#if defined(__x86_64__)
        fast_ = __builtin_cpu_supports("aes");
#endif
    }
    void decrypt(uint8_t* p, uint64_t sector) const {
        uint8_t t[16] = {};
        for (int i = 0; i < 8; ++i) t[i] = uint8_t(sector >> (8 * i));
        tweak_.encrypt(t);
        uint8_t tweaks[Sector];
        for (size_t at = 0; at < Sector; at += 16) {
            std::memcpy(tweaks + at, t, 16);
            uint8_t carry = 0;
            for (uint8_t& b : t) {
                const uint8_t next = b >> 7;
                b = uint8_t(b << 1 | carry);
                carry = next;
            }
            if (carry) t[0] ^= 0x87;
        }
#if defined(__x86_64__)
        if (fast_) return aesni(p, tweaks);
#endif
        for (size_t at = 0; at < Sector; at += 16) {
            for (size_t i = 0; i < 16; ++i) p[at + i] ^= tweaks[at + i];
            data_.decrypt(p + at);
            for (size_t i = 0; i < 16; ++i) p[at + i] ^= tweaks[at + i];
        }
    }

private:
#if defined(__x86_64__)
    __attribute__((target("aes,sse2"))) void aesni(uint8_t* p, const uint8_t* tweaks) const {
        __m128i k[11];
        for (int r = 0; r <= 10; ++r) {
            k[r] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(data_.round(10 - r)));
            if (r && r < 10) k[r] = _mm_aesimc_si128(k[r]);
        }
        for (size_t at = 0; at < Sector; at += 64) { // four at a time: the unit is pipelined
            __m128i t[4], x[4];
            for (int i = 0; i < 4; ++i) {
                t[i] = _mm_loadu_si128(reinterpret_cast<const __m128i*>(tweaks + at) + i);
                x[i] = _mm_xor_si128(_mm_xor_si128(_mm_loadu_si128(reinterpret_cast<__m128i*>(p + at) + i), t[i]), k[0]);
            }
            for (int r = 1; r < 10; ++r)
                for (__m128i& v : x) v = _mm_aesdec_si128(v, k[r]);
            for (int i = 0; i < 4; ++i)
                _mm_storeu_si128(reinterpret_cast<__m128i*>(p + at) + i, _mm_xor_si128(_mm_aesdeclast_si128(x[i], k[10]), t[i]));
        }
    }
    bool fast_ = false;
#endif
    Aes tweak_, data_;
};

// --- readers: each layer reads the one around it ------------------------------------------------

struct Reader {
    virtual ~Reader() = default;
    virtual void read(uint64_t at, uint8_t* out, size_t n) = 0;
    Bytes get(uint64_t at, size_t n) {
        Bytes b(n);
        read(at, b.data(), n);
        return b;
    }
};

[[noreturn]] void damaged() {
    throw Error("The package is damaged or incomplete. Copy or download it again.");
}

struct File : Reader {
    explicit File(const fs::path& path) : f(path, std::ios::binary) {
        std::error_code ec;
        size = fs::file_size(path, ec);
        if (!f || ec) throw Error("The package cannot be read.");
    }
    void read(uint64_t at, uint8_t* out, size_t n) override {
        if (at > size || n > size - at) damaged();
        f.seekg(std::streamoff(at));
        if (!f.read(reinterpret_cast<char*>(out), std::streamsize(n))) damaged();
    }
    std::ifstream f;
    uint64_t size = 0;
};

// The outer file system's bytes, decrypted. Its first 64 KiB, the header, are plain.
struct Decrypted : Reader {
    Decrypted(Reader& file, uint64_t start, const Digest& keys) : file(file), start(start), xts(keys) {}
    void read(uint64_t at, uint8_t* out, size_t n) override {
        const uint64_t first = at / Xts::Sector, last = (at + n + Xts::Sector - 1) / Xts::Sector;
        Bytes b = file.get(start + first * Xts::Sector, size_t(last - first) * Xts::Sector);
        for (uint64_t s = std::max<uint64_t>(first, 0x10000 / Xts::Sector); s < last; ++s)
            xts.decrypt(&b[size_t(s - first) * Xts::Sector], s);
        std::memcpy(out, &b[size_t(at - first * Xts::Sector)], n);
    }
    Reader& file;
    uint64_t start;
    Xts xts;
};

// One file system: its inodes and folders.
class Pfs {
public:
    struct Inode {
        uint64_t size = 0;
        uint32_t blocks = 0;
        uint64_t start = 0; // byte offset of its data, which is contiguous
    };
    struct Entry {
        uint32_t inode;
        bool folder;
        std::string name;
    };

    Pfs(Reader& image, uint64_t limit) : image_(image), limit_(limit) {
        const Bytes h = image.get(0, 0x80);
        if (le(&h[8], 8) != 20130315) throw Error("");
        const uint32_t mode = uint32_t(le(&h[0x1c], 2));
        block_ = uint32_t(le(&h[0x20], 4));
        const uint64_t inodes = le(&h[0x30], 8), inode_blocks = le(&h[0x40], 8);
        root_ = uint32_t(le(&h[0x48], 8));
        if (block_ < 0x1000 || block_ > 0x100000 || mode & 2 || inodes > 1'000'000 || inode_blocks > inodes || !inodes) damaged();
        // Signed file systems keep a hash before each block number.
        const bool hashed = mode & 1;
        const size_t size = hashed ? 0x2c8 : 0xa8, per_block = block_ / size;
        for (uint64_t b = 0; b < inode_blocks; ++b) {
            const Bytes d = image.get((1 + b) * block_, block_);
            for (size_t i = 0; i < per_block && nodes_.size() < inodes; ++i) {
                const uint8_t* p = &d[i * size];
                Inode n;
                n.size = le(p + 8, 8);
                n.blocks = uint32_t(le(p + 0x60, 4));
                const size_t step = hashed ? 36 : 4, first = 0x64 + (hashed ? 32 : 0);
                const int32_t start = le32s(p + first);
                // Runs are written in one piece: the next numbers count on, or are left out (-1, 0).
                for (size_t k = 1; k < std::min<size_t>(n.blocks, 12); ++k)
                    if (const int32_t next = le32s(p + first + k * step); next > 0 && next != start + int32_t(k))
                        throw Error("This package is laid out in a way the setup does not read. Extract it with another tool and choose the folder.");
                if (start < 0 || uint64_t(start) * block_ > limit_ || n.size > limit_) damaged();
                n.start = uint64_t(start) * block_;
                nodes_.push_back(n);
            }
        }
        if (nodes_.size() != inodes) damaged();
    }
    const Inode& node(uint32_t i) const {
        if (i >= nodes_.size()) damaged();
        return nodes_[i];
    }
    uint32_t root() const { return root_; }
    std::vector<Entry> list(uint32_t folder) {
        const Inode& n = node(folder);
        const uint64_t size = uint64_t(n.blocks) * block_;
        if (size > (64u << 20) || n.start + size > limit_) damaged();
        const Bytes d = image_.get(n.start, size_t(size));
        std::vector<Entry> out;
        for (size_t b = 0; b < d.size(); b += block_)
            for (size_t p = b; p + 16 <= b + block_;) {
                const uint32_t inode = uint32_t(le(&d[p], 4)), type = uint32_t(le(&d[p + 4], 4));
                const uint64_t name = le(&d[p + 8], 4), entry = le(&d[p + 12], 4);
                if (!entry) break;
                if (entry < 16 || p + entry > b + block_ || name > entry - 16) damaged();
                if (type == 2 || type == 3)
                    out.push_back({inode, type == 3, std::string(reinterpret_cast<const char*>(&d[p + 16]), size_t(name))});
                p += size_t(entry);
            }
        return out;
    }
    uint32_t find(uint32_t folder, const std::string& name) {
        for (const Entry& e : list(folder))
            if (e.name == name) return e.inode;
        damaged();
    }

private:
    Reader& image_;
    uint64_t limit_;
    uint32_t block_ = 0, root_ = 0;
    std::vector<Inode> nodes_;
};

// pfs_image.dat unpacked: a block at a time, the last few kept (small files share a block).
struct Unpacked : Reader {
    Unpacked(Reader& in, uint64_t start, uint64_t size) : in(in), start(start) {
        const Bytes h = in.get(start, 0x30);
        if (std::memcmp(h.data(), "PFSC", 4)) damaged();
        block = le(&h[0x10], 8);
        length = le(&h[0x28], 8);
        const uint64_t table = le(&h[0x18], 8);
        if (block != 0x10000 || length > (1ull << 40)) damaged();
        const size_t count = size_t((length + block - 1) / block) + 1;
        const Bytes t = in.get(start + table, count * 8);
        for (size_t i = 0; i < count; ++i) {
            offsets.push_back(le(&t[i * 8], 8));
            if (offsets[i] > size || (i && offsets[i] < offsets[i - 1])) damaged();
        }
    }
    const Bytes& at_block(uint64_t i) {
        for (auto& [n, b] : cache)
            if (n == i) return b;
        if (i + 1 >= offsets.size()) damaged();
        const uint64_t packed = offsets[size_t(i) + 1] - offsets[size_t(i)];
        Bytes out(static_cast<size_t>(block));
        if (packed == block) {
            in.read(start + offsets[size_t(i)], out.data(), out.size());
        } else if (packed && packed < block) {
            const Bytes z = in.get(start + offsets[size_t(i)], size_t(packed));
            mz_ulong n = mz_ulong(out.size());
            if (mz_uncompress(out.data(), &n, z.data(), mz_ulong(z.size())) != MZ_OK) damaged();
        } // anything else: a block of zeros
        auto& slot = cache[next++ % std::size(cache)];
        slot = {i, std::move(out)};
        return slot.second;
    }
    void read(uint64_t at, uint8_t* out, size_t n) override {
        if (at > length || n > length - at) damaged();
        while (n) {
            const Bytes& b = at_block(at / block);
            const size_t from = size_t(at % block), take = std::min(n, b.size() - from);
            std::memcpy(out, &b[from], take);
            at += take, out += take, n -= take;
        }
    }
    Reader& in;
    uint64_t start, block = 0, length = 0;
    std::vector<uint64_t> offsets;
    std::pair<uint64_t, Bytes> cache[4] = {{~0ull, {}}, {~0ull, {}}, {~0ull, {}}, {~0ull, {}}};
    size_t next = 0;
};

// --- the package's own table --------------------------------------------------------------------

struct Entry {
    uint32_t id, name, flags; // name: offset in the name table
    uint64_t offset, size;
};

struct Table {
    std::string content_id;
    uint64_t pfs = 0, pfs_size = 0;
    std::vector<Entry> entries;
};

Table read_table(File& f) {
    const Bytes h = f.get(0, 0x420);
    if (std::memcmp(h.data(), "\x7f"
                              "CNT",
                    4))
        throw Error("This file is not a PS4 package.");
    Table t;
    t.content_id.assign(reinterpret_cast<const char*>(&h[0x40]), 0x24);
    t.content_id.resize(std::strlen(t.content_id.c_str()));
    t.pfs = be(&h[0x410], 8);
    t.pfs_size = be(&h[0x418], 8);
    const uint64_t count = be(&h[0x10], 4), at = be(&h[0x18], 4);
    if (count > 4096) damaged();
    const Bytes e = f.get(at, size_t(count) * 32);
    for (size_t i = 0; i < count; ++i)
        t.entries.push_back({uint32_t(be(&e[i * 32], 4)), uint32_t(be(&e[i * 32 + 4], 4)), uint32_t(be(&e[i * 32 + 8], 4)), be(&e[i * 32 + 16], 4), be(&e[i * 32 + 20], 4)});
    return t;
}

// The text values of a param.sfo.
std::map<std::string, std::string> read_sfo(const Bytes& d) {
    std::map<std::string, std::string> out;
    if (d.size() < 20 || std::memcmp(d.data(), "\0PSF", 4)) return out;
    const uint64_t keys = le(&d[8], 4), data = le(&d[12], 4), count = le(&d[16], 4);
    for (uint64_t i = 0; i < count && 20 + (i + 1) * 16 <= d.size(); ++i) {
        const uint8_t* e = &d[size_t(20 + i * 16)];
        const uint64_t key = keys + le(e, 2), len = le(e + 4, 4), at = data + le(e + 12, 4);
        if (le(e + 2, 2) != 0x0204 || key >= d.size() || at > d.size() || len > d.size() - at) continue;
        const char* k = reinterpret_cast<const char*>(&d[size_t(key)]);
        std::string value(reinterpret_cast<const char*>(d.data()) + at, size_t(len));
        out[std::string(k, strnlen(k, size_t(d.size() - key)))] = value.substr(0, value.find('\0'));
    }
    return out;
}

// Where an entry goes in sce_sys: its name in the package's name table (entry 0x200), as a dump has
// it. Empty for the package's own bookkeeping (ids below 0x1000).
std::string sys_name(const Entry& e, const Bytes& names) {
    if (e.id < 0x1000 || e.name >= names.size()) return {};
    const char* at = reinterpret_cast<const char*>(&names[e.name]);
    return std::string(at, strnlen(at, names.size() - e.name));
}

// The file system's keys: from the content ID and the passcode, 32 zeros in a package made from a
// dump, and then from the seed in its header.
Digest file_system_keys(File& f, const Table& t) {
    auto append = [](Bytes& to, const auto& from) { to.insert(to.end(), from.begin(), from.end()); };
    Bytes id(t.content_id.begin(), t.content_id.end()), material, seed = {1, 0, 0, 0};
    id.resize(48);
    append(material, sha256({0, 0, 0, 1}));
    append(material, sha256(id));
    append(material, std::string(32, '0'));
    append(seed, f.get(t.pfs + 0x370, 16));
    return hmac(sha256(material), seed);
}

// The outer file system, with its pfs_image.dat in place. With the wrong keys what follows its plain
// header is noise.
std::unique_ptr<Pfs> open_outer(Reader& image, const Table& t) {
    try {
        auto outer = std::make_unique<Pfs>(image, t.pfs_size);
        outer->find(outer->find(outer->root(), "uroot"), "pfs_image.dat");
        return outer;
    } catch (const Error&) {
        throw Error("This package is still encrypted, so it cannot be opened. It has to be a decrypted (\"fake\") "
                    "package made from your own copy.");
    }
}

// A name from the package, safe to join to the output folder.
bool safe_name(const std::string& s) {
    return !s.empty() && s != "." && s != ".." && s.find_first_of("/\\:") == std::string::npos && s.find('\0') == std::string::npos;
}

fs::path utf8(const std::string& s) {
    return fs::path(std::u8string(s.begin(), s.end()));
}

} // namespace

bool is_package(const fs::path& file) {
    std::error_code ec;
    if (!fs::is_regular_file(file, ec)) return false;
    char m[4] = {};
    std::ifstream(file, std::ios::binary).read(m, 4);
    return !std::memcmp(m, "\x7f"
                           "CNT",
                        4);
}

namespace {
std::optional<Info> read_info(const fs::path& file);
}

// Kept while the file stays as it is: the setup asks again as its fields change.
std::optional<Info> info(const fs::path& file) {
    struct Known {
        uint64_t size;
        fs::file_time_type time;
        std::optional<Info> info;
    };
    static std::map<fs::path, Known> known;
    static std::mutex mutex;
    std::error_code ec, time_ec;
    const uint64_t size = fs::file_size(file, ec);
    const auto time = fs::last_write_time(file, time_ec);
    if (ec || time_ec) return std::nullopt;
    std::scoped_lock lock{mutex};
    if (auto it = known.find(file); it != known.end() && it->second.size == size && it->second.time == time) return it->second.info;
    return (known[file] = {size, time, read_info(file)}).info;
}

namespace {
std::optional<Info> read_info(const fs::path& file) {
    if (!is_package(file)) return std::nullopt;
    try {
        File f(file);
        const Table t = read_table(f);
        Info i;
        i.content_id = t.content_id;
        if (i.content_id.size() == 36) i.title_id = i.content_id.substr(7, 9), i.label = i.content_id.substr(20);
        for (const Entry& e : t.entries)
            if (e.id == 0x1000 && !(e.flags & 0x80000000) && e.size < (1u << 20)) {
                auto sfo = read_sfo(f.get(e.offset, size_t(e.size)));
                i.category = sfo["CATEGORY"];
                i.version = sfo["APP_VER"];
            }
        try {
            Decrypted image(f, t.pfs, file_system_keys(f, t));
            open_outer(image, t);
            i.open = true;
        } catch (const Error&) {
        }
        return i;
    } catch (const Error&) {
        return std::nullopt;
    }
}
} // namespace

void extract(const fs::path& file, const fs::path& folder, const Progress& progress) {
    File f(file);
    const Table t = read_table(f);
    if (!t.pfs || t.pfs + t.pfs_size > f.size) damaged();

    Decrypted outer_image(f, t.pfs, file_system_keys(f, t));
    std::unique_ptr<Pfs> outer = open_outer(outer_image, t);
    const Pfs::Inode image = outer->node(outer->find(outer->find(outer->root(), "uroot"), "pfs_image.dat"));
    Unpacked inner_image(outer_image, image.start, image.size);
    Pfs inner(inner_image, inner_image.length);

    // What to write: the inner file system's tree, then the sce_sys files kept in the package's table.
    struct Out {
        fs::path path;
        Reader* from;
        uint64_t at, size;
    };
    std::vector<Out> files;
    std::vector<fs::path> folders; // an empty one is kept, as in a dump
    uint64_t total = 0, done = 0;
    auto walk = [&](auto& self, uint32_t inode, const fs::path& to, int depth) -> void {
        if (depth > 32) damaged();
        for (const Pfs::Entry& e : inner.list(inode)) {
            if (!safe_name(e.name)) damaged();
            if (e.folder) {
                folders.push_back(to / utf8(e.name));
                self(self, e.inode, to / utf8(e.name), depth + 1);
            } else {
                const Pfs::Inode& n = inner.node(e.inode);
                files.push_back({to / utf8(e.name), &inner_image, n.start, n.size});
            }
        }
    };
    walk(walk, inner.find(inner.root(), "uroot"), folder, 0);
    Bytes names;
    for (const Entry& e : t.entries)
        if (e.id == 0x200 && e.size < (1u << 20)) names = f.get(e.offset, size_t(e.size));
    for (const Entry& e : t.entries) {
        if (e.flags & 0x80000000) continue; // still encrypted, and nothing the game needs
        fs::path to = folder / "sce_sys";
        std::string name = sys_name(e, names);
        if (name.empty()) continue;
        for (size_t slash; (slash = name.find('/')) != std::string::npos; name.erase(0, slash + 1)) {
            if (!safe_name(name.substr(0, slash))) damaged();
            to /= utf8(name.substr(0, slash));
        }
        if (!safe_name(name)) damaged();
        files.push_back({to / utf8(name), &f, e.offset, e.size});
    }
    for (const Out& o : files) total += o.size;

    std::error_code ec;
    fs::create_directories(folder, ec);
    if (const fs::space_info space = fs::space(folder, ec); !ec && space.available < total + (64u << 20))
        throw Error("Not enough free space: unpacking needs " + std::to_string((total >> 20) + 64) + " MB, and the drive has " +
                    std::to_string(space.available >> 20) + " MB.");
    for (const fs::path& d : folders) fs::create_directories(d, ec);
    Bytes buffer(1 << 20);
    for (const Out& o : files) {
        fs::create_directories(o.path.parent_path(), ec);
        std::ofstream out(o.path, std::ios::binary | std::ios::trunc);
        for (uint64_t at = 0; at < o.size;) {
            const size_t n = size_t(std::min<uint64_t>(buffer.size(), o.size - at));
            o.from->read(o.at + at, buffer.data(), n);
            out.write(reinterpret_cast<const char*>(buffer.data()), std::streamsize(n));
            at += n, done += n;
            if (progress && !progress(done, total)) throw Error("Stopped.");
        }
        out.close();
        if (!out) throw Error("A file could not be written. The drive may be full, or the folder protected.");
    }
}

} // namespace pkg
