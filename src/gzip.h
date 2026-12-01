// gzip.h -- a small gzip writer for a bug report's files (#50).
//
// The shared launcher upload route (Magto/ffbcoop-server modules/launcher-logs)
// takes each file gzipped on its own, and the launcher links no zlib, so this
// is the encoder: LZ77 over a 32 KB window with a bounded hash chain, then one
// fixed-Huffman deflate block (RFC 1951 3.2.6), inside a gzip member (RFC 1952).
// Fixed codes cost a few percent against dynamic ones on log text and need no
// tree building -- the whole thing is the tables below. tests/test_gzip.cpp
// inflates the output with its own decoder and checks the CRC.
//
// Ported from Magto/mewgenics-coop src/core/mewcoop_gzip.h at 73c248fb2 (#837),
// under the MIT licence that repo carried then (Copyright (c) 2026 SanTertrust;
// Copyright (c) 2026 Martin Strålenhielm for the Mewgenics Coop fork; the
// licence text is in THIRD-PARTY-NOTICES.md). What changed: the namespace; the
// input is any bytes, not only a std::string; and the hash chain is a ring of
// one window instead of one entry per input byte, so a 64 MiB log costs 128 KB
// of chain, not 256 MB -- the same matches, because a candidate further back
// than the window is never followed.
//
// Header-only and pure (no Win32, no allocation beyond the vectors).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ffb {

// CRC-32 (IEEE 802.3, reflected, poly 0xEDB88320) -- the one gzip's trailer
// carries. crc32_update(0, "123456789", 9) == 0xCBF43926.
inline std::uint32_t crc32_update(std::uint32_t crc, const std::uint8_t* p, std::size_t n) {
    crc = ~crc;
    for (std::size_t i = 0; i < n; ++i) {
        crc ^= p[i];
        for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

namespace gz_detail {

struct BitWriter {
    std::vector<std::uint8_t>& out;
    std::uint32_t acc = 0;
    int           nbits = 0;
    explicit BitWriter(std::vector<std::uint8_t>& o) : out(o) {}
    // `n` bits of `v`, least significant first -- deflate's order for
    // everything except Huffman codes.
    void bits(std::uint32_t v, int n) {
        acc |= (v & ((1u << n) - 1u)) << nbits;
        nbits += n;
        while (nbits >= 8) { out.push_back((std::uint8_t)acc); acc >>= 8; nbits -= 8; }
    }
    // A Huffman code goes most significant bit first, so it is reversed into
    // the LSB-first stream.
    void code(std::uint32_t c, int n) {
        std::uint32_t r = 0;
        for (int i = 0; i < n; ++i) r |= ((c >> i) & 1u) << (n - 1 - i);
        bits(r, n);
    }
    void flush() { if (nbits > 0) { out.push_back((std::uint8_t)acc); acc = 0; nbits = 0; } }
};

// The fixed literal/length code, RFC 1951 3.2.6.
inline void lit(BitWriter& w, std::uint32_t sym) {
    if (sym < 144)      w.code(0x30 + sym, 8);
    else if (sym < 256) w.code(0x190 + (sym - 144), 9);
    else if (sym < 280) w.code(sym - 256, 7);
    else                w.code(0xC0 + (sym - 280), 8);
}

constexpr std::uint16_t kLenBase[29]  = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
constexpr std::uint8_t  kLenExtra[29] = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
constexpr std::uint16_t kDistBase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,
                                         2049,3073,4097,6145,8193,12289,16385,24577};
constexpr std::uint8_t  kDistExtra[30]= {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};

inline void match(BitWriter& w, std::uint32_t len, std::uint32_t dist) {
    int li = 28;
    while (kLenBase[li] > len) --li;
    lit(w, 257 + (std::uint32_t)li);
    if (kLenExtra[li]) w.bits(len - kLenBase[li], kLenExtra[li]);
    int di = 29;
    while (kDistBase[di] > dist) --di;
    w.code((std::uint32_t)di, 5);
    if (kDistExtra[di]) w.bits(dist - kDistBase[di], kDistExtra[di]);
}

}  // namespace gz_detail

// Raw deflate (no zlib or gzip framing) of [p, p+n), one final fixed block.
inline void deflate_fixed(const std::uint8_t* p, std::size_t n, std::vector<std::uint8_t>& out) {
    using namespace gz_detail;
    constexpr std::uint32_t kWindow = 32768, kMinMatch = 3, kMaxMatch = 258, kChain = 48;
    constexpr std::uint32_t kHashBits = 15, kHashSize = 1u << kHashBits, kNone = 0xFFFFFFFFu;
    BitWriter w(out);
    w.bits(1, 1);          // BFINAL
    w.bits(1, 2);          // BTYPE = 01, fixed Huffman
    // prev[i % kWindow] is the previous position with i's hash. A slot is
    // overwritten only by the position one window later, and a candidate is
    // read only while it is within one window of the current position, which
    // that later position has not reached yet.
    std::vector<std::uint32_t> head(kHashSize, kNone), prev(kWindow, kNone);
    auto hash = [&](std::size_t i) {
        return (((std::uint32_t)p[i] << 10) ^ ((std::uint32_t)p[i + 1] << 5) ^ p[i + 2]) & (kHashSize - 1);
    };
    auto insert = [&](std::size_t i) {
        if (i + kMinMatch > n) return;
        const std::uint32_t h = hash(i);
        prev[i & (kWindow - 1)] = head[h];
        head[h] = (std::uint32_t)i;
    };
    std::size_t i = 0;
    while (i < n) {
        std::uint32_t best_len = 0, best_dist = 0;
        if (i + kMinMatch <= n) {
            std::uint32_t cand = head[hash(i)];
            const std::size_t limit = (n - i) < kMaxMatch ? (n - i) : kMaxMatch;
            for (std::uint32_t steps = 0; cand != kNone && steps < kChain; ++steps) {
                const std::size_t dist = i - cand;
                if (dist > kWindow) break;
                std::size_t l = 0;
                while (l < limit && p[cand + l] == p[i + l]) ++l;
                if (l > best_len) { best_len = (std::uint32_t)l; best_dist = (std::uint32_t)dist; if (l == limit) break; }
                cand = prev[cand & (kWindow - 1)];
            }
        }
        if (best_len >= kMinMatch) {
            match(w, best_len, best_dist);
            for (std::uint32_t k = 0; k < best_len; ++k) insert(i + k);
            i += best_len;
        } else {
            lit(w, p[i]);
            insert(i);
            ++i;
        }
    }
    lit(w, 256);           // end of block
    w.flush();
}

// One gzip member holding [data, data+n): header (no name, mtime 0, OS
// unknown), the deflate stream, CRC-32 and the length mod 2^32.
inline std::vector<std::uint8_t> gzip_bytes(const void* data, std::size_t n) {
    std::vector<std::uint8_t> out = {0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 0xff};
    const std::uint8_t* p = static_cast<const std::uint8_t*>(data);
    deflate_fixed(p, n, out);
    const std::uint32_t crc = crc32_update(0, p, n);
    const std::uint32_t len = (std::uint32_t)n;
    for (int k = 0; k < 4; ++k) out.push_back((std::uint8_t)(crc >> (8 * k)));
    for (int k = 0; k < 4; ++k) out.push_back((std::uint8_t)(len >> (8 * k)));
    return out;
}

inline std::vector<std::uint8_t> gzip_bytes(const std::string& text) {
    return gzip_bytes(text.data(), text.size());
}

}  // namespace ffb
