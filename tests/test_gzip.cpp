// test_gzip.cpp -- the gzip writer a bug report packs its files with (#50,
// src/gzip.h): its output inflates back to the input, byte for byte, with the
// CRC-32 and length in its trailer right.
//
// The decoder is the tests' own (tests/ffb_inflate.h), proved first on gzip
// members Python's zlib wrote (gzip.GzipFile, mtime 0; the hex below), so a
// writer and a reader that were wrong the same way could not agree. The CRC
// check value 0xCBF43926 for "123456789" is the published one for CRC-32
// (ISO-HDLC, the gzip and zip CRC), and Python's zlib.crc32 gives the same.
#include "gzip.h"
#include "ffb_inflate.h"
#include "ffb_test.h"

#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

namespace {

std::string from_hex(const char* hex) {
    std::string out;
    for (const char* p = hex; p[0] && p[1]; p += 2) {
        auto v = [](char c) { return c <= '9' ? c - '0' : c - 'a' + 10; };
        out.push_back((char)(v(p[0]) << 4 | v(p[1])));
    }
    return out;
}

// The 40 lines Python compressed for the vectors below.
std::string forty_lines() {
    std::string t;
    char line[96];
    for (int i = 0; i < 40; ++i) {
        std::snprintf(line, sizeof(line), "[%04d] mewcoop trace line, peer host, frame %d ok\n", i, i * 7);
        t += line;
    }
    return t;
}

// gzip.GzipFile(compresslevel=9, mtime=0): one dynamic-Huffman block.
const char* kPyDynamic =
    "1f8b08000000000002ff8dd43b6a43311484e13eabd0025c68e6e8b91693c2181987c4b9e6c690eddb844c3faaf5571f678ef9f5ded36dfd9e"
    "b7ed9e1efbe9bcd2d7c7f73aa4fb5a7bba6e3f8f43baeca7db4a396d9f6fc7d77f98415740334051116641a8286e315454b388aaa29945a18a"
    "ee1653c5308bda544cb368f15fc015ef22874d2e73b8e643e670cda7cce19a4f99c33547163a5c7440eae8762276b8eca0dce1ba2304cf6c1f"
    "a2e4093b113ded73afb2a76b8f267c163b913e6dfd2e7ddafa43fab4f587f469eb4fe9d3d567967e647b54a51fb013e987ab4f4a3fecb50fe9"
    "873df721fd70f559a41fae3eabf4a3db89f4c3d567937ed8fafd4fff09830f5380e7070000";
// The same with filename "trace.log" (FNAME set), compresslevel 6.
const char* kPyNamed =
    "1f8b08080000000000ff74726163652e6c6f67008dd43b6e02411084e19c53cc0108b6aae779164480d0202c1b2f5a23f9fa2044e5d571ffd1"
    "a7eec3f29a63bacdfff3baded3633b9d67faf9fa9dfb749f734bd7f5efb14f97ed749b6949ebf7eef0da87193405340364156116848aec165d"
    "45318b282aaa5964aa686e315474b32855c5308b1a9f02ae7813396c7299c335ef32876b3e640ed77cc81cae3916a1c34507a40e571d103b5c"
    "7650ee70dd1182a70b8f2c79baf2c8a2a77dee45f674ed51854f171f55fab4f59bf469eb77e9d3d6efd2a7ad3fa44f579f8bf4c3d527a41fae"
    "3e21fd70f549e987fded43fa61bffb907eb8faccd20f579f45fae1eab3483f5c7d56e987addfdefa4f830f5380e7070000";
// compresslevel 0 of "stored block, no compression\n": one stored block.
const char* kPyStored = "1f8b08000000000000ff011d00e2ff73746f72656420626c6f636b2c206e6f20636f6d7072657373696f6e0a8bde30531d000000";

// A deterministic byte source (a 32-bit LCG, Numerical Recipes' constants).
std::string noise(std::size_t n, std::uint32_t seed) {
    std::string s(n, '\0');
    for (auto& c : s) { seed = seed * 1664525u + 1013904223u; c = (char)(seed >> 24); }
    return s;
}

// gzip_bytes(input) read back by the tests' decoder: the same bytes, and the
// member is the whole output.
bool round_trip(const std::string& input) {
    const std::vector<std::uint8_t> gz = ffb::gzip_bytes(input);
    const std::string gzs(gz.begin(), gz.end());
    std::string back;
    std::size_t used = 0;
    if (gzs.size() < 18 || (unsigned char)gzs[0] != 0x1f || (unsigned char)gzs[1] != 0x8b || gzs[2] != 8) return false;
    return ffb_test::gunzip(gzs, &back, &used) && back == input && used == gzs.size();
}

}  // namespace

