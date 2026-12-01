// app_screens.h -- the pieces src/app.cpp's start flow and
// src/report_screen.cpp's Report a bug screen (#51) both use: the error
// screens, and reading and writing a whole file in the package folder.
// Internal to those two files; see app.h for what each screen says.
#pragma once

#include "app.h"
#include "games.h"

#include <string>
#include <vector>

namespace ffb {
namespace screens {

// `lines` on err, then "Press any key to exit." and a key press. -> 1.
int error_screen(AppIo& io, const std::vector<std::string>& lines);
// "Could not find a FFB modded game in <folder>" ... -> 1.
int none_screen(const AppInput& in, AppIo& io, const std::vector<GameEntry>& games);
// "Found more than one FFB modded game in <folder>: ..." -> 1.
int many_screen(const AppInput& in, AppIo& io, const std::vector<GameEntry>& matches);

// <game folder>\<name>, UTF-8.
std::string join_path(const std::string& dir, const std::string& name);
// The channel's package folder, UTF-8.
std::string package_dir(const AppInput& in);
// A whole file, as bytes. `path` is UTF-8. -> false when it cannot be read.
bool read_text(const std::string& path, std::string* out);
// Written to <path>.new and moved over, so a start that dies halfway never
// leaves a torn file. -> false when it could not be written.
bool write_text(const std::string& path, const std::string& text);

}  // namespace screens
}  // namespace ffb
