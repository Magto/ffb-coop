// ffb_inflate.h -- a gzip reader for the tests only (#50): the launcher writes
// gzip (src/gzip.h) but never reads it, so the tests bring their own decoder to
// check that what it writes is real gzip.
//
// Written from RFC 1951 and RFC 1952, in the shape of Mark Adler's puff (the
// zlib distribution's reference inflater): stored, fixed and dynamic blocks,
// every gzip header flag, the CRC-32 and length trailer. Its CRC is table-driven
// and its own, so a wrong CRC in src/gzip.h is not checked against itself.
// tests/test_gzip.cpp proves this reader on members Python's zlib wrote before
// it reads anything the launcher wrote.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

namespace ffb_test {

inline std::uint32_t table_crc32(const std::uint8_t* p, std::size_t n) {
    static std::uint32_t table[256];
    static bool made = false;
    if (!made) {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            table[i] = c;
        }
        made = true;
    }
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < n; ++i) c = table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

class Inflater {
public:
    Inflater(const std::uint8_t* in, std::size_t n) : in_(in), n_(n) {}

    // One gzip member from the start of the input. -> true when the header,
    // every block and the trailer (CRC-32 and length) check out; `*used` is the
    // bytes the member took, so the caller sees what follows it.
    bool gunzip(std::string* out, std::size_t* used) {
        out_.clear();
        if (n_ < 18 || in_[0] != 0x1f || in_[1] != 0x8b || in_[2] != 8) return false;
        const std::uint8_t flg = in_[3];
        if (flg & 0xE0) return false;
        pos_ = 10;
        if (flg & 4) {                                     // FEXTRA
            if (pos_ + 2 > n_) return false;
            pos_ += 2 + (in_[pos_] | (std::size_t)in_[pos_ + 1] << 8);
        }
        for (int f : {8, 16})                              // FNAME, FCOMMENT
            if (flg & f) { while (pos_ < n_ && in_[pos_] != 0) ++pos_; ++pos_; }
        if (flg & 2) pos_ += 2;                            // FHCRC
        if (pos_ > n_) return false;
        bitbuf_ = 0; bitcnt_ = 0; err_ = false;
        int last;
        do {
            last = bits(1);
            const int type = bits(2);
            bool ok = false;
            if (type == 0) ok = stored();
            else if (type == 1) ok = fixed();
            else if (type == 2) ok = dynamic();
            if (!ok || err_) return false;
        } while (!last);
        if (pos_ + 8 > n_) return false;                   // the trailer starts on a byte
        std::uint32_t crc = 0, len = 0;
        for (int k = 0; k < 4; ++k) crc |= (std::uint32_t)in_[pos_ + k] << (8 * k);
        for (int k = 0; k < 4; ++k) len |= (std::uint32_t)in_[pos_ + 4 + k] << (8 * k);
        pos_ += 8;
        if (crc != table_crc32((const std::uint8_t*)out_.data(), out_.size())) return false;
        if (len != (std::uint32_t)out_.size()) return false;
        *out = out_;
        *used = pos_;
        return true;
    }

private:
    struct Huffman { short count[16]; short symbol[288]; };

    int bits(int need) {
        std::uint32_t val = bitbuf_;
        while (bitcnt_ < need) {
            if (pos_ >= n_) { err_ = true; return 0; }
            val |= (std::uint32_t)in_[pos_++] << bitcnt_;
            bitcnt_ += 8;
        }
        bitbuf_ = val >> need;
        bitcnt_ -= need;
        return (int)(val & ((1u << need) - 1u));
    }

    bool stored() {
        bitbuf_ = 0; bitcnt_ = 0;
        if (pos_ + 4 > n_) return false;
        const unsigned len = in_[pos_] | (unsigned)in_[pos_ + 1] << 8;
        const unsigned nlen = in_[pos_ + 2] | (unsigned)in_[pos_ + 3] << 8;
        pos_ += 4;
        if (len != (~nlen & 0xFFFFu) || pos_ + len > n_) return false;
        out_.append((const char*)in_ + pos_, len);
        pos_ += len;
        return true;
    }

    int decode(const Huffman& h) {
        int code = 0, first = 0, index = 0;
        for (int len = 1; len <= 15; ++len) {
            code |= bits(1);
            if (err_) return -1;
            const int count = h.count[len];
            if (code - count < first) return h.symbol[index + (code - first)];
            index += count;
            first += count;
            first <<= 1;
            code <<= 1;
        }
        return -1;
    }