int main() {
    std::printf("CRC-32 check value\n");
    const char* nine = "123456789";
    CHECK(ffb::crc32_update(0, (const std::uint8_t*)nine, 9) == 0xCBF43926u);
    CHECK(ffb_test::table_crc32((const std::uint8_t*)nine, 9) == 0xCBF43926u);
    // Fed in two parts, the same CRC.
    CHECK(ffb::crc32_update(ffb::crc32_update(0, (const std::uint8_t*)nine, 4), (const std::uint8_t*)nine + 4, 5) ==
          0xCBF43926u);

    std::printf("the tests' decoder reads what Python's zlib wrote\n");
    const std::string text = forty_lines();
    CHECK(text.size() == 2023);
    {
        std::string out; std::size_t used = 0;
        const std::string gz = from_hex(kPyDynamic);
        CHECK(ffb_test::gunzip(gz, &out, &used));
        CHECK(out == text);
        CHECK(used == gz.size());
    }
    {
        std::string out; std::size_t used = 0;
        const std::string gz = from_hex(kPyNamed);
        CHECK(ffb_test::gunzip(gz, &out, &used));
        CHECK(out == text);
        CHECK(used == gz.size());
    }
    {
        std::string out; std::size_t used = 0;
        const std::string gz = from_hex(kPyStored);
        CHECK(ffb_test::gunzip(gz, &out, &used));
        CHECK(out == "stored block, no compression\n");
    }
    {
        // A member followed by another: `used` stops at the first one's end.
        std::string out; std::size_t used = 0;
        const std::string one = from_hex(kPyStored);
        CHECK(ffb_test::gunzip(one + from_hex(kPyDynamic), &out, &used));
        CHECK(used == one.size());
    }
    {
        // The decoder refuses a wrong CRC and a wrong length (the same member
        // passes above), so it can say no.
        std::string gz = from_hex(kPyDynamic), out;
        std::size_t used = 0;
        gz[gz.size() - 8] ^= 1;
        CHECK(!ffb_test::gunzip(gz, &out, &used));
        gz = from_hex(kPyDynamic);
        gz[gz.size() - 4] ^= 1;
        CHECK(!ffb_test::gunzip(gz, &out, &used));
        CHECK(!ffb_test::gunzip(from_hex(kPyDynamic).substr(0, 100), &out, &used));
    }

    std::printf("gzip_bytes inflates back to its input\n");
    CHECK(round_trip(""));
    CHECK(round_trip("a"));
    CHECK(round_trip("ab"));
    CHECK(round_trip("abc"));
    CHECK(round_trip(text));
    {
        std::string all;
        for (int i = 0; i < 256; ++i) all.push_back((char)i);
        CHECK(round_trip(all + all + all));
    }
    CHECK(round_trip(std::string(100000, 'x')));              // runs of the longest match, 258
    CHECK(round_trip(noise(200000, 7)));                      // nothing to match
    {
        // A block repeated exactly one window (32768 bytes) later, then again
        // one byte further: the farthest distance deflate allows, and one past it.
        const std::string block = noise(32768, 11);
        CHECK(round_trip(block + block + "!" + block));
        // A log of 2 MB: matches all through it, long past the first window.
        std::string log;
        while (log.size() < 2 * 1024 * 1024) log += text + noise(300, (std::uint32_t)log.size());
        CHECK(round_trip(log));
    }

    std::printf("it compresses log text\n");
    {
        const std::vector<std::uint8_t> gz = ffb::gzip_bytes(text);
        CHECK(gz.size() < text.size() / 3);
        // The header: gzip, deflate, no flags, mtime 0, OS unknown.
        const std::vector<std::uint8_t> head = {0x1f, 0x8b, 8, 0, 0, 0, 0, 0, 0, 0xff};
        CHECK(std::vector<std::uint8_t>(gz.begin(), gz.begin() + 10) == head);
    }

    return ffb_test_result();
}
