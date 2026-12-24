// test_report.cpp -- a bug report scrubbed, packed and sent (#50, src/report.h)
// to the shared launcher upload route, whose wire is Magto/ffbcoop-server
// modules/launcher-logs README "The protocol".
//
// The network is a fake that records every POST and answers with a status and
// body the test sets; nothing here reaches a server. Files are real, in a
// temporary folder. Expected names, headers and lines are written out from the
// protocol section and the issue's Done looks like, not taken from a run; the
// gzip members are read back with the tests' own decoder (tests/ffb_inflate.h).
#include "report.h"
#include "gzip.h"
#include "ffb_inflate.h"
#include "ffb_test.h"

#include <cctype>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

using namespace ffb;
namespace fs = std::filesystem;

namespace {

struct Post {
    std::string url;
    Headers headers;
    std::string body;
};

// Records each POST; answers `status` and sends `answer` as the body.
struct FakeNet : Net {
    int status = 200;
    std::string answer;
    std::vector<Post> posts;
    int gets = 0;
    int get(const std::string&, const Sink&) override { ++gets; return 404; }
    int post(const std::string& url, const Headers& headers, const std::string& body, const Sink& sink) override {
        posts.push_back({url, headers, body});
        if (!answer.empty()) sink(answer.data(), answer.size());
        return status;
    }
};

// A Net with only a GET, as every fake before #50: it cannot post.
struct GetOnlyNet : Net {
    int get(const std::string&, const Sink&) override { return 404; }
};

const std::string kUrl = "https://logs.ffbcoop.com/launcher/v1/upload";   // docs/SPEC.md, the logs block

std::string header(const Headers& h, const std::string& name) {
    for (const auto& kv : h)
        if (kv.first == name) return kv.second;
    return "<none>";
}

bool has_header(const Headers& h, const std::string& name) {
    for (const auto& kv : h)
        if (kv.first == name) return true;
    return false;
}

bool contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

bool contains_ci(std::string s, std::string part) {
    for (char& c : s) c = (char)std::tolower((unsigned char)c);
    for (char& c : part) c = (char)std::tolower((unsigned char)c);
    return s.find(part) != std::string::npos;
}

bool one_line(const std::string& s) { return !s.empty() && s.find('\n') == std::string::npos && s.find('\r') == std::string::npos; }

std::string utf16le_with_bom(const std::string& ascii) {
    std::string s = "\xFF\xFE";
    for (char c : ascii) { s.push_back(c); s.push_back('\0'); }
    return s;
}

std::string gunzip_all(const std::string& gz) {
    std::string out;
    std::size_t used = 0;
    if (!ffb_test::gunzip(gz, &out, &used) || used != gz.size()) return "<not one gzip member>";
    return out;
}

void write_file(const fs::path& p, const std::string& bytes) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary).write(bytes.data(), (std::streamsize)bytes.size());
}

LogCandidate candidate(const fs::path& path, const std::string& name, LogWhat what, std::uint64_t tail = 0) {
    LogCandidate c;
    c.path = path;
    c.name = name;
    c.what = what;
    c.tail_bytes = tail;
    c.ticked = true;
    return c;
}

PcIdentity martin() {
    PcIdentity who;
    who.profile = "C:\\Users\\Martin";
    who.user = "Martin";
    who.computer = {"DESKTOP-7Q2H9TB", "desktop-7q2h9tb"};
    return who;
}

ReportFile gz_file(const std::string& name, const std::string& text) {
    const std::vector<std::uint8_t> gz = gzip_bytes(text);
    return {name, std::string(gz.begin(), gz.end())};
}

}  // namespace