    // -> false when the lengths are over-subscribed (an incomplete code is allowed,
    // as deflate allows one for a single distance code).
    static bool construct(Huffman& h, const short* length, int n) {
        for (int len = 0; len < 16; ++len) h.count[len] = 0;
        for (int s = 0; s < n; ++s) h.count[length[s]]++;
        if (h.count[0] == n) return true;
        int left = 1;
        for (int len = 1; len < 16; ++len) {
            left <<= 1;
            left -= h.count[len];
            if (left < 0) return false;
        }
        short offs[16];
        offs[1] = 0;
        for (int len = 1; len < 15; ++len) offs[len + 1] = (short)(offs[len] + h.count[len]);
        for (int s = 0; s < n; ++s)
            if (length[s] != 0) h.symbol[offs[length[s]]++] = (short)s;
        return true;
    }

    bool codes(const Huffman& lencode, const Huffman& distcode) {
        static const short lbase[29] = {3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258};
        static const short lext[29]  = {0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0};
        static const short dbase[30] = {1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,1025,1537,
                                        2049,3073,4097,6145,8193,12289,16385,24577};
        static const short dext[30]  = {0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13};
        for (;;) {
            int sym = decode(lencode);
            if (sym < 0) return false;
            if (sym < 256) { out_.push_back((char)sym); continue; }
            if (sym == 256) return true;
            sym -= 257;
            if (sym >= 29) return false;
            const int len = lbase[sym] + bits(lext[sym]);
            const int dsym = decode(distcode);
            if (dsym < 0 || dsym >= 30) return false;
            const std::size_t dist = (std::size_t)(dbase[dsym] + bits(dext[dsym]));
            if (err_ || dist > out_.size()) return false;
            for (int k = 0; k < len; ++k) out_.push_back(out_[out_.size() - dist]);
        }
    }

    bool fixed() {
        Huffman lencode, distcode;
        short lengths[288];
        int s = 0;
        for (; s < 144; ++s) lengths[s] = 8;
        for (; s < 256; ++s) lengths[s] = 9;
        for (; s < 280; ++s) lengths[s] = 7;
        for (; s < 288; ++s) lengths[s] = 8;
        construct(lencode, lengths, 288);
        for (s = 0; s < 30; ++s) lengths[s] = 5;
        construct(distcode, lengths, 30);
        return codes(lencode, distcode);
    }

    bool dynamic() {
        static const short order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
        const int nlen = bits(5) + 257, ndist = bits(5) + 1, ncode = bits(4) + 4;
        if (err_ || nlen > 286 || ndist > 30) return false;
        short lengths[320];
        int index = 0;
        for (; index < ncode; ++index) lengths[order[index]] = (short)bits(3);
        for (; index < 19; ++index) lengths[order[index]] = 0;
        Huffman lencode, distcode;
        if (err_ || !construct(lencode, lengths, 19)) return false;
        index = 0;
        while (index < nlen + ndist) {
            int sym = decode(lencode);
            if (sym < 0) return false;
            if (sym < 16) { lengths[index++] = (short)sym; continue; }
            short len = 0;
            if (sym == 16) {
                if (index == 0) return false;
                len = lengths[index - 1];
                sym = 3 + bits(2);
            } else if (sym == 17) {
                sym = 3 + bits(3);
            } else {
                sym = 11 + bits(7);
            }
            if (err_ || index + sym > nlen + ndist) return false;
            while (sym--) lengths[index++] = len;
        }
        if (lengths[256] == 0) return false;
        if (!construct(lencode, lengths, nlen)) return false;
        if (!construct(distcode, lengths + nlen, ndist)) return false;
        return codes(lencode, distcode);
    }

    const std::uint8_t* in_;
    std::size_t         n_;
    std::size_t         pos_ = 0;
    std::uint32_t       bitbuf_ = 0;
    int                 bitcnt_ = 0;
    bool                err_ = false;
    std::string         out_;
};

// One gzip member at the start of `gz`. -> true and its contents when it
// checks out; `*used` is the bytes it took.
inline bool gunzip(const std::string& gz, std::string* out, std::size_t* used) {
    Inflater f((const std::uint8_t*)gz.data(), gz.size());
    return f.gunzip(out, used);
}

}  // namespace ffb_test
