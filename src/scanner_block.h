// scanner_block.h -- the one check for "a virus scanner blocked this file"
// (#75, #80), and the words the player is told so in. No Windows header, so the
// plain C++ files and their tests can use it.
#pragma once

#include <system_error>

namespace ffb {

// ERROR_VIRUS_INFECTED in winerror.h: Windows refused the file as a virus or
// unwanted software. Only this code counts; every other one is some other failure.
inline bool scanner_blocked(unsigned long windows_error) { return windows_error == 225; }

// The same for a std::filesystem error, which on Windows holds Windows' own code.
inline bool scanner_blocked(const std::error_code& ec) {
    return ec.category() == std::system_category() && scanner_blocked((unsigned long)ec.value());
}

// Ends a "could not ..." line that has just named the file.
inline const char* const kScannerBlockedIt = " -- a virus scanner on this PC blocked it";

}  // namespace ffb
