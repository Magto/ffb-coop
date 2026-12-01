// report_screen.cpp -- the Report a bug screen, `FFB Co-op.exe --report` (#51;
// docs/SPEC.md "Report a bug"; the #80 plan, section 2). See run_report in app.h.
//
//   1. The game: found in the game folder from the games.json kept in the
//      package folder by the last start. Nothing is fetched to list the logs.
//   2. Its logs: the log finder's candidates (src/log_finder.h), listed with
//      the default ticks; the player types a number to tick or untick one,
//      Enter to go on, Q to quit.
//   3. The ticked files packed (src/report.h): a file that cannot be read, or
//      a set over the size limit, says so and goes back to the list.
//   4. The note, folded as the route folds it and cut to 500 characters.
//   5. One upload. The code is shown and put on the clipboard; any other
//      answer is one line. Nothing is sent again by itself.
#include "app.h"
#include "app_screens.h"

#include "finder.h"
#include "games.h"
#include "log_finder.h"
#include "report.h"

#include <chrono>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace ffb {

using namespace screens;

namespace {

// "512 B", "12 KB", "3.2 MB": what the player reads beside a file.
std::string size_text(std::uint64_t bytes) {
    if (bytes < 1024) return std::to_string(bytes) + " B";
    if (bytes < 1024 * 1024) return std::to_string((bytes + 1023) / 1024) + " KB";
    const std::uint64_t tenths = (bytes * 10 + 512 * 1024) / (1024 * 1024);
    return std::to_string(tenths / 10) + "." + std::to_string(tenths % 10) + " MB";
}

// "just now", "12 min ago", "3 h ago", "1 day ago", "6 days ago". Relative to
// `now`, so it needs no time zone; the finder lists nothing older than 7 days.
std::string age_text(fs::file_time_type time, fs::file_time_type now) {
    const long long min = std::chrono::duration_cast<std::chrono::minutes>(now - time).count();
    if (min < 1) return "just now";
    if (min < 60) return std::to_string(min) + " min ago";
    if (min < 24 * 60) return std::to_string(min / 60) + " h ago";
    const long long days = min / (24 * 60);
    return std::to_string(days) + (days == 1 ? " day ago" : " days ago");
}

const char* what_text(LogWhat what) {
    switch (what) {
    case LogWhat::Trace: return "mod trace";
    case LogWhat::Boot:  return "mod boot log";
    case LogWhat::Crash: return "game crash";
    }
    return "log";
}

// What is sent of a candidate: all of it, or its last tail_bytes.
std::uint64_t sent_bytes(const LogCandidate& c) {
    return c.tail_bytes > 0 && c.tail_bytes < c.size ? c.tail_bytes : c.size;
}

// "  [x]  1  mewcoop_trace_20261130-201455.log  (mod trace, 3.2 MB, 12 min ago)"
std::string candidate_line(std::size_t n, const LogCandidate& c, fs::file_time_type now) {
    std::string size = size_text(sent_bytes(c));
    if (c.tail_bytes > 0 && c.tail_bytes < c.size) size = "last " + size;
    std::string num = std::to_string(n);
    if (num.size() < 2) num = " " + num;
    return std::string("  [") + (c.ticked ? "x" : " ") + "] " + num + "  " + c.name + "  (" + what_text(c.what) +
           ", " + size + ", " + age_text(c.time, now) + ")";
}

void show_list(AppIo& io, const std::vector<LogCandidate>& files, fs::file_time_type now) {
    for (std::size_t i = 0; i < files.size(); ++i) io.out(candidate_line(i + 1, files[i], now));
    io.out("Type a number to tick or untick it, Enter to go on, Q to quit.");
}

std::string trim(const std::string& s) {
    const std::size_t a = s.find_first_not_of(" \t\r\n");
    if (a == std::string::npos) return std::string();
    return s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1);
}

// 1..n from what was typed, or 0 when it is not one.
std::size_t typed_number(const std::string& s, std::size_t n) {
    if (s.empty() || s.size() > 3) return 0;
    std::size_t v = 0;
    for (char c : s) {
        if (c < '0' || c > '9') return 0;
        v = v * 10 + static_cast<std::size_t>(c - '0');
    }
    return v >= 1 && v <= n ? v : 0;
}

// The first `max` UTF-8 code points of `s` (whole characters only).
std::string first_chars(const std::string& s, std::size_t max) {
    std::size_t i = 0, chars = 0;
    while (i < s.size() && chars < max) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        std::size_t len = c < 0x80 ? 1 : (c >> 5) == 0x6 ? 2 : (c >> 4) == 0xE ? 3 : (c >> 3) == 0x1E ? 4 : 1;
        if (i + len > s.size()) len = s.size() - i;
        i += len;
        ++chars;
    }
    return s.substr(0, i);
}

