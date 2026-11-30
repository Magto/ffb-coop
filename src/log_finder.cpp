// log_finder.cpp -- see log_finder.h.
#include "log_finder.h"

#include <algorithm>
#include <chrono>
#include <ratio>
#include <set>
#include <type_traits>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace ffb {

namespace fs = std::filesystem;

namespace {

std::vector<std::string> split_backslash(const std::string& s) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (;;) {
        const std::size_t end = s.find('\\', start);
        out.push_back(s.substr(start, end == std::string::npos ? std::string::npos : end - start));
        if (end == std::string::npos) return out;
        start = end + 1;
    }
}

std::vector<fs::path> root_folders(const std::string& root, const LogRoots& roots) {
    std::vector<fs::path> out;
    if (root == "{package}") out.push_back(roots.package);
    else if (root == "{appdata}") out.push_back(roots.appdata);
    else if (root == "{localappdata}") out.push_back(roots.localappdata);
    else if (root == "{locallow}") out.push_back(roots.locallow);
    else if (root == "{wer}") out = roots.wer;
    // An unknown root here means a rule games.cpp did not validate: nothing.
    out.erase(std::remove_if(out.begin(), out.end(), [](const fs::path& p) { return p.empty(); }), out.end());
    return out;
}

struct Found {
    fs::path path;
    std::string name;  // the part `match` matched
};

// Walks `segs` from `dir`: every segment but the last names subfolders, the
// last regular files; `from_match` is the first segment that belongs to
// `match`, whose matched names make up the shown name.
void walk(const fs::path& dir, const std::vector<std::string>& segs, std::size_t i, std::size_t from_match,
          const std::string& shown, std::vector<Found>& out) {
    const bool last = i + 1 == segs.size();
    std::error_code ec;
    fs::directory_iterator it(dir, fs::directory_options::skip_permission_denied, ec);
    if (ec) return;  // missing, not a folder, no access: nothing here
    for (; it != fs::directory_iterator(); it.increment(ec)) {
        if (ec) return;
        const std::string name = it->path().filename().u8string();
        if (!log_name_matches(segs[i], name)) continue;
        // The entry itself, links not followed: a symlink or junction is
        // neither a file nor a folder here, so a walk never leaves its root.
        std::error_code tec;
        const fs::file_type type = it->symlink_status(tec).type();
        if (tec) continue;
        const std::string next = i < from_match ? shown : shown.empty() ? name : shown + "\\" + name;
        if (last) {
            if (type == fs::file_type::regular) out.push_back({it->path(), next});
        } else if (type == fs::file_type::directory) {
            walk(it->path(), segs, i + 1, from_match, next, out);
        }
    }
}

// When the file was created; `fallback` when that cannot be read. On Windows
// the FILETIME is the same count, from the same epoch, as MSVC's
// file_time_type (100 ns ticks since 1601), which last_write_time returns.
fs::file_time_type created_time(const fs::path& p, fs::file_time_type fallback) {
#ifdef _WIN32
    static_assert(std::ratio_equal_v<fs::file_time_type::period, std::ratio<1, 10000000>>,
                  "file_time_type is not in FILETIME ticks");
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) {
        ULARGE_INTEGER u;
        u.LowPart = d.ftCreationTime.dwLowDateTime;
        u.HighPart = d.ftCreationTime.dwHighDateTime;
        return fs::file_time_type(fs::file_time_type::duration(static_cast<long long>(u.QuadPart)));
    }
#else
    (void)p;
#endif
    return fallback;
}

}  // namespace

bool log_name_matches(const std::string& pattern, const std::string& name) {
    const auto lower = [](char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; };
    // The classic wildcard walk: on a mismatch, let the last `*` take one more character.
    std::size_t p = 0, n = 0, star = std::string::npos, star_n = 0;
    while (n < name.size()) {
        if (p < pattern.size() && pattern[p] == '*') {
            star = p++;
            star_n = n;
        } else if (p < pattern.size() && lower(pattern[p]) == lower(name[n])) {
            ++p;
            ++n;
        } else if (star != std::string::npos) {
            p = star + 1;
            n = ++star_n;
        } else {
            return false;
        }
    }
    while (p < pattern.size() && pattern[p] == '*') ++p;
    return p == pattern.size();
}

LogRoots log_roots(const fs::path& game_folder, const Channel& channel, const KnownFolders& known) {
    LogRoots r;
    if (!game_folder.empty()) r.package = game_folder / fs::u8path(channel.package_dir);
    r.appdata = known.appdata;
    r.localappdata = known.localappdata;
    r.locallow = known.locallow;
    for (const fs::path& base : {known.programdata, known.localappdata}) {
        if (base.empty()) continue;
        const fs::path wer = base / "Microsoft" / "Windows" / "WER";
        r.wer.push_back(wer / "ReportArchive");
        r.wer.push_back(wer / "ReportQueue");
    }
    return r;
}

std::vector<LogCandidate> find_logs(const GameLogs& rules, const LogRoots& roots, fs::file_time_type now) {
    std::vector<LogCandidate> all;
    std::set<fs::path> seen;
    for (const LogFileRule& rule : rules.files) {
        std::vector<std::string> segs = split_backslash(rule.in);
        const std::string root = segs.front();
        segs.erase(segs.begin());
        const std::size_t from_match = segs.size();
        for (const std::string& m : split_backslash(rule.match)) segs.push_back(m);
        for (const fs::path& base : root_folders(root, roots)) {
            std::vector<Found> found;
            walk(base, segs, 0, from_match, "", found);
            for (const Found& f : found) {
                if (!seen.insert(f.path).second) continue;  // a file two rules reach counts once
                std::error_code ec;
                LogCandidate c;
                c.path = f.path;
                c.name = f.name;
                c.what = rule.what;
                c.size = fs::file_size(f.path, ec);
                if (ec) continue;
                c.time = fs::last_write_time(f.path, ec);
                if (ec) continue;
                c.tail_bytes = rule.tail_kb * 1024;
                if (now - c.time > std::chrono::hours(24 * kLogMaxAgeDays)) continue;
                all.push_back(std::move(c));
            }
        }
    }
    std::sort(all.begin(), all.end(), [](const LogCandidate& a, const LogCandidate& b) {
        return a.time != b.time ? a.time > b.time : a.path < b.path;
    });
    if (all.size() > kMaxListedLogs) all.resize(kMaxListedLogs);

    const LogCandidate* trace = nullptr;  // the newest trace listed: the first, newest first
    for (LogCandidate& c : all)
        if (c.what == LogWhat::Trace) {
            c.ticked = true;
            trace = &c;
            break;
        }
    const fs::file_time_type crash_from =
        trace ? created_time(trace->path, trace->time) - std::chrono::minutes(kCrashBeforeTraceMinutes)
              : fs::file_time_type::max();
    for (LogCandidate& c : all) {
        if (c.what == LogWhat::Boot) c.ticked = true;
        if (c.what == LogWhat::Crash) c.ticked = trace && c.time >= crash_from;
    }
    return all;
}

}  // namespace ffb
