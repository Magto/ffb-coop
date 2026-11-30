// test_log_finder.cpp -- which logs a bug report offers and which it ticks (#49,
// docs/SPEC.md "The logs block"; the #80 plan, section 2).
//
// Each case builds real folders under the system temp directory, sets the
// files' times relative to one "now", and removes everything afterwards. The
// expected lists come from the rules in the issue (at most 10, newest first,
// nothing older than 7 days, the newest trace, crashes from one minute before
// that trace was created, the boot log), never from a run of the finder.
#include "log_finder.h"
#include "ffb_test.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <chrono>
#include <fstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

static const fs::file_time_type kNow = fs::file_time_type::clock::now();

struct TempFolder {
    fs::path path;
    TempFolder() {
        static int n = 0;
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path = fs::temp_directory_path() /
               ("ffb_test_log_finder_" + std::to_string(stamp) + "_" + std::to_string(n++));
        fs::create_directories(path);
    }
    ~TempFolder() {
        std::error_code ec;
        fs::remove_all(path, ec);
    }
    // A file of `bytes` bytes at `rel` (backslash-separated), last written `age` before kNow.
    fs::path file(const std::string& rel, fs::file_time_type::duration age, std::size_t bytes = 1) const {
        const fs::path p = path / fs::u8path(rel);
        fs::create_directories(p.parent_path());
        std::ofstream(p, std::ios::binary) << std::string(bytes, 'x');
        fs::last_write_time(p, kNow - age);
        return p;
    }
};