const char* const kNothingSent = "Nothing was sent.";

}  // namespace

int run_report(const AppInput& in, AppIo& io) {
    const std::string exe = in.exe_file.empty() ? in.channel->exe_name : in.exe_file;

    // --- 1. the game, from the games.json the last start kept ---
    std::string text;
    const std::string kept = join_path(package_dir(in), kCachedGamesJson);
    GamesJsonResult cached;
    if (read_text(kept, &text)) cached = parse_games_json(text);
    if (!cached.ok)
        return error_screen(io, {"Report a bug needs FFB Co-op set up in " + in.game_folder + " first.",
                                 "Start " + exe + " once with the internet on, then try again."});
    const FindResult found = find_game(fs::u8path(in.game_folder), cached.value.games);
    if (found.outcome == FindOutcome::None) return none_screen(in, io, cached.value.games);
    if (found.outcome == FindOutcome::Many) return many_screen(in, io, found.matches);
    const GameEntry& game = found.matches.front();
    if (!game.has_logs)
        return error_screen(io, {game.name + "'s co-op mod cannot send bug reports from here yet." +
                                 (game.logs_error.empty() ? std::string() : " (" + game.logs_error + ")")});

    io.out("Report a bug -- " + game.name);
    io.out("The logs you tick go to " + url_host(game.logs.upload) +
           ", with your user name, user folder and computer name taken out.");

    // --- 2. its logs ---
    const fs::file_time_type now = io.now();
    std::vector<LogCandidate> files =
        find_logs(game.logs, log_roots(fs::u8path(in.game_folder), *in.channel, io.known_folders()), now);
    if (files.empty())
        return error_screen(io, {"No " + game.name + " logs from the last " + std::to_string(kLogMaxAgeDays) +
                                     " days were found.",
                                 "Play with co-op until the bug shows, then try again."});

    std::vector<ReportFile> packed;
    for (;;) {
        show_list(io, files, now);
        std::string typed;
        if (!io.read_line(&typed)) { io.out(kNothingSent); return 1; }   // input ended: nobody is there
        typed = trim(typed);
        if (typed == "q" || typed == "Q") { io.out(kNothingSent); return 0; }
        if (typed.empty()) {
            std::vector<LogCandidate> chosen;
            for (const auto& f : files) if (f.ticked) chosen.push_back(f);
            if (chosen.empty()) { io.err("Nothing is ticked -- tick a number, or Q to quit."); continue; }
            // --- 3. packed, before the note, so a file that will not go is said now ---
            std::string why;
            packed.clear();
            if (!pack_report(game.id, chosen, io.pc_identity(), &packed, &why)) { io.err(why); continue; }
            std::uint64_t body = 0;
            for (const auto& f : packed) body += f.gz.size();
            if (body > kMaxReportBytes) {
                io.err("The ticked logs pack to " + size_text(body) + ", over the " +
                       size_text(kMaxReportBytes) + " a report can take -- untick one.");
                continue;
            }
            break;
        }
        const std::size_t n = typed_number(typed, files.size());
        if (n == 0) {
            io.err("Type a number from 1 to " + std::to_string(files.size()) + ", Enter to go on, or Q to quit.");
            continue;
        }
        files[n - 1].ticked = !files[n - 1].ticked;
    }

    // --- 4. the note ---
    io.out("What happened? (optional, your Discord name too if you like):");
    io.prompt("> ");
    std::string note;
    if (!io.read_line(&note)) { io.out(kNothingSent); return 1; }
    note = fold_note(note);
    if (utf8_chars(note) > kMaxReportNote) {
        note = fold_note(first_chars(note, kMaxReportNote));
        io.out("Your note was cut to its first " + std::to_string(kMaxReportNote) + " characters.");
    }

    // --- 5. one upload ---
    std::uint64_t body = 0;
    for (const auto& f : packed) body += f.gz.size();
    io.out("Sending " + std::to_string(packed.size()) + (packed.size() == 1 ? " file (" : " files (") +
           size_text(body) + " packed) to " + url_host(game.logs.upload) + "...");
    const ReportAnswer answer = send_report(io.net(), game.logs.upload, game.id, packed, note);
    // Not stored: the one line, and the player decides whether to try again.
    if (!answer.sent) return error_screen(io, {answer.line, "To try again, start Report a bug again."});

    io.out(answer.line);
    if (io.set_clipboard(answer.code))
        io.out("Your code " + answer.code + " is on the clipboard too: paste it into your bug report on our Discord.");
    else
        io.err("Could not put the code on the clipboard -- copy " + answer.code + " from here.");
    io.err("Press any key to exit.");
    io.wait_key();
    return 0;
}

}  // namespace ffb
