// games.h -- games.json, parsed and validated (docs/SPEC.md, "games.json").
//
// A plain function over the file's text: no network, no disk, so every
// validation rule is a unit test (tests/test_games.cpp). One broken rule makes
// the whole file invalid -- the caller never gets part of a file. The one
// exception is a game's optional "logs" block (#49): a broken one costs that
// game its bug report and nothing else (GameEntry::logs_error).
#pragma once
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ffb {

// The launcher's own update block.
struct LauncherInfo {
    std::string version;  // MAJOR.MINOR.PATCH
    std::string url;      // absolute https://
    std::string sha256;   // 64 hex digits, as sent
    std::uint64_t size = 0;
};

// --- a game's log rules (#49, docs/SPEC.md "The logs block") -----------------
//
// Where a game's mod and the game itself write the logs a bug report sends.
// Read from the optional "logs" block of a game entry; src/log_finder.h turns
// them into the files on this PC.

// What a log file is, which decides whether it is ticked by default.
enum class LogWhat { Trace, Boot, Crash };

// One "files" entry. `in` and `match` are as validated: backslash-separated
// segments, `in` opening with one of the roots ({package}, {appdata},
// {localappdata}, {locallow}, {wer}), every other segment a plain name in which
// `*` stands for any run of characters. `match`'s last segment names files, any
// segment before it subfolders.
struct LogFileRule {
    std::string in;            // e.g. "{package}\\logs"
    std::string match;         // e.g. "mewcoop_trace_*.log"
    LogWhat what = LogWhat::Trace;
    std::uint64_t tail_kb = 0;  // > 0: only the file's last tail_kb KiB are sent; 0: all of it
};

struct GameLogs {
    std::string kind;    // the upload protocol: one of kLogUploadKinds
    std::string upload;  // absolute https://
    std::vector<LogFileRule> files;  // at least one
};

// The upload protocols this launcher speaks. A "logs" block naming any other
// kind gives that game no report.
extern const char* const kLogUploadKinds[];
extern const std::size_t kLogUploadKindCount;

struct GameEntry {
    std::string id;
    std::string name;
    std::string exe;       // plain file name ending in .exe
    std::uint64_t steam_appid = 0;
    std::string manifest;  // absolute https://
    std::string launcher;  // plain file name ending in .exe
    // The "logs" block. Optional, and never makes the file invalid: a game
    // without one, or with one that breaks a rule, simply has no bug report.
    bool has_logs = false;  // true: `logs` holds a valid block
    GameLogs logs;          // when has_logs
    // When the block is present but broken: why, naming the field, e.g.
    // "games[0].logs.kind: \"x\" is not an upload this launcher knows". "" otherwise.
    std::string logs_error;
};

struct GamesJson {
    // What the file says it is (#23, signature.h): "" when it has no "signed_as".
    // Optional here, so a games.json kept by an older launcher still reads
    // offline; the start flow requires it on a fetched file.
    std::string signed_as;
    LauncherInfo launcher;
    std::vector<GameEntry> games;
};

struct GamesJsonResult {
    bool ok = false;
    std::string error;  // when !ok: what is wrong, naming the field, e.g. "games[0].exe: missing"
    GamesJson value;    // when ok
};

// Parses and validates games.json. The only schema this launcher reads is 1.
GamesJsonResult parse_games_json(const std::string& text);

// Parses "MAJOR.MINOR.PATCH" (each part a non-negative decimal integer, no sign)
// into out[0..2]. False on anything else. Newer is compared part by part as numbers.
bool parse_version(const std::string& s, std::uint64_t out[3]);

}  // namespace ffb
