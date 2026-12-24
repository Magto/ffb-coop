// report.h -- a bug report's files, scrubbed, gzipped and sent to the shared
// launcher upload route (#50; the #80 plan, section 3; the route is
// Magto/ffbcoop-server modules/launcher-logs, its README "The protocol").
//
// Three steps, each its own function so the tests reach each one:
// - scrub_log takes this PC's user profile folder, user name and computer name
//   out of a file's text. The game's own crash log and Report.wer are written
//   by the game and Windows, not by the mod, and can hold C:\Users\<name>;
// - pack_report reads the files the player chose (the log finder's
//   candidates, src/log_finder.h), scrubs each, gzips each on its own
//   (src/gzip.h) and names it as the route takes it;
// - send_report sends them in one POST through Net::post and turns the answer
//   into a code or one plain line. Nothing is retried: the player decides.
// Nothing here prints; the screen that calls it shows the line.
#pragma once

#include "log_finder.h"
#include "net.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace ffb {

// What a report's files must not carry about this PC. UTF-8; an empty field is
// not looked for.
struct PcIdentity {
    std::string profile;                 // the user profile folder, e.g. C:\Users\Martin
    std::string user;                    // the user name, e.g. Martin
    std::vector<std::string> computer;   // the computer's names: NetBIOS and DNS host name
    unsigned ansi_code_page = 0;         // the names are also looked for in this code page; 0 is CP_ACP, the PC's own
};

#ifdef _WIN32
// This PC's: %USERPROFILE%, %USERNAME% and the NetBIOS and DNS host names.
PcIdentity this_pc_identity();
#endif

// What each is replaced with.
inline constexpr const char* kScrubProfile = "<home>";
inline constexpr const char* kScrubUser = "<user>";
inline constexpr const char* kScrubComputer = "<computer>";

// `bytes` with `who` taken out. A file that starts with the UTF-16LE byte order
// mark (Report.wer does) is turned into UTF-8 first; any other is scrubbed as
// the bytes it is. The profile folder is found with `\`, `/` or `\\` between
// its parts; a name only as a whole word (not inside a longer run of letters
// and digits). ASCII letters match without regard to case, as Windows compares
// names. On Windows the names are also looked for in this PC's ANSI code
// page's bytes (who.ansi_code_page), so a log written in that code page is
// scrubbed too; a name the code page cannot hold is skipped in that form.
std::string scrub_log(const std::string& bytes, const PcIdentity& who);

// The route's limits, checked before anything is sent. The route itself takes
// 32 MiB; the launcher stops at 30 (the issue's Done looks like).
inline constexpr std::size_t kMaxReportFiles = 20;
inline constexpr std::uint64_t kMaxReportBytes = 30ull * 1024 * 1024;   // the body: every file after the gzip
inline constexpr std::size_t kMaxReportNote = 500;                      // characters

struct ReportFile {
    std::string name;   // as sent: 1-96 of A-Z a-z 0-9 . _ -, ending .log.gz or .txt.gz
    std::string gz;     // one gzip member
};

// The name a candidate is sent under: its shown name with every character the
// route does not take turned into `_`, then `.gz` (`.txt.gz` when it is not a
// .log or .txt). A crash -- the game's crash log, Report.wer -- is named as the
// game's route takes it: `mewcoop_gamecrash_<name>` for mewgenics (the route
// takes a Mewgenics file whose name starts `mewcoop_`), `gamecrash_<name>`
// otherwise. Cut to 96 characters, the suffix kept.
std::string report_file_name(const std::string& game_id, const LogCandidate& file);

// Reads each of `chosen` (only its last tail_bytes when it has them), scrubs,
// gzips and names it; two names the same, without regard to case, get -2, -3
// before the suffix. -> false and one plain line in `*line` when there are
// none, more than kMaxReportFiles, or one cannot be read; nothing is packed then.
bool pack_report(const std::string& game_id, const std::vector<LogCandidate>& chosen, const PcIdentity& who,
                 std::vector<ReportFile>* out, std::string* line);

struct ReportAnswer {
    bool sent = false;    // stored: `code` is the player's code
    int status = 0;       // the HTTP status; 0 for no answer, or when nothing was sent
    bool posted = false;  // the POST went out (false: refused before sending)
    std::string code;     // e.g. MEW-7KQ2-H9TB
    std::string line;     // what the player sees, one line
};

// One POST of `files` (each already gzipped, in order) to `upload_url` for
// `game_id`, with `note` (what the player wrote; empty: none). Refused before
// sending, with a line, when there are no files or more than kMaxReportFiles,
// the body is over kMaxReportBytes, a name is not one the route takes, or the
// note is over kMaxReportNote characters once its whitespace is folded.
ReportAnswer send_report(Net& net, const std::string& upload_url, const std::string& game_id,
                         const std::vector<ReportFile>& files, const std::string& note);

// The note as sent: bytes that are not UTF-8 replaced by U+FFFD, runs of ASCII
// whitespace (line breaks too) folded to one space, the ends trimmed, then ASCII
// control characters dropped -- the route's own steps, in its order, so the
// route never counts more characters than this does.
std::string fold_note(const std::string& note);
// `s`'s UTF-8 code points.
std::size_t utf8_chars(const std::string& s);
// %XX for every byte but A-Z a-z 0-9 - . _ ~.
std::string url_encode(const std::string& s);

}  // namespace ffb