int main() {
    const PcIdentity who = martin();

    std::printf("scrub: the profile folder, the user name and the computer name go\n");
    {
        const std::string crash =
            "Crash in Mewgenics.exe\r\n"
            "Save: C:\\Users\\Martin\\AppData\\Roaming\\Glaiel Games\\Mewgenics\\save.dat\r\n"
            "Lower: c:\\users\\MARTIN\\Desktop\r\n"
            "Slashes: C:/Users/Martin/AppData\r\n"
            "Json: \"C:\\\\Users\\\\Martin\\\\AppData\"\r\n"
            "Host: DESKTOP-7Q2H9TB user Martin\r\n";
        // The probe finds each name where it is planted ...
        CHECK(contains_ci(crash, "Martin"));
        CHECK(contains_ci(crash, "DESKTOP-7Q2H9TB"));
        CHECK(contains_ci(crash, "Users"));
        const std::string out = scrub_log(crash, who);
        // ... and the planted names are gone after the scrub, in every spelling.
        CHECK(!contains_ci(out, "Martin"));
        CHECK(!contains_ci(out, "DESKTOP-7Q2H9TB"));
        CHECK(!contains_ci(out, "Users"));
        // ... replaced, and the rest of each line kept.
        CHECK(contains(out, "Save: <home>\\AppData\\Roaming\\Glaiel Games\\Mewgenics\\save.dat\r\n"));
        CHECK(contains(out, "Lower: <home>\\Desktop\r\n"));
        CHECK(contains(out, "Slashes: <home>/AppData\r\n"));
        CHECK(contains(out, "Json: \"<home>\\\\AppData\"\r\n"));
        CHECK(contains(out, "Host: <computer> user <user>\r\n"));
        CHECK(contains(out, "Crash in Mewgenics.exe\r\n"));
    }
    {
        // A name only as a whole word: "Martinez" and "MartinCoop" stay, the
        // lone "Martin" in the same text goes.
        const std::string out = scrub_log("Martinez MartinCoop Martin_save (Martin).", who);
        CHECK(contains(out, "Martinez MartinCoop "));
        CHECK(contains(out, "<user>_save (<user>)."));
    }
    {
        // A user named "home" leaves "<home>" whole.
        PcIdentity home;
        home.profile = "C:\\Users\\home";
        home.user = "home";
        CHECK(scrub_log("at C:\\Users\\home\\x and home", home) == "at <home>\\x and <user>");
    }
    {
        // A name with letters outside ASCII.
        PcIdentity m;
        m.profile = "C:\\Users\\M\xC3\xA5rten";
        m.user = "M\xC3\xA5rten";
        const std::string out = scrub_log("C:\\Users\\M\xC3\xA5rten\\a M\xC3\xA5rten", m);
        CHECK(out == "<home>\\a <user>");
    }
    {
        // #59: the same name in Windows' ANSI code page, cp1252 on a Swedish or
        // English PC (å is the one byte 0xE5 there); UTF-8 still goes too. The
        // test names the code page, so it checks the same on every Windows PC.
        PcIdentity mans;
        mans.profile = "C:\\Users\\M\xC3\xA5ns";
        mans.user = "M\xC3\xA5ns";
        CHECK(scrub_log("C:\\Users\\M\xC3\xA5ns\\a M\xC3\xA5ns", mans) == "<home>\\a <user>");
#ifdef _WIN32
        mans.ansi_code_page = 1252;
        CHECK(scrub_log("C:\\Users\\M\xE5ns\\a M\xE5ns", mans) == "<home>\\a <user>");
        CHECK(scrub_log("C:\\Users\\M\xC3\xA5ns\\a M\xC3\xA5ns", mans) == "<home>\\a <user>");
        // A name the code page cannot hold is skipped in that form, not looked
        // for as a look-alike: cp1250 has the L with stroke (0xA3), cp1252 not.
        PcIdentity lukasz;
        lukasz.user = "\xC5\x81ukasz";
        lukasz.ansi_code_page = 1250;
        CHECK(scrub_log("by \xA3ukasz, Lukasz", lukasz) == "by <user>, Lukasz");
        lukasz.ansi_code_page = 1252;
        CHECK(scrub_log("by \xC5\x81ukasz, Lukasz", lukasz) == "by <user>, Lukasz");
#endif
    }
    {
        // Nothing to look for: the bytes as they were.
        const std::string text = "C:\\Users\\Martin\\x\0y";
        CHECK(scrub_log(text, PcIdentity{}) == text);
    }
    {
        // Report.wer is UTF-16LE with a byte order mark: read as text, sent as UTF-8.
        const std::string wer = utf16le_with_bom(
            "Version=1\r\nEventType=APPCRASH\r\nAppPath=C:\\Users\\Martin\\Games\\Mewgenics\\Mewgenics.exe\r\n"
            "NsAppName=Mewgenics.exe\r\nComputer=DESKTOP-7Q2H9TB\r\n");
        CHECK(contains(wer, std::string("M\0a\0r\0t\0i\0n\0", 12)));   // planted, as Windows writes it
        CHECK(contains_ci(wer, std::string("M\0a\0r\0t\0i\0n", 11)));
        // Read as text with nothing to scrub, the names are there for the probe ...
        const std::string plain = scrub_log(wer, PcIdentity{});
        CHECK(contains_ci(plain, "Martin"));
        CHECK(contains_ci(plain, "DESKTOP-7Q2H9TB"));
        // ... and gone with this PC's names.
        const std::string out = scrub_log(wer, who);
        CHECK(!contains_ci(out, "Martin"));
        CHECK(!contains_ci(out, std::string("M\0a\0r\0t\0i\0n", 11)));
        CHECK(!contains_ci(out, "DESKTOP-7Q2H9TB"));
        CHECK(contains(out, "AppPath=<home>\\Games\\Mewgenics\\Mewgenics.exe\r\n"));
        CHECK(contains(out, "Computer=<computer>\r\n"));
        CHECK(out.compare(0, 9, "Version=1") == 0);   // no byte order mark, no NULs
        CHECK(out.find('\0') == std::string::npos);
    }

    std::printf("names as the route takes them\n");
    {
        CHECK(report_file_name("mewgenics", candidate("x", "mewcoop_trace_20261130-201455.log", LogWhat::Trace)) ==
              "mewcoop_trace_20261130-201455.log.gz");
        CHECK(report_file_name("mewgenics", candidate("x", "mewcoop_boot.log", LogWhat::Boot)) == "mewcoop_boot.log.gz");
        // The protocol's own example of a game crash log.
        CHECK(report_file_name("mewgenics", candidate("x", "crash_2026-11-30.txt", LogWhat::Crash)) ==
              "mewcoop_gamecrash_crash_2026-11-30.txt.gz");
        CHECK(report_file_name("mewgenics", candidate("x", "AppCrash_Mewgenics.exe_1a2b\\Report.wer", LogWhat::Crash)) ==
              "mewcoop_gamecrash_AppCrash_Mewgenics.exe_1a2b_Report.wer.txt.gz");
        CHECK(report_file_name("rimworld", candidate("x", "crash 1.txt", LogWhat::Crash)) == "gamecrash_crash_1.txt.gz");
        CHECK(report_file_name("rimworld", candidate("x", "_x.log", LogWhat::Trace)) == "log__x.log.gz");
        const std::string longest = report_file_name("mewgenics", candidate("x", std::string(120, 'a') + ".log", LogWhat::Trace));
        CHECK(longest.size() == 96);
        CHECK(longest == std::string(89, 'a') + ".log.gz");
    }

    // The real files of a report, in a temporary folder.
    const fs::path root = fs::temp_directory_path() /
        ("ffb_test_report_" + std::to_string(std::chrono::steady_clock::now().time_since_epoch().count()));
    const std::string trace = "[mewcoop] trace v1 host\nframe 1 ok\nframe 2 ok\n";
    const std::string crash = "Mewgenics crashed\r\nsave at C:\\Users\\Martin\\AppData\\Roaming\\Glaiel Games\\Mewgenics\r\n";
    const std::string boot = std::string(5000, 'b') + "\nboot end on DESKTOP-7Q2H9TB\n";
    const std::string wer = utf16le_with_bom("EventType=APPCRASH\r\nAppPath=C:\\Users\\Martin\\Mewgenics.exe\r\n");
    write_file(root / "logs" / "mewcoop_trace_20261130-201455.log", trace);
    write_file(root / "logs" / "mewcoop_boot.log", boot);
    write_file(root / "Mewgenics" / "logs" / "crash_2026-11-30.txt", crash);
    write_file(root / "WER" / "AppCrash_Mewgenics.exe_1a2b" / "Report.wer", wer);
    const std::vector<LogCandidate> chosen = {
        candidate(root / "logs" / "mewcoop_trace_20261130-201455.log", "mewcoop_trace_20261130-201455.log", LogWhat::Trace),
        candidate(root / "logs" / "mewcoop_boot.log", "mewcoop_boot.log", LogWhat::Boot, 40),
        candidate(root / "Mewgenics" / "logs" / "crash_2026-11-30.txt", "crash_2026-11-30.txt", LogWhat::Crash),
        candidate(root / "WER" / "AppCrash_Mewgenics.exe_1a2b" / "Report.wer", "AppCrash_Mewgenics.exe_1a2b\\Report.wer",
                  LogWhat::Crash),
    };

    std::printf("pack: each file read, scrubbed, gzipped and named\n");
    std::vector<ReportFile> packed;
    {
        std::string line;
        CHECK(pack_report("mewgenics", chosen, who, &packed, &line));
        CHECK(packed.size() == 4);
        if (packed.size() == 4) {
            CHECK(packed[0].name == "mewcoop_trace_20261130-201455.log.gz");
            CHECK(packed[1].name == "mewcoop_boot.log.gz");
            CHECK(packed[2].name == "mewcoop_gamecrash_crash_2026-11-30.txt.gz");
            CHECK(packed[3].name == "mewcoop_gamecrash_AppCrash_Mewgenics.exe_1a2b_Report.wer.txt.gz");
            CHECK(gunzip_all(packed[0].gz) == trace);
            // The boot log's last 40 bytes only, scrubbed.
            CHECK(gunzip_all(packed[1].gz) == std::string(11, 'b') + "\nboot end on <computer>\n");
            // The planted C:\Users\Martin is gone from the crash log and Report.wer.
            const std::string c = gunzip_all(packed[2].gz);
            CHECK(c == "Mewgenics crashed\r\nsave at <home>\\AppData\\Roaming\\Glaiel Games\\Mewgenics\r\n");
            CHECK(contains_ci(crash, "Martin"));   // planted in the file on disk
            CHECK(!contains_ci(c, "Martin"));
            const std::string w = gunzip_all(packed[3].gz);
            CHECK(w == "EventType=APPCRASH\r\nAppPath=<home>\\Mewgenics.exe\r\n");
            CHECK(contains_ci(scrub_log(wer, PcIdentity{}), "Martin"));   // in Report.wer on disk, read as text
            CHECK(!contains_ci(w, "Martin"));
        }
    }
    {
        // A UTF-16LE file's tail: starts on a whole character, read as UTF-16.
        std::string line;
        std::vector<ReportFile> one;
        CHECK(pack_report("mewgenics", {candidate(chosen[3].path, chosen[3].name, LogWhat::Crash, 33)}, who, &one, &line));
        // The last 33 bytes start mid-character, so 32 are read: 16 characters.
        CHECK(one.size() == 1 && gunzip_all(one[0].gz) == "\\Mewgenics.exe\r\n");
    }
#ifdef _WIN32
    {
        // #59: a crash log written in the ANSI code page (cp1252) is scrubbed
        // in what is packed, and the same names in UTF-8 still are.
        PcIdentity mans;
        mans.profile = "C:\\Users\\M\xC3\xA5ns";
        mans.user = "M\xC3\xA5ns";
        mans.ansi_code_page = 1252;
        const fs::path f = root / "Mewgenics" / "logs" / "ansi_crash.txt";
        std::string line;
        std::vector<ReportFile> out;
        write_file(f, "Crash: C:\\Users\\M\xE5ns\\a and M\xE5ns\r\n");
        CHECK(pack_report("mewgenics", {candidate(f, "ansi_crash.txt", LogWhat::Crash)}, mans, &out, &line));
        CHECK(out.size() == 1 && gunzip_all(out[0].gz) == "Crash: <home>\\a and <user>\r\n");
        write_file(f, "Crash: C:\\Users\\M\xC3\xA5ns\\a and M\xC3\xA5ns\r\n");
        CHECK(pack_report("mewgenics", {candidate(f, "ansi_crash.txt", LogWhat::Crash)}, mans, &out, &line));
        CHECK(out.size() == 1 && gunzip_all(out[0].gz) == "Crash: <home>\\a and <user>\r\n");
    }
#endif
    {
        // Two names the same without regard to case: the second is -2.
        std::string line;
        std::vector<ReportFile> two;
        CHECK(pack_report("mewgenics", {chosen[0], candidate(chosen[0].path, "MEWCOOP_TRACE_20261130-201455.LOG", LogWhat::Trace)},
                          who, &two, &line));
        CHECK(two.size() == 2 && two[1].name == "MEWCOOP_TRACE_20261130-201455-2.LOG.gz");
    }
    {
        // A file that cannot be read: nothing packed, one line naming it.
        std::string line;
        std::vector<ReportFile> none = {gz_file("left.log.gz", "x")};
        CHECK(!pack_report("mewgenics", {chosen[0], candidate(root / "gone.txt", "gone.txt", LogWhat::Crash)}, who, &none,
                           &line));
        CHECK(none.empty());
        CHECK(one_line(line) && contains(line, "gone.txt"));
        // Nothing ticked.
        CHECK(!pack_report("mewgenics", {}, who, &none, &line) && one_line(line));
    }
    {
        // Over 20 files: refused before any is read (these do not exist), and 20 are taken.
        std::vector<LogCandidate> many(21, candidate(root / "missing.log", "missing.log", LogWhat::Trace));
        std::string line;
        std::vector<ReportFile> out;
        CHECK(!pack_report("mewgenics", many, who, &out, &line));
        CHECK(contains(line, "At most 20 files"));
        std::vector<LogCandidate> twenty(20, chosen[0]);
        CHECK(pack_report("mewgenics", twenty, who, &out, &line) && out.size() == 20);
        if (out.size() == 20) CHECK(out[19].name == "mewcoop_trace_20261130-201455-20.log.gz");
    }

    std::printf("send: the request is the protocol's\n");
    {
        FakeNet net;
        net.answer = "{\"code\": \"MEW-7KQ2-H9TB\", \"game\": \"mewgenics\", \"files\": 4, \"bytes\": 1}";
        const ReportAnswer a = send_report(net, kUrl, "mewgenics", packed, "desync after\r\n the second   fight\n");
        CHECK(net.posts.size() == 1);
        CHECK(net.gets == 0);
        if (net.posts.size() == 1) {
            const Post& p = net.posts[0];
            CHECK(p.url == kUrl);
            CHECK(header(p.headers, "X-Game") == "mewgenics");
            std::string files;
            std::string body;
            for (const ReportFile& f : packed) {
                files += (files.empty() ? "" : ",") + f.name + ":" + std::to_string(f.gz.size());
                body += f.gz;
            }
            CHECK(header(p.headers, "X-Files") == files);
            CHECK(contains(header(p.headers, "X-Files"), "mewcoop_gamecrash_crash_2026-11-30.txt.gz:"));
            CHECK(header(p.headers, "X-Note") == "desync%20after%20the%20second%20fight");
            CHECK(header(p.headers, "Content-Type") == "application/octet-stream");
            // No header the protocol says not to send; the length is the transport's.
            CHECK(!has_header(p.headers, "Content-Encoding"));
            CHECK(!has_header(p.headers, "Transfer-Encoding"));
            CHECK(!has_header(p.headers, "Expect"));
            // The files back to back, in X-Files order, each its own gzip member.
            CHECK(p.body == body);
            std::size_t at = 0;
            std::vector<std::string> got;
            while (at < p.body.size()) {
                std::string out;
                std::size_t used = 0;
                if (!ffb_test::gunzip(p.body.substr(at), &out, &used)) break;
                got.push_back(out);
                at += used;
            }
            CHECK(at == p.body.size());
            CHECK(got.size() == 4 && got[0] == trace);
        }
        CHECK(a.posted);
        CHECK(a.sent);
        CHECK(a.status == 200);
        CHECK(a.code == "MEW-7KQ2-H9TB");
        CHECK(one_line(a.line) && contains(a.line, "MEW-7KQ2-H9TB"));
    }
    {
        // No note: no X-Note at all; a note of only whitespace is none.
        FakeNet net;
        net.answer = "{\"code\": \"MEW-7KQ2-H9TB\"}";
        send_report(net, kUrl, "mewgenics", packed, "");
        send_report(net, kUrl, "mewgenics", packed, " \r\n\t ");
        CHECK(net.posts.size() == 2);
        if (net.posts.size() == 2) {
            CHECK(!has_header(net.posts[0].headers, "X-Note"));
            CHECK(!has_header(net.posts[1].headers, "X-Note"));
            CHECK(has_header(net.posts[0].headers, "X-Files"));   // the probe finds a header that is there
        }
        // Non-ASCII in the note: UTF-8, %-encoded.
        send_report(net, kUrl, "mewgenics", packed, "caf\xC3\xA9 & 50%");
        CHECK(net.posts.size() == 3 && header(net.posts[2].headers, "X-Note") == "caf%C3%A9%20%26%2050%25");
    }

    std::printf("send: each answer is one plain line, and nothing is sent twice\n");
    {
        struct Case { int status; std::string answer; std::string expect; };
        const std::vector<Case> cases = {
            {400, "unknown game 'x': the route takes mewgenics\n",
             "The log server refused the upload: unknown game 'x': the route takes mewgenics"},
            {413, "the upload is at most 32 MiB\n", "The logs are too big for the log server: the upload is at most 32 MiB"},
            {429, "too many uploads from your address in the last hour; try again later\n",
             "Too many uploads from this connection for now: too many uploads from your address in the last hour; try again later"},
            {503, "busy: try again in a minute\n", "The log server is busy -- try again in a minute."},
            {507, "the server's disk is full\n",
             "The log server could not store the upload: the server's disk is full -- tell us on Discord."},
            {0, "", "Could not reach logs.ffbcoop.com -- check the connection and try again."},
            {400, "", "The log server refused the upload: it did not say why"},
            {404, "not found\n", "The log server answered HTTP 404 -- tell us on Discord."},
            {200, "<html>a proxy page</html>", "The log server took the upload but sent back no code -- tell us on Discord."},
            {200, "{\"code\": \"MEW-0000-OOOO\"}", "The log server took the upload but sent back no code -- tell us on Discord."},
        };
        for (const Case& c : cases) {
            FakeNet net;
            net.status = c.status;
            net.answer = c.answer;
            const ReportAnswer a = send_report(net, kUrl, "mewgenics", packed, "note");
            std::printf("  HTTP %d\n", c.status);
            CHECK(net.posts.size() == 1);   // once: never again by itself
            CHECK(a.posted && !a.sent && a.code.empty());
            CHECK(a.status == c.status);
            CHECK(a.line == c.expect);
            CHECK(one_line(a.line));
        }
        // The server's line is its first line only, without control characters, and cut.
        FakeNet net;
        net.status = 400;
        net.answer = "bad\x01 name\r\nsecond line\n";
        CHECK(send_report(net, kUrl, "mewgenics", packed, "").line == "The log server refused the upload: bad name");
        net.answer = std::string(1000, 'x') + "\n";
        const std::string cut = send_report(net, kUrl, "mewgenics", packed, "").line;
        CHECK(cut == "The log server refused the upload: " + std::string(300, 'x') + "...");
    }

    std::printf("send: refused before sending\n");
    {
        FakeNet net;
        // Over 20 files: no POST. Exactly 20: one.
        std::vector<ReportFile> files;
        for (int i = 0; i < 21; ++i) files.push_back(gz_file("f" + std::to_string(i) + ".log.gz", "mewcoop"));
        ReportAnswer a = send_report(net, kUrl, "mewgenics", files, "");
        CHECK(net.posts.empty() && !a.posted && !a.sent && one_line(a.line) && contains(a.line, "At most 20 files"));
        files.pop_back();
        send_report(net, kUrl, "mewgenics", files, "");
        CHECK(net.posts.size() == 1);

        // Over 30 MiB packed: no POST. Exactly 30 MiB: one.
        FakeNet big;
        const std::size_t half = 15u * 1024 * 1024;
        std::vector<ReportFile> heavy = {{"a.log.gz", std::string(half, 'a')}, {"b.log.gz", std::string(half + 1, 'b')}};
        a = send_report(big, kUrl, "mewgenics", heavy, "");
        CHECK(big.posts.empty() && !a.posted && one_line(a.line) && contains(a.line, "too big"));
        heavy[1].gz.pop_back();
        send_report(big, kUrl, "mewgenics", heavy, "");
        CHECK(big.posts.size() == 1);
        if (big.posts.size() == 1) CHECK(big.posts[0].body.size() == kMaxReportBytes);

        // A note over 500 characters once folded: no POST; 500 with an é among them: one.
        FakeNet noted;
        const std::string e = "\xC3\xA9";
        a = send_report(noted, kUrl, "mewgenics", packed, e + std::string(500, 'n'));
        CHECK(noted.posts.empty() && !a.posted && one_line(a.line) && contains(a.line, "too long"));
        send_report(noted, kUrl, "mewgenics", packed, e + std::string(499, 'n') + "\n\n   ");
        CHECK(noted.posts.size() == 1);

        // A name the route does not take, and no files: no POST.
        FakeNet named;
        a = send_report(named, kUrl, "mewgenics", {gz_file("report.wer", "x")}, "");
        CHECK(named.posts.empty() && !a.posted && one_line(a.line));
        a = send_report(named, kUrl, "mewgenics", {}, "");
        CHECK(named.posts.empty() && !a.posted && one_line(a.line));
        send_report(named, kUrl, "mewgenics", {gz_file("report.wer.txt.gz", "x")}, "");
        CHECK(named.posts.size() == 1);
    }

    std::printf("the Net around it\n");
    {
        // MirrorNet sends a POST once, to the URL as given.
        FakeNet inner;
        inner.answer = "{\"code\": \"MEW-7KQ2-H9TB\"}";
        MirrorNet mirror(inner, nullptr);
        const ReportAnswer a = send_report(mirror, kUrl, "mewgenics", packed, "");
        CHECK(inner.posts.size() == 1 && inner.posts[0].url == kUrl && a.sent);
        // A Net that cannot post answers 0: no network.
        GetOnlyNet none;
        const ReportAnswer b = send_report(none, kUrl, "mewgenics", packed, "");
        CHECK(b.posted && !b.sent && b.status == 0 && contains(b.line, "Could not reach"));
    }

    std::printf("note folding, counting and encoding\n");
    CHECK(fold_note("  a \t b\r\n\x1f c  ") == "a b c");
    CHECK(fold_note("a\x01" "b") == "ab");
    CHECK(fold_note("bad \xFF byte") == "bad \xEF\xBF\xBD byte");
    CHECK(utf8_chars("caf\xC3\xA9") == 4);
    CHECK(url_encode("A-z_0.9~ /%") == "A-z_0.9~%20%2F%25");

    std::error_code ec;
    fs::remove_all(root, ec);
    return ffb_test_result();
}
