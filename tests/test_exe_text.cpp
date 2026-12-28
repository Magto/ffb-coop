// test_exe_text.cpp -- the built exe holds no text "coopmods.com" (#74): the
// server's old name is gone from the launcher, and this fails when it comes
// back, from a table, a URL or a message. Each argument is one built exe
// (tests/CMakeLists.txt gives FFB Co-op.exe, and FFB Co-op - dev.exe when it is
// built). The name is looked for in any letter case, as 8-bit text and as
// UTF-16 in either byte order, which is every way a string constant is stored.
// The exe is read, never run.
//
// A search that finds nothing proves nothing alone, so the same search must
// also find "ffbcoop.com" in each exe, and the name in the samples below.
#include "ffb_test.h"

#include <cstddef>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

const char kOldName[] = "coopmods.com";
const char kName[]    = "ffbcoop.com";

unsigned char lower(unsigned char c) { return (c >= 'A' && c <= 'Z') ? (unsigned char)(c + 32) : c; }

struct Hit {
    std::size_t offset;
    const char* as;
};

// `word` as UTF-16: every letter two bytes, the zero byte after it
// (little-endian, what Windows uses) or before it (big-endian).
std::string utf16(const std::string& word, bool little_endian) {
    std::string out;
    for (char c : word) {
        if (!little_endian) out += '\0';
        out += c;
        if (little_endian) out += '\0';
    }
    return out;
}

// What both byte orders share: the letters with one zero byte between them.
std::string zero_between(const std::string& word) {
    const std::string le = utf16(word, true);
    return le.substr(0, le.size() - 1);
}

std::vector<Hit> find_text(const std::string& bytes, const std::string& word) {
    static const char* const kForms[] = {"8-bit text", "UTF-16"};
    std::vector<Hit> hits;
    for (int form = 0; form < 2; ++form) {
        const std::string needle = form == 0 ? word : zero_between(word);
        for (std::size_t i = 0; i + needle.size() <= bytes.size(); ++i) {
            std::size_t k = 0;
            while (k < needle.size() && lower((unsigned char)bytes[i + k]) == lower((unsigned char)needle[k])) ++k;
            if (k == needle.size()) hits.push_back({i, kForms[form]});
        }
    }
    return hits;
}

bool read_file(const char* path, std::string* out) {
    std::ifstream in(path, std::ios::binary);
    if (!in) return false;
    out->assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !in.bad();
}

void test_the_search() {
    std::printf("the search finds the name however it is stored, and nothing else\n");
    const std::string pad(40, '\x90');
    CHECK(find_text(pad + "coopmods.com" + pad, kOldName).size() == 1);
    CHECK(find_text(pad + "https://mewgenics.coopmods.com/update/" + pad, kOldName).size() == 1);
    CHECK(find_text(pad + "CoopMods.COM" + pad, kOldName).size() == 1);
    CHECK(find_text(pad + utf16("coopmods.com", true) + pad, kOldName).size() == 1);
    CHECK(find_text(pad + utf16("https://WWW.COOPMODS.COM/x", true) + pad, kOldName).size() == 1);
    CHECK(find_text(pad + utf16("coopmods.com", false) + pad, kOldName).size() == 1);
    CHECK(find_text(pad + utf16("https://www.CoopMods.com/x", false) + pad, kOldName).size() == 1);
    CHECK(find_text("coopmods.com", kOldName).size() == 1);                       // the whole file, no byte around it
    CHECK(find_text(pad + "coopmods.com" + pad, kOldName)[0].offset == 40);
    CHECK(find_text("coopmods.com and coopmods.com", kOldName).size() == 2);

    CHECK(find_text(pad + "ffbcoop.com" + pad, kOldName).empty());
    CHECK(find_text(pad + utf16("ffbcoop.com", true) + pad, kOldName).empty());
    CHECK(find_text(pad + utf16("ffbcoop.com", true) + pad, kName).size() == 1);
    CHECK(find_text(pad + "coopmods" + pad, kOldName).empty());                   // the key folder's name is not the server's
    CHECK(find_text(pad + "coopmods,com" + pad, kOldName).empty());
    CHECK(find_text(pad + "coopmods.co" , kOldName).empty());                     // cut off by the end of the file
    CHECK(find_text(std::string(), kOldName).empty());
}

void test_exe(const char* path) {
    std::printf("%s\n", path);
    std::string bytes;
    const bool read = read_file(path, &bytes);
    CHECK(read);
    if (!read) return;
    std::printf("  %zu bytes\n", bytes.size());
    // A Windows program, whole: not an empty or cut-off file that holds no text at all.
    CHECK(bytes.size() > 100000);
    CHECK(bytes.compare(0, 2, "MZ") == 0);
    // The search reads this file's strings: the name the exe does use is in it.
    CHECK(!find_text(bytes, kName).empty());

    const std::vector<Hit> hits = find_text(bytes, kOldName);
    for (const Hit& h : hits) std::printf("  \"%s\" at byte %zu (0x%zx), as %s\n", kOldName, h.offset, h.offset, h.as);
    CHECK(hits.empty());
}

}  // namespace

int main(int argc, char** argv) {
    test_the_search();
    // No exe named is a registration that checks nothing: a failure, never a pass.
    CHECK(argc > 1);
    for (int i = 1; i < argc; ++i) test_exe(argv[i]);
    return ffb_test_result();
}