// Sets `p`'s creation time to kNow - `age` and leaves its last write as it was.
// The FILETIME is the one Windows itself stores for a last_write_time of that
// value, so the test never converts between the two clocks on its own.
static bool set_created(const fs::path& p, fs::file_time_type::duration age) {
    const fs::file_time_type keep = fs::last_write_time(p);
    fs::last_write_time(p, kNow - age);
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return false;
    const FILETIME created = d.ftLastWriteTime;
    HANDLE h = CreateFileW(p.c_str(), FILE_WRITE_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const bool ok = SetFileTime(h, &created, nullptr, nullptr) != 0;
    CloseHandle(h);
    fs::last_write_time(p, keep);
    return ok;
}

static ffb::LogFileRule rule(const char* in, const char* match, ffb::LogWhat what, std::uint64_t tail_kb = 0) {
    ffb::LogFileRule r;
    r.in = in;
    r.match = match;
    r.what = what;
    r.tail_kb = tail_kb;
    return r;
}

// The Mewgenics rules of site/games.json.in (the #80 plan, section 1).
static ffb::GameLogs mewgenics_rules() {
    ffb::GameLogs l;
    l.kind = "launcher-v1";
    l.upload = "https://logs.ffbcoop.com/launcher/v1/upload";
    l.files = {rule("{package}\\logs", "mewcoop_trace_*.log", ffb::LogWhat::Trace),
               rule("{package}\\logs", "mewcoop_boot.log", ffb::LogWhat::Boot, 256),
               rule("{appdata}\\Glaiel Games\\Mewgenics\\*\\logs", "crash_*.txt", ffb::LogWhat::Crash),
               rule("{appdata}\\Glaiel Games\\Mewgenics\\logs", "crash_*.txt", ffb::LogWhat::Crash),
               rule("{wer}", "AppCrash_Mewgenics.exe_*\\Report.wer", ffb::LogWhat::Crash)};
    return l;
}

// Roots inside one temp folder: package\, appdata\, localappdata\, locallow\, wer\.
static ffb::LogRoots roots_in(const TempFolder& t) {
    ffb::LogRoots r;
    r.package = t.path / "package";
    r.appdata = t.path / "appdata";
    r.localappdata = t.path / "localappdata";
    r.locallow = t.path / "locallow";
    r.wer = {t.path / "wer"};
    return r;
}

static const ffb::LogCandidate* by_name(const std::vector<ffb::LogCandidate>& v, const std::string& name) {
    for (const auto& c : v)
        if (c.name == name) return &c;
    return nullptr;
}

static std::vector<std::string> names(const std::vector<ffb::LogCandidate>& v) {
    std::vector<std::string> out;
    for (const auto& c : v) out.push_back(c.name);
    return out;
}

static void test_newest_trace_ticked() {
    std::printf("newest trace ticked, older not\n");
    TempFolder t;
    t.file("package\\logs\\mewcoop_trace_20261130-201455.log", 1h, 3200);
    t.file("package\\logs\\mewcoop_trace_20261129-221003.log", 23h, 8900);
    const auto v = ffb::find_logs(mewgenics_rules(), roots_in(t), kNow);
    CHECK(v.size() == 2);
    CHECK(names(v) == (std::vector<std::string>{"mewcoop_trace_20261130-201455.log",
                                                "mewcoop_trace_20261129-221003.log"}));
    const auto* newest = by_name(v, "mewcoop_trace_20261130-201455.log");
    const auto* older = by_name(v, "mewcoop_trace_20261129-221003.log");
    CHECK(newest && newest->ticked);
    CHECK(older && !older->ticked);
    CHECK(newest && newest->what == ffb::LogWhat::Trace && newest->size == 3200 && newest->tail_bytes == 0);
    CHECK(newest && newest->time == kNow - 1h);
    CHECK(newest && newest->path == t.path / "package" / "logs" / "mewcoop_trace_20261130-201455.log");
}

static void test_crash_after_trace_start() {
    std::printf("crash after the trace's start ticked, before it not\n");
    TempFolder t;
    // The game started 3 h ago (the trace was created then) and ran until 1 h ago.
    const fs::path trace = t.file("package\\logs\\mewcoop_trace_20261130-180000.log", 1h);
    CHECK(set_created(trace, 3h));
    t.file("appdata\\Glaiel Games\\Mewgenics\\76561198000000000\\logs\\crash_during.txt", 2h);
    t.file("appdata\\Glaiel Games\\Mewgenics\\logs\\crash_margin.txt", 3h + 30s);   // inside the minute
    t.file("appdata\\Glaiel Games\\Mewgenics\\logs\\crash_before.txt", 3h + 2min);  // before the game
    t.file("wer\\AppCrash_Mewgenics.exe_1a2b\\Report.wer", 1h + 1min);
    t.file("wer\\AppCrash_Mewgenics.exe_0f0f\\Report.wer", 26h);
    const auto v = ffb::find_logs(mewgenics_rules(), roots_in(t), kNow);
    CHECK(v.size() == 6);
    const auto* during = by_name(v, "crash_during.txt");
    const auto* margin = by_name(v, "crash_margin.txt");
    const auto* before = by_name(v, "crash_before.txt");
    const auto* wer_new = by_name(v, "AppCrash_Mewgenics.exe_1a2b\\Report.wer");
    const auto* wer_old = by_name(v, "AppCrash_Mewgenics.exe_0f0f\\Report.wer");
    CHECK(during && during->ticked && during->what == ffb::LogWhat::Crash);
    CHECK(margin && margin->ticked);
    CHECK(before && !before->ticked);
    CHECK(wer_new && wer_new->ticked);
    CHECK(wer_old && !wer_old->ticked);
}

static void test_no_trace_no_crash_ticked() {
    std::printf("no trace listed: crashes listed, none ticked\n");
    TempFolder t;
    t.file("appdata\\Glaiel Games\\Mewgenics\\logs\\crash_a.txt", 1h);
    const auto v = ffb::find_logs(mewgenics_rules(), roots_in(t), kNow);
    CHECK(v.size() == 1);
    CHECK(v.size() == 1 && v[0].name == "crash_a.txt" && !v[0].ticked);
}

static void test_boot_log_tail() {
    std::printf("boot log ticked, its last 256 KB\n");
    TempFolder t;
    t.file("package\\logs\\mewcoop_boot.log", 5h, 1000);
    const auto v = ffb::find_logs(mewgenics_rules(), roots_in(t), kNow);
    CHECK(v.size() == 1);
    CHECK(v.size() == 1 && v[0].what == ffb::LogWhat::Boot && v[0].ticked && v[0].tail_bytes == 256 * 1024);
    CHECK(v.size() == 1 && v[0].size == 1000);
}

static void test_older_than_7_days() {
    std::printf("files older than 7 days not listed\n");
    TempFolder t;
    t.file("package\\logs\\mewcoop_trace_old.log", 24h * 7 + 1h);
    t.file("package\\logs\\mewcoop_boot.log", 24h * 8);
    t.file("appdata\\Glaiel Games\\Mewgenics\\logs\\crash_old.txt", 24h * 30);
    t.file("package\\logs\\mewcoop_trace_recent.log", 24h * 6);
    t.file("package\\logs\\mewcoop_trace_7days.log", 24h * 7);  // exactly 7 days: still listed
    const auto v = ffb::find_logs(mewgenics_rules(), roots_in(t), kNow);
    CHECK(names(v) == (std::vector<std::string>{"mewcoop_trace_recent.log", "mewcoop_trace_7days.log"}));
}

static void test_ten_newest() {
    std::printf("more than 10: the 10 newest\n");
    TempFolder t;
    for (int i = 0; i < 12; ++i)  // trace_00 newest ... trace_11 oldest
        t.file("package\\logs\\mewcoop_trace_" + std::string(i < 10 ? "0" : "") + std::to_string(i) + ".log",
               std::chrono::hours(1 + i));
    const auto v = ffb::find_logs(mewgenics_rules(), roots_in(t), kNow);
    std::vector<std::string> want;
    for (int i = 0; i < 10; ++i) want.push_back("mewcoop_trace_0" + std::to_string(i) + ".log");
    CHECK(v.size() == 10);
    CHECK(names(v) == want);
    CHECK(!by_name(v, "mewcoop_trace_10.log") && !by_name(v, "mewcoop_trace_11.log"));
}

static void test_missing_folders() {
    std::printf("missing folders: empty list, no error\n");
    TempFolder t;
    const auto none = ffb::find_logs(mewgenics_rules(), roots_in(t), kNow);  // no subfolder exists
    CHECK(none.empty());
    ffb::LogRoots unknown;  // every root unknown on this PC
    CHECK(ffb::find_logs(mewgenics_rules(), unknown, kNow).empty());
    // The same rules and roots find the file once it is there.
    t.file("package\\logs\\mewcoop_trace_1.log", 1h);
    CHECK(names(ffb::find_logs(mewgenics_rules(), roots_in(t), kNow)) ==
          std::vector<std::string>{"mewcoop_trace_1.log"});
}

static void test_directory_named_like_a_log() {
    std::printf("a directory named like a log is ignored\n");
    TempFolder t;
    fs::create_directories(t.path / "package" / "logs" / "mewcoop_trace_20261130-000000.log");
    fs::create_directories(t.path / "appdata" / "Glaiel Games" / "Mewgenics" / "logs" / "crash_dir.txt");
    fs::create_directories(t.path / "wer" / "AppCrash_Mewgenics.exe_aa" / "Report.wer");
    t.file("package\\logs\\mewcoop_trace_20261129-000000.log", 30h);
    const auto v = ffb::find_logs(mewgenics_rules(), roots_in(t), kNow);
    CHECK(names(v) == std::vector<std::string>{"mewcoop_trace_20261129-000000.log"});
}

static void test_dev_package_folder() {
    std::printf("the dev package folder for the dev channel\n");
    TempFolder t;
    t.file("FFB Co-op\\logs\\mewcoop_trace_public.log", 1h);
    t.file("FFB Co-op dev\\logs\\mewcoop_trace_dev.log", 2h);
    const ffb::KnownFolders none;
    const auto dev = ffb::find_logs(mewgenics_rules(), ffb::log_roots(t.path, ffb::dev_channel(), none), kNow);
    CHECK(names(dev) == std::vector<std::string>{"mewcoop_trace_dev.log"});
    const auto pub = ffb::find_logs(mewgenics_rules(), ffb::log_roots(t.path, ffb::public_channel(), none), kNow);
    CHECK(names(pub) == std::vector<std::string>{"mewcoop_trace_public.log"});
}

static void test_log_roots() {
    std::printf("log_roots: the known folders and the four WER folders\n");
    ffb::KnownFolders k;
    k.appdata = "C:\\Users\\p\\AppData\\Roaming";
    k.localappdata = "C:\\Users\\p\\AppData\\Local";
    k.locallow = "C:\\Users\\p\\AppData\\LocalLow";
    k.programdata = "C:\\ProgramData";
    const ffb::LogRoots r = ffb::log_roots("D:\\Games\\Mewgenics", ffb::public_channel(), k);
    CHECK(r.package == fs::path("D:\\Games\\Mewgenics\\FFB Co-op"));
    CHECK(r.appdata == k.appdata && r.localappdata == k.localappdata && r.locallow == k.locallow);
    CHECK(r.wer == (std::vector<fs::path>{"C:\\ProgramData\\Microsoft\\Windows\\WER\\ReportArchive",
                                          "C:\\ProgramData\\Microsoft\\Windows\\WER\\ReportQueue",
                                          "C:\\Users\\p\\AppData\\Local\\Microsoft\\Windows\\WER\\ReportArchive",
                                          "C:\\Users\\p\\AppData\\Local\\Microsoft\\Windows\\WER\\ReportQueue"}));
    CHECK(ffb::log_roots("", ffb::public_channel(), ffb::KnownFolders{}).package.empty());
    CHECK(ffb::log_roots("", ffb::public_channel(), ffb::KnownFolders{}).wer.empty());
}

static void test_other_roots_and_case() {
    std::printf("{localappdata} and {locallow} rules, names in another case, a file two rules reach once\n");
    TempFolder t;
    t.file("localappdata\\Game\\Logs\\CRASH_1.TXT", 1h);
    t.file("locallow\\Studio\\Game\\Player.log", 2h);
    ffb::GameLogs l;
    l.kind = "launcher-v1";
    l.upload = "https://logs.ffbcoop.com/launcher/v1/upload";
    l.files = {rule("{localappdata}\\game\\logs", "crash_*.txt", ffb::LogWhat::Crash),
               rule("{localappdata}\\Game\\*", "*.txt", ffb::LogWhat::Crash),
               rule("{locallow}\\Studio\\Game", "Player.log", ffb::LogWhat::Trace)};
    const auto v = ffb::find_logs(l, roots_in(t), kNow);
    CHECK(names(v) == (std::vector<std::string>{"CRASH_1.TXT", "Player.log"}));
}

static void test_name_match() {
    std::printf("log_name_matches\n");
    CHECK(ffb::log_name_matches("mewcoop_trace_*.log", "mewcoop_trace_20261130-201455.log"));
    CHECK(ffb::log_name_matches("mewcoop_trace_*.log", "MEWCOOP_TRACE_x.LOG"));
    CHECK(ffb::log_name_matches("*", "anything"));
    CHECK(ffb::log_name_matches("a*b*c", "aXXbYYc"));
    CHECK(ffb::log_name_matches("crash_*.txt", "crash_.txt"));
    CHECK(!ffb::log_name_matches("mewcoop_trace_*.log", "mewcoop_trace_1.log.bak"));
    CHECK(!ffb::log_name_matches("mewcoop_boot.log", "mewcoop_boot.log.old"));
    CHECK(!ffb::log_name_matches("crash_*.txt", "xcrash_1.txt"));
}

int main() {
    test_newest_trace_ticked();
    test_crash_after_trace_start();
    test_no_trace_no_crash_ticked();
    test_boot_log_tail();
    test_older_than_7_days();
    test_ten_newest();
    test_missing_folders();
    test_directory_named_like_a_log();
    test_dev_package_folder();
    test_log_roots();
    test_other_roots_and_case();
    test_name_match();
    return ffb_test_result();
}
