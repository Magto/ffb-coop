// test_exe_stamp.cpp -- the built exe carries no build time (#76), so building
// the same source again in the same folder gives the same file. The linker's
// /Brepro switch puts a fingerprint of the content where the build time goes,
// and says so with a "repro" entry in the exe's debug directory; this fails when
// that entry is missing. Each argument is one built exe (tests/CMakeLists.txt).
// The exe is read, never run. That two builds really are the same file is what
// tools/vm_release_build.sh checks, for every release.
#include "ffb_test.h"

#include <windows.h>

#include <cstddef>
#include <cstring>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

namespace {

const DWORD kRepro = 16;   // IMAGE_DEBUG_TYPE_REPRO

// Copies a T out of the file at `at`; false when the file ends before it.
template <class T>
bool read_at(const std::string& bytes, std::size_t at, T* out) {
    if (at > bytes.size() || bytes.size() - at < sizeof(T)) return false;
    std::memcpy(out, bytes.data() + at, sizeof(T));
    return true;
}

// The types of the exe's debug directory entries; false when it is not a whole x64 exe.
bool debug_types(const std::string& bytes, std::vector<DWORD>* types) {
    IMAGE_DOS_HEADER dos;
    IMAGE_NT_HEADERS64 nt;
    if (!read_at(bytes, 0, &dos) || dos.e_magic != IMAGE_DOS_SIGNATURE || dos.e_lfanew < 0) return false;
    if (!read_at(bytes, (std::size_t)dos.e_lfanew, &nt) || nt.Signature != IMAGE_NT_SIGNATURE) return false;
    if (nt.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
    const IMAGE_DATA_DIRECTORY dir = nt.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_DEBUG];
    if (dir.Size == 0) return true;

    const std::size_t sections = (std::size_t)dos.e_lfanew + offsetof(IMAGE_NT_HEADERS64, OptionalHeader) +
                                 nt.FileHeader.SizeOfOptionalHeader;
    for (WORD i = 0; i < nt.FileHeader.NumberOfSections; ++i) {
        IMAGE_SECTION_HEADER s;
        if (!read_at(bytes, sections + i * sizeof(s), &s)) return false;
        if (dir.VirtualAddress < s.VirtualAddress || dir.VirtualAddress - s.VirtualAddress >= s.SizeOfRawData) continue;
        const std::size_t at = (std::size_t)s.PointerToRawData + (dir.VirtualAddress - s.VirtualAddress);
        for (std::size_t k = 0; k < dir.Size / sizeof(IMAGE_DEBUG_DIRECTORY); ++k) {
            IMAGE_DEBUG_DIRECTORY entry;
            if (!read_at(bytes, at + k * sizeof(entry), &entry)) return false;
            types->push_back(entry.Type);
        }
        return true;
    }
    return false;
}

void test_exe(const char* path) {
    std::printf("%s\n", path);
    std::ifstream in(path, std::ios::binary);
    CHECK(in.good());
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    std::vector<DWORD> types;
    const bool whole_exe = debug_types(bytes, &types);
    CHECK(whole_exe);
    bool repro = false;
    for (DWORD t : types) {
        std::printf("  debug directory entry of type %lu\n", t);
        if (t == kRepro) repro = true;
    }
    CHECK(repro);
}

}  // namespace

int main(int argc, char** argv) {
    // No exe named is a registration that checks nothing: a failure, never a pass.
    CHECK(argc > 1);
    for (int i = 1; i < argc; ++i) test_exe(argv[i]);
    return ffb_test_result();
}
