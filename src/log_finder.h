// log_finder.h -- which log files a bug report offers, and which are ticked
// (#49, docs/SPEC.md "The logs block"; the #80 plan, section 2).
//
// find_logs reads only the folders a game's log rules name, under the roots
// given to it, and decides by file name, size and time alone: no file is
// opened. The roots are handed in, so tests/test_log_finder.cpp runs every rule
// against real temporary folders; log_roots builds them from the game folder,
// the channel and the user's known folders.
#pragma once

#include "channel.h"
#include "games.h"

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace ffb {

// What the roots of a "logs" block stand for on this PC. An empty path is a
// root this PC does not have: rules under it find nothing.
struct LogRoots {
    std::filesystem::path package;       // {package}: the channel's package folder
    std::filesystem::path appdata;       // {appdata}: %APPDATA%
    std::filesystem::path localappdata;  // {localappdata}: %LOCALAPPDATA%
    std::filesystem::path locallow;      // {locallow}: %USERPROFILE%\AppData\LocalLow
    // {wer}: every folder Windows Error Reporting keeps reports in. A rule under
    // {wer} is looked for in each.
    std::vector<std::filesystem::path> wer;
};

// The user's known folders, as Windows reports them; empty when unknown.
struct KnownFolders {
    std::filesystem::path appdata;
    std::filesystem::path localappdata;
    std::filesystem::path locallow;
    std::filesystem::path programdata;
};

// {package} is `game_folder`\<the channel's package folder> -- `FFB Co-op dev\`
// for the dev exe, never the public one's. {wer} is ReportArchive and
// ReportQueue under %ProgramData%\Microsoft\Windows\WER and under
// %LOCALAPPDATA%\Microsoft\Windows\WER, those that have a base.
LogRoots log_roots(const std::filesystem::path& game_folder, const Channel& channel,
                   const KnownFolders& known);

// The rules for what is listed and ticked.
inline constexpr std::size_t kMaxListedLogs = 10;
inline constexpr int kLogMaxAgeDays = 7;
inline constexpr int kCrashBeforeTraceMinutes = 1;

struct LogCandidate {
    std::filesystem::path path;  // the file
    // What the player sees: the part of the path the rule's `match` matched,
    // e.g. "mewcoop_trace_20261130-201455.log" or
    // "AppCrash_Mewgenics.exe_1a2b\Report.wer". UTF-8.
    std::string name;
    LogWhat what = LogWhat::Trace;
    std::uint64_t size = 0;                // bytes, the whole file
    std::filesystem::file_time_type time;  // last written
    std::uint64_t tail_bytes = 0;          // > 0: only the last tail_bytes are sent (the rule's tail_kb)
    bool ticked = false;                   // ticked by default
};

// The candidates for a report, newest first (by last write; equal times by
// path), at most kMaxListedLogs:
// - every regular file a rule matches, once, written no more than
//   kLogMaxAgeDays before `now` (a directory never matches; a folder that is
//   missing or cannot be read finds nothing and is no error);
// - ticked: the newest trace listed; every crash listed whose last write is no
//   earlier than kCrashBeforeTraceMinutes before that trace was created (none
//   when no trace is listed); every boot log listed.
std::vector<LogCandidate> find_logs(const GameLogs& rules, const LogRoots& roots,
                                    std::filesystem::file_time_type now);

// `*` matches any run of characters, every other character itself, without
// regard to ASCII case (as Windows compares names).
bool log_name_matches(const std::string& pattern, const std::string& name);

}  // namespace ffb
