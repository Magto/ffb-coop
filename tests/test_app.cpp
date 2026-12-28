// test_app.cpp -- the start flow (#6, docs/SPEC.md "The flow", "Error screens",
// "Offline"): every screen, the happy path, the offline starts and the
// self-update outcomes, with a fake network, a fake self-update, a fake process
// start and a fake key press. The game folder is a real temporary folder with a
// space in its name, because the finder and the package update (#3, #4) work on
// real files.
//
// The screen texts asserted here are copied from docs/SPEC.md, not from a run.
// games.json and the manifest are served with a .sig made with RFC 8032's test
// key (ffb_sign_test.h), the one key the fake launcher trusts (#21).
//
// The Report a bug screen (#51, docs/SPEC.md "Report a bug") runs over typed
// lines handed in by the test, a fake clipboard, a fixed "now" and a fake
// upload that records the one POST; its logs are real files in the temp folder.
#include "ffb_test.h"
#include "ffb_sign_test.h"
#include "ffb_inflate.h"
#include "app.h"
#include "net.h"

#include <chrono>
#include <cstdlib>
#include <ctime>
#include <deque>
#include <filesystem>
#include <fstream>
#include <map>
#include <sstream>
#include <string>
#include <vector>

namespace fs = std::filesystem;

namespace {

const std::string kManifestUrl = "https://example.test/update/manifest.json";
const std::string kBase        = "https://example.test/update/";
const std::string kSelfUrl     = "https://coopmods.com/launcher/FFB%20Co-op.exe";
const std::string kLoader      = "mewcoop_loader.exe";
const std::string kDll         = "mewcoop.dll";

// A <url>.sig the test did not set is the valid signature of whatever <url>
// serves at that moment, as a correct server sends it (#21); a test that wants
// it missing or wrong sets the .sig page itself.
struct FakeNet : ffb::Net {
    std::map<std::string, std::pair<int, std::string>> pages;   // url -> status, body
    std::vector<std::string> asked;
    int get(const std::string& url, const ffb::Sink& sink) override {
        asked.push_back(url);
        auto it = pages.find(url);
        const std::string sig_ext = ".sig";
        if (it == pages.end() && url.size() > sig_ext.size() &&
            url.compare(url.size() - sig_ext.size(), sig_ext.size(), sig_ext) == 0) {
            const auto signed_page = pages.find(url.substr(0, url.size() - sig_ext.size()));
            if (signed_page == pages.end() || signed_page->second.first != 200) return 404;
            const std::string sig = ffb_test::sign(signed_page->second.second);
            sink(sig.data(), sig.size());
            return 200;
        }
        if (it == pages.end()) return 404;   // coopmods.com/games.json today
        if (it->second.first == 200) sink(it->second.second.data(), it->second.second.size());
        return it->second.first;
    }
    // The report's upload (#51): every POST recorded, answered with post_status
    // and post_answer.
    struct Post { std::string url; ffb::Headers headers; std::string body; };
    std::vector<Post> posts;
    int post_status = 200;
    std::string post_answer = "{\"code\": \"MEW-7KQ2-H9TB\"}";
    int post(const std::string& url, const ffb::Headers& headers, const std::string& body,
             const ffb::Sink& sink) override {
        posts.push_back({url, headers, body});
        sink(post_answer.data(), post_answer.size());
        return post_status;
    }
};

struct FakeSelfIo : ffb::SelfUpdateIo {
    bool download_ok = false;
    std::string served;   // the bytes a successful download "wrote"
    int downloads = 0, restarts = 0;
    std::vector<std::string> warns;
    std::vector<std::string> urls;   // every download asked for
    bool is_restarted_child() override { return false; }
    std::wstring self_path() override { return L"C:\\Games\\FFB Co-op.exe"; }
    bool download(const std::string& url, const std::wstring&, std::string* hex, std::uint64_t* got) override {
        ++downloads;
        urls.push_back(url);
        if (!download_ok) return false;
        *hex = ffb::sha256_hex(served);
        *got = served.size();
        return true;
    }
    bool move_replace(const std::wstring&, const std::wstring&) override { return true; }
    std::vector<std::wstring> removed;
    void remove(const std::wstring& p) override { removed.push_back(p); }
    bool restart(const std::wstring&) override { ++restarts; return true; }
    void note(const std::string&) override {}
    void warn(const std::string& line) override { warns.push_back(line); }
};

struct Start { std::string exe, cmdline, workdir; std::uint64_t steam_appid; };

int g_bad_waits = 0;   // summed over every FakeIo, checked once at the end

struct FakeIo : ffb::AppIo {
    ~FakeIo() override { g_bad_waits += bad_waits; }
    FakeNet net_;
    FakeSelfIo self_;
    std::vector<Start> starts;
    bool start_ok = true;
    int keys = 0;
    std::vector<std::string> outs, errs;

    ffb::Net& net() override { return net_; }
    ffb::SelfUpdateIo& self_update_io() override { return self_; }
    bool start_process(const std::string& exe, const std::string& cmdline, const std::string& workdir,
                       std::uint64_t steam_appid, std::string* why) override {
        starts.push_back({exe, cmdline, workdir, steam_appid});
        if (!start_ok) *why = "error " + std::to_string(start_code);
        return start_ok;
    }
    // Windows' code for a refused start. No `override` on purpose: this file then
    // also compiles against the code from before #80, where its test fails.
    unsigned long start_code = 2;
    unsigned long start_error() { return start_ok ? 0 : start_code; }
    // Every key wait must come after "Press any key to exit." is on the screen:
    // a wait with any other last line counts as a bad wait.
    int bad_waits = 0;
    void wait_key() override {
        ++keys;
        if (errs.empty() || errs.back() != "Press any key to exit.") ++bad_waits;
    }
    void out(const std::string& l) override { outs.push_back(l); }
    void err(const std::string& l) override { errs.push_back(l); }
    std::FILE* package_log() override { return nullptr; }
    // The keys this launcher trusts: the test key for every name, unless a test
    // hands in its own (#23).
    const ffb::TrustedKeys* trusted = nullptr;
    const ffb::TrustedKeys& trusted_keys() override { return trusted ? *trusted : ffb_test::test_keys(); }

    // The report screen (#51): what the player types, one line each, then the
    // end of input; the clipboard; the folders and names a report knows.
    std::deque<std::string> lines;
    int reads = 0;
    bool read_line(std::string* line) override {
        ++reads;
        if (lines.empty()) return false;
        *line = lines.front();
        lines.pop_front();
        return true;
    }
    std::vector<std::string> prompts;
    void prompt(const std::string& text) override { prompts.push_back(text); }
    bool clipboard_ok = true;
    std::vector<std::string> clipboard;
    bool set_clipboard(const std::string& text) override {
        clipboard.push_back(text);
        return clipboard_ok;
    }
    ffb::KnownFolders known;
    ffb::KnownFolders known_folders() override { return known; }
    ffb::PcIdentity who;
    ffb::PcIdentity pc_identity() override { return who; }
    fs::file_time_type now_ = fs::file_time_type::clock::now();
    fs::file_time_type now() override { return now_; }
};

struct TempFolder {
    fs::path path;
    TempFolder() {
        static int n = 0;
        path = fs::temp_directory_path() /
               ("ffb app test " + std::to_string(std::time(nullptr)) + "-" + std::to_string(std::rand()) +
                "-" + std::to_string(++n));
        fs::create_directories(path);
    }
    ~TempFolder() { std::error_code ec; fs::remove_all(path, ec); }
    std::string str() const { return path.u8string(); }
    fs::path pkg() const { return path / "FFB Co-op"; }
    fs::path dev() const { return path / "FFB Co-op dev"; }   // the dev exe's package folder (#26)
};

void write(const fs::path& p, const std::string& s) {
    fs::create_directories(p.parent_path());
    std::ofstream(p, std::ios::binary) << s;
}

std::string read(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    std::ostringstream ss;
    ss << in.rdbuf();
    return ss.str();
}

const std::string kSha0(64, '0');

std::string game_json(const std::string& id, const std::string& exe, std::uint64_t steam_appid = 0) {
    return "{\"id\":\"" + id + "\",\"name\":\"" + id + "\",\"exe\":\"" + exe +
           "\",\"steam_appid\":" + std::to_string(steam_appid) + ",\"manifest\":\"" + kManifestUrl +
           "\",\"launcher\":\"" + kLoader + "\"}";
}

// games.json with the launcher block at `version` and the two games below.
std::string games_json(const std::string& version = "0.1.0", const std::string& sha = kSha0,
                       std::uint64_t size = 1) {
    return "{\"schema\":1,\"signed_as\":\"games.json\",\"launcher\":{\"version\":\"" + version + "\",\"url\":\"" + kSelfUrl +
           "\",\"sha256\":\"" + sha + "\",\"size\":" + std::to_string(size) + "},\"games\":[" +
           game_json("mewgenics", "Mewgenics.exe") + "," + game_json("other", "Other.exe") + "]}";
}

const std::string kLoaderBytes = "loader bytes";
const std::string kDllBytes    = "dll bytes";

std::string manifest() {
    auto f = [](const std::string& name, const std::string& body) {
        return "{\"name\":\"" + name + "\",\"size\":" + std::to_string(body.size()) + ",\"sha256\":\"" +
               ffb::sha256_hex(body) + "\",\"required\":true}";
    };
    return "{\"signed_as\":\"mewgenics manifest\",\"version\":\"76.0.0\",\"wire\":34,\"files\":[" + f(kLoader, kLoaderBytes) + "," +
           f(kDll, kDllBytes) + "]}";
}

void serve_all(FakeIo& io) {
    io.net_.pages[ffb::kGamesJsonUrl] = {200, games_json()};
    io.net_.pages[kManifestUrl]       = {200, manifest()};
    io.net_.pages[kBase + kLoader]    = {200, kLoaderBytes};
    io.net_.pages[kBase + kDll]       = {200, kDllBytes};
}

ffb::AppInput input(const TempFolder& t, const std::string& tail = "") {
    ffb::AppInput in;
    in.game_folder = t.str();
    in.arg_tail    = tail;
    in.running     = {0, 1, 0};
    return in;
}

// What an earlier good online start leaves behind: games.json and the manifest
// kept, and the package's required files in place (both, or all but `missing`).
void install(const TempFolder& t, const std::string& missing = "") {
    write(t.pkg() / "games.json", games_json());
    write(t.pkg() / "manifest.json", manifest());
    if (missing != kLoader) write(t.pkg() / kLoader, kLoaderBytes);
    if (missing != kDll) write(t.pkg() / kDll, kDllBytes);
}

std::string q(const fs::path& p) { return "\"" + p.u8string() + "\""; }

bool has(const std::vector<std::string>& lines, const std::string& l) {
    for (const auto& x : lines) if (x == l) return true;
    return false;
}

void test_happy_path() {
    std::printf("happy path: package lands in FFB Co-op\\, the launcher starts with the game path\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    FakeIo io;
    serve_all(io);
    const int rc = ffb::run_app(input(t, "-windowed \"save slot 2\""), io);
    CHECK(rc == 0);
    CHECK(io.outs.size() >= 1 && io.outs[0].rfind("FFB Co-op ", 0) == 0);
    CHECK(read(t.pkg() / kLoader) == kLoaderBytes);
    CHECK(read(t.pkg() / kDll) == kDllBytes);
    CHECK(read(t.pkg() / "games.json") == games_json());   // kept for offline starts
    CHECK(read(t.pkg() / "manifest.json") == manifest());   // and the required-file list
    CHECK(io.starts.size() == 1);
    if (io.starts.size() == 1) {
        CHECK(io.starts[0].exe == (t.pkg() / kLoader).u8string());
        CHECK(io.starts[0].workdir == t.pkg().u8string());   // accepted default 7
        CHECK(io.starts[0].steam_appid == 0);   // games.json says 0: environment untouched (#28)
        // The temp folder name has spaces, so both paths arrive quoted; the
        // extra arguments follow unchanged.
        CHECK(io.starts[0].cmdline ==
              q(t.pkg() / kLoader) + " " + q(t.path / "Mewgenics.exe") + " -windowed \"save slot 2\"");
    }
    CHECK(io.keys == 0);
    CHECK(io.errs.empty());
}

void test_already_current() {
    std::printf("package already current: nothing downloaded, the launcher starts\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    write(t.pkg() / kLoader, kLoaderBytes);
    write(t.pkg() / kDll, kDllBytes);
    FakeIo io;
    serve_all(io);
    CHECK(ffb::run_app(input(t), io) == 0);
    CHECK(io.net_.asked.size() == 4);   // games.json, the manifest and their two .sig files, no file
    CHECK(io.starts.size() == 1);
    if (io.starts.size() == 1)
        CHECK(io.starts[0].cmdline == q(t.pkg() / kLoader) + " " + q(t.path / "Mewgenics.exe"));
}

void test_none_found() {
    std::printf("no supported game: the none screen, a key press, exit 1\n");
    TempFolder t;
    write(t.path / "readme.txt", "x");
    FakeIo io;
    serve_all(io);
    CHECK(ffb::run_app(input(t), io) == 1);
    CHECK(io.errs.size() == 4);
    if (io.errs.size() == 4) {
        CHECK(io.errs[0] == "Could not find a FFB modded game in " + t.str());
        CHECK(io.errs[1] == "Looking for: Mewgenics.exe, Other.exe");
        CHECK(io.errs[2] == "Put FFB Co-op.exe next to the game's exe and start it again.");
        CHECK(io.errs[3] == "Press any key to exit.");
    }
    CHECK(io.keys == 1);
    CHECK(io.starts.empty());
    CHECK(!fs::exists(t.pkg()));   // nothing written for a folder with no game
}

void test_two_found() {
    std::printf("two supported games: the two-games screen naming both, a key press, exit 1\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    write(t.path / "OTHER.EXE", "game");
    FakeIo io;
    serve_all(io);
    CHECK(ffb::run_app(input(t), io) == 1);
    CHECK(io.errs.size() == 3);
    if (io.errs.size() == 3) {
        CHECK(io.errs[0] == "Found more than one FFB modded game in " + t.str() + ": Mewgenics.exe, Other.exe");
        CHECK(io.errs[1] == "FFB Co-op.exe can only serve one game per folder.");
        CHECK(io.errs[2] == "Press any key to exit.");
    }
    CHECK(io.keys == 1);
    CHECK(io.starts.empty());
}

void test_offline_installed() {
    std::printf("server unreachable (games.json 404), package installed: one warning, the launcher starts\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    install(t);
    FakeIo io;   // serves nothing: every URL is a 404
    CHECK(ffb::run_app(input(t, "-x"), io) == 0);
    CHECK(io.errs.size() == 1);
    if (io.errs.size() == 1)
        CHECK(io.errs[0] == "Could not reach ffbcoop.com -- starting the installed version.");
    CHECK(io.keys == 0);
    CHECK(io.starts.size() == 1);
    if (io.starts.size() == 1)
        CHECK(io.starts[0].cmdline == q(t.pkg() / kLoader) + " " + q(t.path / "Mewgenics.exe") + " -x");
    CHECK(io.self_.downloads == 0);   // no games.json, no self-update
}

void test_offline_not_installed() {
    std::printf("server unreachable, nothing installed: the error, a key press, exit 1\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    FakeIo io;
    io.net_.pages[ffb::kGamesJsonUrl] = {0, ""};   // transport failure
    CHECK(ffb::run_app(input(t), io) == 1);
    CHECK(io.errs.size() == 2);
    if (io.errs.size() == 2) {
        CHECK(io.errs[0] == "Could not reach ffbcoop.com, and FFB Co-op is not installed in " + t.str() +
                                " yet. Connect to the internet and start it again.");
        CHECK(io.errs[1] == "Press any key to exit.");
    }
    CHECK(io.keys == 1);
    CHECK(io.starts.empty());
}

void test_offline_file_missing() {
    const std::string not_installed = "Could not reach ffbcoop.com, and FFB Co-op is not installed";
    for (const std::string& gone : {kLoader, kDll}) {
        std::printf("server unreachable, a required file (%s) gone: not installed\n", gone.c_str());
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        install(t, gone);
        FakeIo io;
        CHECK(ffb::run_app(input(t), io) == 1);
        CHECK(io.errs.size() == 2 && io.errs[0].rfind(not_installed, 0) == 0);
        CHECK(io.keys == 1);
        CHECK(io.starts.empty());
    }
    std::printf("server unreachable, every file there but no manifest kept: not installed\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    install(t);
    fs::remove(t.pkg() / "manifest.json");
    FakeIo io;
    CHECK(ffb::run_app(input(t), io) == 1);
    CHECK(io.errs.size() == 2 && io.errs[0].rfind(not_installed, 0) == 0);
    CHECK(io.starts.empty());
}

void test_offline_two_found() {
    std::printf("server unreachable, games.json kept, two game exes: the two-games screen\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    write(t.path / "Other.exe", "game");
    install(t);
    FakeIo io;
    CHECK(ffb::run_app(input(t), io) == 1);
    CHECK(has(io.errs, "Found more than one FFB modded game in " + t.str() + ": Mewgenics.exe, Other.exe"));
    CHECK(io.keys == 1);
    CHECK(io.starts.empty());
}

void test_sweep() {
    std::printf("every start sweeps the .old.exe a previous self-update left behind\n");
    TempFolder t;
    FakeIo io;
    ffb::run_app(input(t), io);
    CHECK(!io.self_.removed.empty() && io.self_.removed.front() == L"C:\\Games\\FFB Co-op.old.exe");
}

void test_offline_empty_folder() {
    std::printf("server unreachable, games.json kept, no game exe in the folder: the none screen\n");
    TempFolder t;
    install(t);
    FakeIo io;
    CHECK(ffb::run_app(input(t), io) == 1);
    CHECK(has(io.errs, "Could not find a FFB modded game in " + t.str()));
    CHECK(io.keys == 1);
}

void test_invalid_games_json() {
    std::printf("games.json invalid: treated as unreachable, with its own message\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    install(t);
    FakeIo io;
    io.net_.pages[ffb::kGamesJsonUrl] = {200, "{\"schema\":2}"};
    CHECK(ffb::run_app(input(t), io) == 0);
    CHECK(io.errs.size() == 1);
    if (io.errs.size() == 1) {
        const std::string pre = "ffbcoop.com sent a file this version cannot read (";
        const std::string post = ") -- starting the installed version.";
        CHECK(io.errs[0].rfind(pre, 0) == 0);
        CHECK(io.errs[0].size() > pre.size() + post.size() &&
              io.errs[0].compare(io.errs[0].size() - post.size(), post.size(), post) == 0);
    }
    CHECK(io.starts.size() == 1);

    TempFolder empty;
    write(empty.path / "Mewgenics.exe", "game");
    FakeIo io2;
    io2.net_.pages[ffb::kGamesJsonUrl] = {200, "not json"};
    CHECK(ffb::run_app(input(empty), io2) == 1);
    CHECK(io2.errs.size() == 2 && io2.errs[0].rfind("ffbcoop.com sent a file this version cannot read (", 0) == 0);
    CHECK(io2.errs.size() == 2 && io2.errs[0].find(", and FFB Co-op is not installed in " + empty.str()) != std::string::npos);
    CHECK(io2.keys == 1);
}

void test_manifest_unreachable_installed() {
    std::printf("games.json fine, manifest unreachable, package installed: warning, then start\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    install(t);
    FakeIo io;
    io.net_.pages[ffb::kGamesJsonUrl] = {200, games_json()};
    CHECK(ffb::run_app(input(t), io) == 0);
    CHECK(io.errs.size() == 1 && io.errs[0] == "Could not reach ffbcoop.com -- starting the installed version.");
    CHECK(io.starts.size() == 1);
}

void test_invalid_manifest() {
    const std::string pre  = "ffbcoop.com sent a file this version cannot read (";
    const std::string post = ") -- starting the installed version.";
    // Breaks the manifest rules: "files" must hold at least one entry.
    const std::string bad = "{\"signed_as\":\"mewgenics manifest\",\"version\":\"76.0.0\",\"wire\":34,\"files\":[]}";

    std::printf("games.json fine, manifest invalid, package installed: the cannot-read line, then start\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    install(t);
    FakeIo io;
    serve_all(io);
    io.net_.pages[kManifestUrl] = {200, bad};
    CHECK(ffb::run_app(input(t), io) == 0);
    CHECK(io.errs.size() == 1);
    if (io.errs.size() == 1) {
        CHECK(io.errs[0].rfind(pre, 0) == 0);
        CHECK(io.errs[0].size() > pre.size() + post.size() &&
              io.errs[0].compare(io.errs[0].size() - post.size(), post.size(), post) == 0);
    }
    CHECK(io.starts.size() == 1);
    CHECK(io.keys == 0);
    CHECK(read(t.pkg() / "manifest.json") == manifest());   // the kept one is not overwritten

    std::printf("games.json fine, manifest invalid, nothing installed: the not-installed screen\n");
    TempFolder t2;
    write(t2.path / "Mewgenics.exe", "game");
    FakeIo io2;
    serve_all(io2);
    io2.net_.pages[kManifestUrl] = {200, bad};
    CHECK(ffb::run_app(input(t2), io2) == 1);
    CHECK(io2.errs.size() == 2);
    if (io2.errs.size() == 2) {
        CHECK(io2.errs[0].rfind(pre, 0) == 0);
        CHECK(io2.errs[0].find("), and FFB Co-op is not installed in " + t2.str() +
                               " yet. Connect to the internet and start it again.") != std::string::npos);
        CHECK(io2.errs[1] == "Press any key to exit.");
    }
    CHECK(io2.keys == 1);
    CHECK(io2.starts.empty());
}

void test_download_failed_not_installed() {
    std::printf("a required file fails its sha256 on a fresh install: nothing to fall back on, key press\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    FakeIo io;
    serve_all(io);
    io.net_.pages[kBase + kDll] = {200, "tampered!"};   // same size as kDllBytes, other bytes
    CHECK(ffb::run_app(input(t), io) == 1);
    CHECK(io.errs.size() == 2 && io.errs[0].rfind("Could not update FFB Co-op (", 0) == 0);
    CHECK(io.errs.size() == 2 && io.errs[0].find(", and FFB Co-op is not installed in ") != std::string::npos);
    CHECK(io.keys == 1);
    CHECK(io.starts.empty());
    CHECK(!fs::exists(t.pkg() / kLoader));   // nothing replaced

    std::printf("a download fails with only the launcher there: the fetched manifest wants %s too\n", kDll.c_str());
    TempFolder t2;
    write(t2.path / "Mewgenics.exe", "game");
    write(t2.pkg() / kLoader, "old loader");
    FakeIo io2;
    serve_all(io2);
    io2.net_.pages[kBase + kDll] = {200, "tampered!"};
    CHECK(ffb::run_app(input(t2), io2) == 1);
    CHECK(io2.errs.size() == 2 && io2.errs[0].find(", and FFB Co-op is not installed in ") != std::string::npos);
    CHECK(io2.starts.empty());
}

void test_download_failed_installed() {
    std::printf("a required file fails its sha256 over an old install: warning, the old one starts\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    write(t.pkg() / kLoader, "old loader");
    write(t.pkg() / kDll, "old dll");   // no manifest kept: the fetched one decides
    FakeIo io;
    serve_all(io);
    io.net_.pages[kBase + kDll] = {200, "tampered!"};
    CHECK(ffb::run_app(input(t), io) == 0);
    CHECK(io.errs.size() == 1 && io.errs[0].rfind("Could not update FFB Co-op (", 0) == 0);
    CHECK(read(t.pkg() / kLoader) == "old loader");
    CHECK(io.starts.size() == 1);
    CHECK(io.keys == 0);
}

void test_self_update_failed() {
    std::printf("a newer launcher whose download fails: one warning, the flow carries on and starts\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    FakeIo io;
    serve_all(io);
    io.net_.pages[ffb::kGamesJsonUrl] = {200, games_json("0.2.0")};
    CHECK(ffb::run_app(input(t), io) == 0);
    CHECK(io.self_.downloads == 1);
    CHECK(io.self_.warns.size() == 1);
    CHECK(io.self_.restarts == 0);
    CHECK(io.starts.size() == 1);
    CHECK(io.keys == 0);
}

void test_self_update_restart() {
    std::printf("a newer launcher that checks out: restarted, nothing else happens, exit 0\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    FakeIo io;
    serve_all(io);
    io.self_.download_ok = true;
    io.self_.served      = "new exe";
    io.net_.pages[ffb::kGamesJsonUrl] = {200, games_json("0.2.0", ffb::sha256_hex("new exe"), 7)};
    CHECK(ffb::run_app(input(t), io) == 0);
    CHECK(io.self_.restarts == 1);
    CHECK(io.starts.empty());
    CHECK(!fs::exists(t.pkg()));   // the restarted exe does the rest
}

void test_start_fails() {
    std::printf("the launcher will not start: an error naming it, a key press, exit 1\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    FakeIo io;
    serve_all(io);
    io.start_ok = false;
    CHECK(ffb::run_app(input(t), io) == 1);
    CHECK(io.errs.size() == 2 && io.errs[0] == "Could not start " + (t.pkg() / kLoader).u8string() + " (error 2)");
    CHECK(io.keys == 1);
}

void test_start_blocked_by_scanner() {
    std::printf("the launcher is blocked with error 225: the screen says a virus scanner did it (#80)\n");
    for (unsigned long code : {225ul, 5ul, 193ul, 226ul}) {
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        FakeIo io;
        serve_all(io);
        io.start_ok   = false;
        io.start_code = code;
        CHECK(ffb::run_app(input(t), io) == 1);
        const std::string named = "Could not start " + (t.pkg() / kLoader).u8string();
        CHECK(io.errs.size() == 2 &&
              io.errs[0] == named + (code == 225 ? std::string(" -- a virus scanner on this PC blocked it")
                                                 : " (error " + std::to_string(code) + ")"));
        CHECK(io.keys == 1);
    }
}

void test_steam_appid_reaches_start() {
    std::printf("games.json steam_appid 686060: the launcher is started with that id (#28)\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    FakeIo io;
    serve_all(io);
    io.net_.pages[ffb::kGamesJsonUrl] = {
        200, "{\"schema\":1,\"signed_as\":\"games.json\",\"launcher\":{\"version\":\"0.1.0\",\"url\":\"" + kSelfUrl +
                 "\",\"sha256\":\"" + kSha0 + "\",\"size\":1},\"games\":[" +
                 game_json("mewgenics", "Mewgenics.exe", 686060) + "]}"};
    CHECK(ffb::run_app(input(t), io) == 0);
    CHECK(io.starts.size() == 1);
    if (io.starts.size() == 1) CHECK(io.starts[0].steam_appid == 686060);
}

void test_version_switch() {
    std::printf("--version alone: the version line, exit 0, no network, nothing written\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    FakeIo io;
    serve_all(io);
    CHECK(ffb::run_app(input(t, "--version"), io) == 0);
    CHECK(io.outs.size() == 1 && io.outs[0].rfind("FFB Co-op ", 0) == 0);
    CHECK(io.net_.asked.empty());
    CHECK(io.starts.empty());
    CHECK(io.keys == 0);
    CHECK(!fs::exists(t.pkg()));

    FakeIo io3;
    CHECK(ffb::run_app(input(t, "--version  "), io3) == 0);   // trailing blanks as typed
    CHECK(io3.net_.asked.empty());

    std::printf("--version with more arguments: not the switch, passed on like any other\n");
    FakeIo io2;
    serve_all(io2);
    CHECK(ffb::run_app(input(t, "--version -x"), io2) == 0);
    CHECK(io2.starts.size() == 1 &&
          io2.starts[0].cmdline == q(t.pkg() / kLoader) + " " + q(t.path / "Mewgenics.exe") + " --version -x");
}

// Every file under `dir`, path -> bytes: equal snapshots mean nothing in the
// game folder changed, was added or went away.
std::map<std::string, std::string> snapshot(const fs::path& dir) {
    std::map<std::string, std::string> m;
    for (const auto& e : fs::recursive_directory_iterator(dir))
        m[e.path().u8string()] = e.is_regular_file() ? read(e.path()) : std::string("<dir>");
    return m;
}

const std::string kGamesSigUrl    = std::string(ffb::kGamesJsonUrl) + ".sig";
const std::string kManifestSigUrl = kManifestUrl + ".sig";
const std::string kUnsignedPre    = "ffbcoop.com sent a file without a valid signature (";
const std::string kInstalledPost  = ") -- starting the installed version.";

// One way to get a signature wrong: what the server sends as the .sig, and the
// reason the launcher gives, from docs/SPEC.md "Signatures".
struct BadSig { const char* what; int status; std::string body; std::string reason; };

std::vector<BadSig> bad_sigs(const std::string& file_name, const std::string& sig_url,
                             const std::string& served, const std::string& genuine) {
    const std::string mismatch = file_name + ": the signature does not match";
    return {
        {"no .sig (404)", 404, "", (file_name == "games.json" ? "games.json is not signed: " : "the manifest is not signed: ") +
                                       sig_url + " said HTTP 404"},
        {"empty .sig", 200, "", file_name + ": the signature is not 128 hex digits"},
        {"signed by a key nobody trusts", 200,
         ffb_test::sign(served, ffb_test::kOtherSeedHex, ffb_test::kOtherPublicHex), mismatch},
        {"the genuine file's .sig on tampered bytes", 200, ffb_test::sign(genuine), mismatch},
    };
}

void test_games_json_unsigned() {
    // The attack: a games.json advertising a newer launcher whose bytes check
    // out. Signed, it restarts into the new exe (test_self_update_restart);
    // unsigned or badly signed it must not even be read.
    const std::string genuine = games_json();
    const std::string served  = games_json("0.2.0", ffb::sha256_hex("new exe"), 7);
    for (const BadSig& b : bad_sigs("games.json", kGamesSigUrl, served, genuine)) {
        std::printf("games.json %s, package installed: warning, no self-update, the installed version starts\n", b.what);
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        install(t);
        const auto before = snapshot(t.path);
        FakeIo io;
        serve_all(io);
        io.self_.download_ok = true;
        io.self_.served      = "new exe";
        io.net_.pages[ffb::kGamesJsonUrl] = {200, served};
        io.net_.pages[kGamesSigUrl]       = {b.status, b.body};
        CHECK(ffb::run_app(input(t), io) == 0);
        CHECK(io.errs.size() == 1);
        if (io.errs.size() == 1) CHECK(io.errs[0] == kUnsignedPre + b.reason + kInstalledPost);
        CHECK(io.self_.downloads == 0);
        CHECK(io.self_.restarts == 0);
        CHECK(io.starts.size() == 1);
        CHECK(io.keys == 0);
        CHECK(snapshot(t.path) == before);   // nothing kept from it, no package update
        CHECK(!io.net_.asked.empty() && io.net_.asked.back() == kGamesSigUrl);   // the manifest never asked
    }

    std::printf("games.json unsigned, nothing installed: the not-installed screen\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    FakeIo io;
    serve_all(io);
    io.net_.pages[kGamesSigUrl] = {404, ""};
    CHECK(ffb::run_app(input(t), io) == 1);
    CHECK(io.errs.size() == 2);
    if (io.errs.size() == 2)
        CHECK(io.errs[0] == kUnsignedPre + "games.json is not signed: " + kGamesSigUrl + " said HTTP 404), and FFB Co-op "
                            "is not installed in " + t.str() + " yet. Connect to the internet and start it again.");
    CHECK(io.keys == 1);
    CHECK(io.starts.empty());
    CHECK(!fs::exists(t.pkg()));

    std::printf("games.json.sig gets no answer: treated as unreachable\n");
    TempFolder t2;
    write(t2.path / "Mewgenics.exe", "game");
    install(t2);
    FakeIo io2;
    serve_all(io2);
    io2.net_.pages[ffb::kGamesJsonUrl] = {200, served};
    io2.net_.pages[kGamesSigUrl]       = {0, ""};
    CHECK(ffb::run_app(input(t2), io2) == 0);
    CHECK(io2.errs.size() == 1 && io2.errs[0] == "Could not reach ffbcoop.com -- starting the installed version.");
    CHECK(io2.self_.downloads == 0);
}

void test_games_json_default_keys() {
    std::printf("the real exe's keys: a games.json signed with the test key is refused\n");
    struct RealKeysIo : FakeIo {
        const ffb::TrustedKeys& trusted_keys() override { return ffb::AppIo::trusted_keys(); }
    };
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    install(t);
    RealKeysIo io;
    serve_all(io);
    io.net_.pages[ffb::kGamesJsonUrl] = {200, games_json("0.2.0")};
    CHECK(ffb::run_app(input(t), io) == 0);
    CHECK(io.errs.size() == 1 && io.errs[0] == kUnsignedPre + "games.json: the signature does not match" + kInstalledPost);
    CHECK(io.self_.downloads == 0);
}

void test_manifest_unsigned() {
    // The attack: the manifest swaps mewcoop.dll and its sha256. Valid in every
    // other way, so only the signature can refuse it.
    const std::string evil = "evil dll";
    auto manifest_with = [](const std::string& dll) {
        auto f = [](const std::string& name, const std::string& body) {
            return "{\"name\":\"" + name + "\",\"size\":" + std::to_string(body.size()) + ",\"sha256\":\"" +
                   ffb::sha256_hex(body) + "\",\"required\":true}";
        };
        return "{\"signed_as\":\"mewgenics manifest\",\"version\":\"77.0.0\",\"wire\":34,\"files\":[" +
               f(kLoader, kLoaderBytes) + "," + f(kDll, dll) + "]}";
    };
    const std::string forged = manifest_with(evil);
    for (const BadSig& b : bad_sigs("the manifest", kManifestSigUrl, forged, manifest())) {
        std::printf("manifest %s, package installed: warning, no file in the game folder changes, the installed version starts\n",
                    b.what);
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        install(t);
        // The kept games.json differs from the one served, so a re-save would show.
        write(t.pkg() / "games.json", games_json("0.0.9"));
        const auto before = snapshot(t.path);
        FakeIo io;
        serve_all(io);
        io.net_.pages[kManifestUrl]    = {200, forged};
        io.net_.pages[kBase + kDll]    = {200, evil};
        io.net_.pages[kManifestSigUrl] = {b.status, b.body};
        CHECK(ffb::run_app(input(t), io) == 0);
        CHECK(io.errs.size() == 1);
        if (io.errs.size() == 1) CHECK(io.errs[0] == kUnsignedPre + b.reason + kInstalledPost);
        CHECK(io.starts.size() == 1);
        CHECK(io.keys == 0);
        CHECK(snapshot(t.path) == before);
        bool fetched_dll = false;
        for (const auto& u : io.net_.asked) if (u == kBase + kDll) fetched_dll = true;
        CHECK(!fetched_dll);
    }

    std::printf("manifest unsigned, nothing installed: the not-installed screen, no FFB Co-op folder made\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    FakeIo io;
    serve_all(io);
    io.net_.pages[kManifestSigUrl] = {404, ""};
    CHECK(ffb::run_app(input(t), io) == 1);
    CHECK(io.errs.size() == 2 && io.errs[0].rfind(kUnsignedPre + "the manifest is not signed: ", 0) == 0);
    CHECK(io.keys == 1);
    CHECK(io.starts.empty());
    CHECK(!fs::exists(t.pkg()));

    std::printf("control: the same forged manifest, validly signed, is installed -- only the signature refused it\n");
    TempFolder t2;
    write(t2.path / "Mewgenics.exe", "game");
    install(t2);
    FakeIo io2;
    serve_all(io2);
    io2.net_.pages[kManifestUrl] = {200, forged};
    io2.net_.pages[kBase + kDll] = {200, evil};
    CHECK(ffb::run_app(input(t2), io2) == 0);
    CHECK(read(t2.pkg() / kDll) == evil);
}

// --- what a signed file says it is, and replay (#23) ----------------------------
//
// The warnings are docs/SPEC.md "Signatures", "What the launcher does".

const std::string kWrongAddressPre = "ffbcoop.com sent a signed file meant for another address (";

// `text` with its first `from` replaced by `to`.
std::string with(std::string text, const std::string& from, const std::string& to) {
    const std::size_t at = text.find(from);
    if (at != std::string::npos) text.replace(at, from.size(), to);
    return text;
}

bool was_asked(const std::vector<std::string>& asked, const std::string& url) {
    for (const auto& a : asked) if (a == url) return true;
    return false;
}

// Game B: "other", next to Other.exe, with its own manifest address. Game A is
// mewgenics, whose manifest is at kManifestUrl.
const std::string kOtherManifestUrl = "https://example.test/other/manifest.json";
const std::string kOtherBase        = "https://example.test/other/";

std::string two_games_json() {
    return "{\"schema\":1,\"signed_as\":\"games.json\",\"launcher\":{\"version\":\"0.1.0\",\"url\":\"" + kSelfUrl +
           "\",\"sha256\":\"" + kSha0 + "\",\"size\":1},\"games\":[" + game_json("mewgenics", "Mewgenics.exe") +
           ",{\"id\":\"other\",\"name\":\"Other\",\"exe\":\"Other.exe\",\"steam_appid\":0,\"manifest\":\"" +
           kOtherManifestUrl + "\",\"launcher\":\"" + kLoader + "\"}]}";
}

// Game B's own manifest: the same two file names, its own dll.
const std::string kOtherDllBytes = "other dll bytes";
std::string other_manifest() {
    const std::string m = with(manifest(), "mewgenics manifest", "other manifest");
    return with(with(m, ffb::sha256_hex(kDllBytes), ffb::sha256_hex(kOtherDllBytes)),
                "\"size\":" + std::to_string(kDllBytes.size()), "\"size\":" + std::to_string(kOtherDllBytes.size()));
}

void test_manifest_wrong_address() {
    // The issue's Log check: game A's genuine, validly signed manifest served at
    // game B's address. Its signature checks out; only its name refuses it.
    const std::string reason = "the manifest is signed as \"mewgenics manifest\", not \"other manifest\"";

    std::printf("game A's signed manifest at game B's address, B installed: warning, nothing changes, B's installed version starts\n");
    TempFolder t;
    write(t.path / "Other.exe", "game");
    // The kept games.json differs from the one served, so a re-save would show.
    write(t.pkg() / "games.json", with(two_games_json(), "\"version\":\"0.1.0\"", "\"version\":\"0.0.9\""));
    write(t.pkg() / "manifest.json", other_manifest());
    write(t.pkg() / kLoader, kLoaderBytes);
    write(t.pkg() / kDll, kOtherDllBytes);
    const auto before = snapshot(t.path);
    FakeIo io;
    io.net_.pages[ffb::kGamesJsonUrl]   = {200, two_games_json()};
    io.net_.pages[kOtherManifestUrl]    = {200, manifest()};   // game A's; its .sig is valid
    io.net_.pages[kOtherBase + kLoader] = {200, kLoaderBytes};
    io.net_.pages[kOtherBase + kDll]    = {200, kDllBytes};
    CHECK(ffb::run_app(input(t), io) == 0);
    CHECK(io.errs.size() == 1);
    if (io.errs.size() == 1) CHECK(io.errs[0] == kWrongAddressPre + reason + kInstalledPost);
    CHECK(io.starts.size() == 1);
    if (io.starts.size() == 1)
        CHECK(io.starts[0].cmdline == q(t.pkg() / kLoader) + " " + q(t.path / "Other.exe"));
    CHECK(io.keys == 0);
    CHECK(snapshot(t.path) == before);
    CHECK(was_asked(io.net_.asked, kOtherManifestUrl + ".sig"));   // the signature was checked, and passed
    CHECK(!was_asked(io.net_.asked, kOtherBase + kDll));

    std::printf("game A's signed manifest at game B's address, nothing installed: the not-installed screen, no folder made\n");
    TempFolder t2;
    write(t2.path / "Other.exe", "game");
    FakeIo io2;
    io2.net_.pages[ffb::kGamesJsonUrl] = {200, two_games_json()};
    io2.net_.pages[kOtherManifestUrl]  = {200, manifest()};
    CHECK(ffb::run_app(input(t2), io2) == 1);
    CHECK(io2.errs.size() == 2);
    if (io2.errs.size() == 2)
        CHECK(io2.errs[0] == kWrongAddressPre + reason + "), and FFB Co-op is not installed in " + t2.str() +
                             " yet. Connect to the internet and start it again.");
    CHECK(io2.starts.empty());
    CHECK(!fs::exists(t2.pkg()));

    std::printf("a signed manifest that does not say what it is: refused the same way\n");
    TempFolder t3;
    write(t3.path / "Mewgenics.exe", "game");
    install(t3);
    const auto before3 = snapshot(t3.path);
    FakeIo io3;
    serve_all(io3);
    io3.net_.pages[kManifestUrl] = {200, with(manifest(), "\"signed_as\":\"mewgenics manifest\",", "")};
    CHECK(ffb::run_app(input(t3), io3) == 0);
    CHECK(io3.errs.size() == 1);
    if (io3.errs.size() == 1)
        CHECK(io3.errs[0] == kWrongAddressPre + "the manifest does not say which file it is (no \"signed_as\")" +
                             kInstalledPost);
    CHECK(snapshot(t3.path) == before3);

    std::printf("control: game B's own manifest at game B's address installs\n");
    TempFolder t4;
    write(t4.path / "Other.exe", "game");
    FakeIo io4;
    io4.net_.pages[ffb::kGamesJsonUrl]   = {200, two_games_json()};
    io4.net_.pages[kOtherManifestUrl]    = {200, other_manifest()};
    io4.net_.pages[kOtherBase + kLoader] = {200, kLoaderBytes};
    io4.net_.pages[kOtherBase + kDll]    = {200, kOtherDllBytes};
    CHECK(ffb::run_app(input(t4), io4) == 0);
    CHECK(io4.errs.empty());
    CHECK(read(t4.pkg() / kDll) == kOtherDllBytes);
    CHECK(read(t4.pkg() / "manifest.json") == other_manifest());
}

void test_games_json_wrong_address() {
    // A games.json that would restart into a new exe, signed with the trusted
    // key, but not named as the public games.json.
    const std::string newer = games_json("0.2.0", ffb::sha256_hex("new exe"), 7);
    struct Case { const char* what; std::string served; std::string reason; };
    const Case cases[] = {
        {"the dev games.json", with(newer, "\"signed_as\":\"games.json\"", "\"signed_as\":\"dev games.json\""),
         "games.json is signed as \"dev games.json\", not \"games.json\""},
        {"a games.json that does not say what it is", with(newer, "\"signed_as\":\"games.json\",", ""),
         "games.json does not say which file it is (no \"signed_as\")"},
    };
    for (const Case& c : cases) {
        std::printf("%s at the public address, signed: warning, no self-update, the installed version starts\n", c.what);
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        install(t);
        const auto before = snapshot(t.path);
        FakeIo io;
        serve_all(io);
        io.self_.download_ok = true;
        io.self_.served      = "new exe";
        io.net_.pages[ffb::kGamesJsonUrl] = {200, c.served};
        CHECK(ffb::run_app(input(t), io) == 0);
        CHECK(io.errs.size() == 1);
        if (io.errs.size() == 1) CHECK(io.errs[0] == kWrongAddressPre + c.reason + kInstalledPost);
        CHECK(io.self_.downloads == 0);
        CHECK(io.self_.restarts == 0);
        CHECK(io.starts.size() == 1);
        CHECK(snapshot(t.path) == before);
        CHECK(!io.net_.asked.empty() && io.net_.asked.back() == kGamesSigUrl);   // the manifest never asked
    }
}

void test_games_json_replay() {
    // An old genuine games.json served again, to hold launchers back: it names
    // launcher 0.1.0, and this one is 0.2.0.
    auto newer_input = [](const TempFolder& t) {
        ffb::AppInput in = input(t);
        in.running = {0, 2, 0};
        return in;
    };
    const std::string pre = "ffbcoop.com sent an older games.json (launcher 0.1.0, this is 0.2.0)";

    std::printf("games.json naming an older launcher, package installed: warning, nothing changes, the installed version starts\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    install(t);
    write(t.pkg() / "games.json", games_json("0.2.0"));   // what this launcher kept last time
    const auto before = snapshot(t.path);
    FakeIo io;
    serve_all(io);   // games_json() names 0.1.0 and is validly signed
    CHECK(ffb::run_app(newer_input(t), io) == 0);
    CHECK(io.errs.size() == 1);
    if (io.errs.size() == 1) CHECK(io.errs[0] == pre + " -- starting the installed version.");
    CHECK(io.starts.size() == 1);
    CHECK(io.self_.downloads == 0);
    CHECK(snapshot(t.path) == before);   // the old file is not kept, the package not touched
    CHECK(!io.net_.asked.empty() && io.net_.asked.back() == kGamesSigUrl);   // the manifest never asked

    std::printf("games.json naming an older launcher, nothing installed: the not-installed screen\n");
    TempFolder t2;
    write(t2.path / "Mewgenics.exe", "game");
    FakeIo io2;
    serve_all(io2);
    CHECK(ffb::run_app(newer_input(t2), io2) == 1);
    CHECK(io2.errs.size() == 2);
    if (io2.errs.size() == 2)
        CHECK(io2.errs[0] == pre + ", and FFB Co-op is not installed in " + t2.str() +
                             " yet. Connect to the internet and start it again.");
    CHECK(!fs::exists(t2.pkg()));

    std::printf("control: a games.json naming this launcher's own version is read and acted on\n");
    TempFolder t3;
    write(t3.path / "Mewgenics.exe", "game");
    FakeIo io3;
    serve_all(io3);
    io3.net_.pages[ffb::kGamesJsonUrl] = {200, games_json("0.2.0")};
    CHECK(ffb::run_app(newer_input(t3), io3) == 0);
    CHECK(io3.errs.empty());
    CHECK(read(t3.pkg() / kDll) == kDllBytes);
}

void test_wrong_key() {
    // #23 review, finding 1: a game's own key (TEST 2, which may sign only
    // "other manifest") signs a file it may not. The signature is valid and the
    // name is the one asked for; only the key's allowed names refuse it.
    const std::string pre = "ffbcoop.com sent a file signed by a key that may not sign it (";
    auto by_game_key = [](const std::string& body) { return ffb_test::sign(body, ffb_test::kOtherSeedHex, ffb_test::kOtherPublicHex); };

    std::printf("a game's key signs games.json: warning, no self-update, the installed version starts\n");
    {
        const std::string newer = games_json("0.2.0", ffb::sha256_hex("new exe"), 7);
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        install(t);
        const auto before = snapshot(t.path);
        FakeIo io;
        io.trusted = &ffb_test::game_keys();
        serve_all(io);
        io.self_.download_ok = true;
        io.self_.served      = "new exe";
        io.net_.pages[ffb::kGamesJsonUrl] = {200, newer};
        io.net_.pages[kGamesSigUrl]       = {200, by_game_key(newer)};
        CHECK(ffb::run_app(input(t), io) == 0);
        CHECK(io.errs.size() == 1);
        if (io.errs.size() == 1)
            CHECK(io.errs[0] == pre + "games.json is signed as \"games.json\" by a key that may sign only \"other "
                                      "manifest\"" + kInstalledPost);
        CHECK(io.self_.downloads == 0);
        CHECK(io.self_.restarts == 0);
        CHECK(io.starts.size() == 1);
        CHECK(snapshot(t.path) == before);
    }

    std::printf("a game's key signs another game's manifest, at that game's address: warning, nothing changes\n");
    {
        const std::string forged = with(manifest(), ffb::sha256_hex(kDllBytes), ffb::sha256_hex("evil dll"));
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        install(t);
        // The kept games.json differs from the one served, so a re-save would show.
        write(t.pkg() / "games.json", games_json("0.0.9"));
        const auto before = snapshot(t.path);
        FakeIo io;
        io.trusted = &ffb_test::game_keys();
        serve_all(io);   // games.json signed with TEST 1, which may sign it
        io.net_.pages[kManifestUrl]    = {200, forged};   // says "mewgenics manifest"
        io.net_.pages[kManifestSigUrl] = {200, by_game_key(forged)};
        io.net_.pages[kBase + kDll]    = {200, "evil dll"};
        CHECK(ffb::run_app(input(t), io) == 0);
        CHECK(io.errs.size() == 1);
        if (io.errs.size() == 1)
            CHECK(io.errs[0] == pre + "the manifest is signed as \"mewgenics manifest\" by a key that may sign only "
                                      "\"other manifest\"" + kInstalledPost);
        CHECK(io.starts.size() == 1);
        CHECK(snapshot(t.path) == before);
        CHECK(!was_asked(io.net_.asked, kBase + kDll));
    }

    std::printf("control: a game's key signs its own game's manifest, which installs\n");
    {
        TempFolder t;
        write(t.path / "Other.exe", "game");
        FakeIo io;
        io.trusted = &ffb_test::game_keys();
        io.net_.pages[ffb::kGamesJsonUrl]     = {200, two_games_json()};
        io.net_.pages[kOtherManifestUrl]      = {200, other_manifest()};
        io.net_.pages[kOtherManifestUrl + ".sig"] = {200, by_game_key(other_manifest())};
        io.net_.pages[kOtherBase + kLoader]   = {200, kLoaderBytes};
        io.net_.pages[kOtherBase + kDll]      = {200, kOtherDllBytes};
        CHECK(ffb::run_app(input(t), io) == 0);
        CHECK(io.errs.empty());
        CHECK(read(t.pkg() / kDll) == kOtherDllBytes);
    }
}

// --- the dev channel (#26) ------------------------------------------------------
//
// The same run_app with the dev channel in AppInput, as FFB Co-op - dev.exe runs
// it. The URLs and the folder name are written out from docs/SPEC.md "Dev
// channel", not read from src/channel.cpp; test_channel checks the table
// against the same strings.

const std::string kDevGamesUrl    = "https://ffbcoop.com/dev/games.json";
const std::string kDevManifestUrl = "https://ffbcoop.com/dev/mewgenics/manifest.json";
const std::string kDevBase        = "https://ffbcoop.com/dev/mewgenics/";
const std::string kDevSelfUrl     = "https://ffbcoop.com/dev/launcher/FFB%20Co-op%20-%20dev.exe";
const std::string kDevPrefix      = "https://ffbcoop.com/dev/";

std::string dev_games_json(const std::string& version = "1.0.1", const std::string& sha = kSha0,
                           std::uint64_t size = 1) {
    return "{\"schema\":1,\"signed_as\":\"dev games.json\",\"launcher\":{\"version\":\"" + version + "\",\"url\":\"" + kDevSelfUrl +
           "\",\"sha256\":\"" + sha + "\",\"size\":" + std::to_string(size) + "},\"games\":[" +
           "{\"id\":\"mewgenics\",\"name\":\"Mewgenics\",\"exe\":\"Mewgenics.exe\",\"steam_appid\":0,"
           "\"manifest\":\"" + kDevManifestUrl + "\",\"launcher\":\"" + kLoader + "\"}]}";
}

const std::string kDevDllBytes = "dev dll bytes";

std::string dev_manifest() {
    auto f = [](const std::string& name, const std::string& body) {
        return "{\"name\":\"" + name + "\",\"size\":" + std::to_string(body.size()) + ",\"sha256\":\"" +
               ffb::sha256_hex(body) + "\",\"required\":true}";
    };
    return "{\"signed_as\":\"mewgenics manifest\",\"version\":\"77.0.0\",\"files\":[" + f(kLoader, kLoaderBytes) + "," + f(kDll, kDevDllBytes) + "]}";
}

void serve_dev(FakeIo& io) {
    io.net_.pages[kDevGamesUrl]       = {200, dev_games_json()};
    io.net_.pages[kDevManifestUrl]    = {200, dev_manifest()};
    io.net_.pages[kDevBase + kLoader] = {200, kLoaderBytes};
    io.net_.pages[kDevBase + kDll]    = {200, kDevDllBytes};
}

ffb::AppInput dev_input(const TempFolder& t, const std::string& tail = "") {
    ffb::AppInput in = input(t, tail);
    in.channel = &ffb::dev_channel();
    in.running = {1, 0, 1};
    return in;
}

void install_dev(const TempFolder& t) {
    write(t.dev() / "games.json", dev_games_json());
    write(t.dev() / "manifest.json", dev_manifest());
    write(t.dev() / kLoader, kLoaderBytes);
    write(t.dev() / kDll, kDevDllBytes);
}

bool all_under(const std::vector<std::string>& urls, const std::string& prefix) {
    for (const auto& u : urls) if (u.compare(0, prefix.size(), prefix) != 0) return false;
    return true;
}

bool any_has(const std::vector<std::string>& urls, const std::string& part) {
    for (const auto& u : urls) if (u.find(part) != std::string::npos) return true;
    return false;
}

void test_dev_beside_public() {
    std::printf("dev exe beside an installed FFB Co-op\\: installs into FFB Co-op dev\\, FFB Co-op\\ untouched\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    install(t);
    const auto public_before = snapshot(t.pkg());
    FakeIo io;
    serve_all(io);   // the public channel is live too; the dev exe must not read it
    serve_dev(io);
    CHECK(ffb::run_app(dev_input(t, "-x"), io) == 0);
    CHECK(read(t.dev() / kLoader) == kLoaderBytes);
    CHECK(read(t.dev() / kDll) == kDevDllBytes);
    CHECK(read(t.dev() / "games.json") == dev_games_json());
    CHECK(read(t.dev() / "manifest.json") == dev_manifest());
    CHECK(snapshot(t.pkg()) == public_before);
    CHECK(read(t.pkg() / kDll) == kDllBytes);
    CHECK(!io.net_.asked.empty() && all_under(io.net_.asked, kDevPrefix));
    CHECK(io.starts.size() == 1);
    if (io.starts.size() == 1) {
        CHECK(io.starts[0].exe == (t.dev() / kLoader).u8string());
        CHECK(io.starts[0].workdir == t.dev().u8string());
        CHECK(io.starts[0].cmdline == q(t.dev() / kLoader) + " " + q(t.path / "Mewgenics.exe") + " -x");
    }
    CHECK(io.errs.empty());
    CHECK(io.outs.size() >= 1 && io.outs[0].rfind("FFB Co-op", 0) == 0);
}

void test_public_never_dev() {
    std::printf("public exe with a dev install beside it: never asks the dev channel, dev folder untouched\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    install_dev(t);
    const auto dev_before = snapshot(t.dev());
    FakeIo io;
    serve_all(io);
    serve_dev(io);
    CHECK(ffb::run_app(input(t), io) == 0);
    CHECK(!io.net_.asked.empty() && !any_has(io.net_.asked, "/dev/"));
    CHECK(io.starts.size() == 1 && io.starts[0].exe == (t.pkg() / kLoader).u8string());
    CHECK(snapshot(t.dev()) == dev_before);

    std::printf("public exe offline with only a dev install: not installed (it never borrows FFB Co-op dev\\)\n");
    TempFolder t2;
    write(t2.path / "Mewgenics.exe", "game");
    install_dev(t2);
    FakeIo io2;   // every URL a 404
    CHECK(ffb::run_app(input(t2), io2) == 1);
    CHECK(io2.starts.empty() && io2.keys == 1);
    CHECK(!fs::exists(t2.pkg()));
}

void test_dev_offline() {
    std::printf("dev exe offline with only FFB Co-op\\ installed: not installed (it never borrows FFB Co-op\\)\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    install(t);
    const auto public_before = snapshot(t.pkg());
    FakeIo io;   // every URL a 404
    CHECK(ffb::run_app(dev_input(t), io) == 1);
    CHECK(io.errs.size() == 2);
    if (io.errs.size() == 2)
        CHECK(io.errs[0] == "Could not reach ffbcoop.com, and FFB Co-op is not installed in " + t.str() +
                                " yet. Connect to the internet and start it again.");
    CHECK(io.starts.empty());
    CHECK(snapshot(t.pkg()) == public_before);

    std::printf("dev exe offline with FFB Co-op dev\\ installed: one warning, the installed dev package starts\n");
    install_dev(t);
    FakeIo io2;
    CHECK(ffb::run_app(dev_input(t), io2) == 0);
    CHECK(io2.errs.size() == 1 && io2.errs[0] == "Could not reach ffbcoop.com -- starting the installed version.");
    CHECK(io2.starts.size() == 1 && io2.starts[0].exe == (t.dev() / kLoader).u8string());
    CHECK(io2.self_.downloads == 0);
    CHECK(snapshot(t.pkg()) == public_before);
}

void test_dev_login_refused() {
    std::printf("dev games.json answers 401: one warning, the installed dev package starts, no prompt\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    install_dev(t);
    FakeIo io;
    serve_dev(io);
    io.net_.pages[kDevGamesUrl] = {401, ""};
    CHECK(ffb::run_app(dev_input(t), io) == 0);
    CHECK(io.errs.size() == 1 &&
          io.errs[0] == "ffbcoop.com refused the dev password (HTTP 401) -- starting the installed version.");
    CHECK(io.outs.size() == 2);   // the version line and "Starting ...": nothing asks for anything
    CHECK(io.keys == 0);
    CHECK(io.self_.downloads == 0);
    CHECK(io.starts.size() == 1 && io.starts[0].exe == (t.dev() / kLoader).u8string());

    std::printf("dev games.json answers 401 with nothing installed: the not-installed screen\n");
    TempFolder t1;
    write(t1.path / "Mewgenics.exe", "game");
    FakeIo io1;
    serve_dev(io1);
    io1.net_.pages[kDevGamesUrl] = {401, ""};
    CHECK(ffb::run_app(dev_input(t1), io1) == 1);
    CHECK(io1.errs.size() == 2);
    if (io1.errs.size() == 2)
        CHECK(io1.errs[0] == "ffbcoop.com refused the dev password (HTTP 401), and FFB Co-op is not installed in " +
                                 t1.str() + " yet. Connect to the internet and start it again.");
    CHECK(io1.starts.empty());

    std::printf("the public exe never treats a 401 as a password problem\n");
    TempFolder t2;
    write(t2.path / "Mewgenics.exe", "game");
    install(t2);
    FakeIo io2;
    io2.net_.pages[ffb::kGamesJsonUrl] = {401, ""};
    CHECK(ffb::run_app(input(t2), io2) == 0);
    CHECK(io2.errs.size() == 1 && io2.errs[0] == "Could not reach ffbcoop.com -- starting the installed version.");
}

void test_dev_self_update() {
    std::printf("dev exe: a newer dev launcher that checks out is fetched from the dev URL and restarts\n");
    {
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        FakeIo io;
        serve_dev(io);
        io.self_.download_ok = true;
        io.self_.served      = "new dev exe";
        io.net_.pages[kDevGamesUrl] = {200, dev_games_json("1.0.2", ffb::sha256_hex("new dev exe"), 11)};
        CHECK(ffb::run_app(dev_input(t), io) == 0);
        CHECK(io.self_.restarts == 1);
        CHECK(io.self_.urls.size() == 1 && io.self_.urls[0] == kDevSelfUrl);
        CHECK(io.starts.empty());
    }
    std::printf("dev exe: the same dev version is not downloaded\n");
    {
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        FakeIo io;
        serve_dev(io);
        io.self_.download_ok = true;
        io.net_.pages[kDevGamesUrl] = {200, dev_games_json("1.0.1")};
        CHECK(ffb::run_app(dev_input(t), io) == 0);
        CHECK(io.self_.downloads == 0);
        CHECK(io.starts.size() == 1);
    }
    std::printf("dev exe: a lower dev version is an old file served again (#23): refused, the installed dev version starts\n");
    {
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        install_dev(t);
        FakeIo io;
        serve_dev(io);
        io.self_.download_ok = true;
        io.net_.pages[kDevGamesUrl] = {200, dev_games_json("1.0.0")};
        CHECK(ffb::run_app(dev_input(t), io) == 0);
        CHECK(io.self_.downloads == 0);
        CHECK(io.errs.size() == 1 &&
              io.errs[0] == "ffbcoop.com sent an older games.json (launcher 1.0.0, this is 1.0.1) -- starting the "
                            "installed version.");
        CHECK(io.starts.size() == 1);
    }
    std::printf("dev exe: a dev games.json without a valid signature is refused, no self-update\n");
    for (const BadSig& b : bad_sigs("games.json", kDevGamesUrl + ".sig",
                                    dev_games_json("1.0.2", ffb::sha256_hex("new dev exe"), 11), dev_games_json())) {
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        install_dev(t);
        FakeIo io;
        serve_dev(io);
        io.self_.download_ok = true;
        io.self_.served      = "new dev exe";
        io.net_.pages[kDevGamesUrl]          = {200, dev_games_json("1.0.2", ffb::sha256_hex("new dev exe"), 11)};
        io.net_.pages[kDevGamesUrl + ".sig"] = {b.status, b.body};
        CHECK(ffb::run_app(dev_input(t), io) == 0);
        CHECK(io.errs.size() == 1 && io.errs[0] == kUnsignedPre + b.reason + kInstalledPost);
        CHECK(io.self_.downloads == 0);
        CHECK(io.starts.size() == 1);
    }
}

void test_dev_none_found() {
    std::printf("dev exe, no game: the screen names FFB Co-op - dev.exe\n");
    TempFolder t;
    FakeIo io;
    serve_dev(io);
    CHECK(ffb::run_app(dev_input(t), io) == 1);
    CHECK(io.errs.size() == 4);
    if (io.errs.size() == 4)
        CHECK(io.errs[2] == "Put FFB Co-op - dev.exe next to the game's exe and start it again.");
    CHECK(!fs::exists(t.dev()) && !fs::exists(t.pkg()));
}

// --- Report a bug (#51) ----------------------------------------------------------

const std::string kUploadUrl = "https://logs.example.test/launcher/v1/upload";
const std::string kTraceNew  = "mewcoop_trace_20261201-120000.log";
const std::string kTraceOld  = "mewcoop_trace_20261129-120000.log";
const std::string kBoot      = "mewcoop_boot.log";
const std::string kCode      = "MEW-7KQ2-H9TB";
const std::string kPress     = "Press any key to exit.";
const std::string kListHelp  = "Type a number to tick or untick it, Enter to go on, Q to quit.";

// games.json as an earlier start kept it, Mewgenics with a logs block (docs/SPEC.md
// "The logs block"): its traces and boot log in {package}\logs, crash logs under
// {appdata}. `logs` false: the same file with no block.
std::string report_games_json(bool logs = true) {
    std::string g = game_json("mewgenics", "Mewgenics.exe");
    if (logs) {
        g.pop_back();   // the closing brace
        g += ",\"logs\":{\"kind\":\"launcher-v1\",\"upload\":\"" + kUploadUrl + "\",\"files\":["
             "{\"in\":\"{package}\\\\logs\",\"match\":\"mewcoop_trace_*.log\",\"what\":\"trace\"},"
             "{\"in\":\"{package}\\\\logs\",\"match\":\"mewcoop_boot.log\",\"what\":\"boot\",\"tail_kb\":256},"
             "{\"in\":\"{appdata}\\\\Glaiel Games\\\\Mewgenics\\\\logs\",\"match\":\"crash_*.txt\",\"what\":\"crash\"}]}}";
    }
    return "{\"schema\":1,\"signed_as\":\"games.json\",\"launcher\":{\"version\":\"0.1.0\",\"url\":\"" + kSelfUrl +
           "\",\"sha256\":\"" + kSha0 + "\",\"size\":1},\"games\":[" + g + "]}";
}

// A log of `bytes` bytes at `p`, last written `age` before io's "now".
void log_file(const FakeIo& io, const fs::path& p, std::chrono::minutes age, const std::string& text) {
    write(p, text);
    fs::last_write_time(p, io.now_ - age);
}

// A game folder after a good start, with three logs: the newest trace (5 min,
// 3000 bytes, the PC's user name in it), the boot log (10 min, 300 bytes) and
// an older trace (2 days, 2 MiB). The finder ticks the first two.
void report_setup(const TempFolder& t, FakeIo& io, bool logs = true) {
    write(t.path / "Mewgenics.exe", "game");
    write(t.pkg() / "games.json", report_games_json(logs));
    const std::string head = "trace of C:\\Users\\Kalle\\Games, user Kalle\n";
    log_file(io, t.pkg() / "logs" / kTraceNew, std::chrono::minutes(5), head + std::string(3000 - head.size(), 't'));
    log_file(io, t.pkg() / "logs" / kBoot, std::chrono::minutes(10), std::string(300, 'b'));
    log_file(io, t.pkg() / "logs" / kTraceOld, std::chrono::minutes(2 * 24 * 60), std::string(2 * 1024 * 1024, 'o'));
    io.known.appdata = t.path / "appdata";   // no crash logs there
    io.who.profile = "C:\\Users\\Kalle";
    io.who.user = "Kalle";
}

std::string header(const ffb::Headers& h, const std::string& name) {
    for (const auto& kv : h)
        if (kv.first == name) return kv.second;
    return "<none>";
}

// %XX back to the byte, by RFC 3986; anything else as it is.
std::string url_decode(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        if (s[i] == '%' && i + 2 < s.size()) {
            out += static_cast<char>(std::stoi(s.substr(i + 1, 2), nullptr, 16));
            i += 2;
        } else {
            out += s[i];
        }
    }
    return out;
}

bool contains(const std::string& s, const std::string& part) { return s.find(part) != std::string::npos; }

std::size_t count(const std::vector<std::string>& lines, const std::string& l) {
    std::size_t n = 0;
    for (const auto& x : lines) if (x == l) ++n;
    return n;
}

void test_report_switch() {
    std::printf("--report alone: the report screen; no games.json fetched, no self-update, no sweep, no game started\n");
    TempFolder t;
    install(t);
    FakeIo io;
    report_setup(t, io);
    serve_all(io);
    io.lines = {"q"};
    CHECK(ffb::run_app(input(t, "--report"), io) == 0);
    CHECK(io.outs.size() >= 2 && io.outs[0].rfind("FFB Co-op ", 0) == 0 && io.outs[1] == "Report a bug -- mewgenics");
    CHECK(io.net_.asked.empty());
    CHECK(io.self_.downloads == 0 && io.self_.restarts == 0);
    CHECK(io.self_.removed.empty());   // the sweep did not run either
    CHECK(io.starts.empty());
    CHECK(!fs::exists(t.pkg() / ffb::kReportCmd));   // nothing written: no package update ran

    FakeIo io2;
    report_setup(t, io2);
    io2.lines = {"q"};
    CHECK(ffb::run_app(input(t, "--report \t "), io2) == 0);   // trailing blanks as typed
    CHECK(has(io2.outs, "Report a bug -- mewgenics"));
    CHECK(io2.starts.empty());

    std::printf("--report with more arguments: not the switch, passed on like any other (the start runs)\n");
    for (const std::string tail : {"--report -x", "-x --report", "--reports"}) {
        FakeIo io3;
        serve_all(io3);
        CHECK(ffb::run_app(input(t, tail), io3) == 0);
        CHECK(!has(io3.outs, "Report a bug -- mewgenics"));
        CHECK(io3.starts.size() == 1 &&
              io3.starts[0].cmdline == q(t.pkg() / kLoader) + " " + q(t.path / "Mewgenics.exe") + " " + tail);
    }
}

void test_report_cmd_kept() {
    std::printf("Report a bug.cmd: written in the package folder by a good package update, runs <exe> --report\n");
    // By hand from cmd's rules: %~dp0 is the .cmd's own folder with a trailing
    // backslash, so ..\\ is the game folder; %% is one % in a batch file.
    const std::string want = "@echo off\r\nrem Kept by FFB Co-op: opens the Report a bug screen.\r\n"
                             "chcp 65001 >nul <nul\r\n\"%~dp0..\\FFB Co-op.exe\" --report\r\n";
    CHECK(ffb::report_cmd_text("FFB Co-op.exe") == want);
    CHECK(contains(ffb::report_cmd_text("FFB 100% Co-op (1).exe"), "\"%~dp0..\\FFB 100%% Co-op (1).exe\" --report\r\n"));

    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    {
        // A failed update first: nothing kept. Then a good one keeps it.
        FakeIo io;
        serve_all(io);
        io.net_.pages[kBase + kDll] = {200, "tampered"};
        CHECK(ffb::run_app(input(t), io) == 1);
        CHECK(!fs::exists(t.pkg() / ffb::kReportCmd));
    }
    {
        FakeIo io;
        serve_all(io);
        CHECK(ffb::run_app(input(t), io) == 0);
        CHECK(read(t.pkg() / ffb::kReportCmd) == want);
    }
    {
        // Renamed by the browser: the .cmd starts the exe as it is named now;
        // a stale one is written over.
        FakeIo io;
        serve_all(io);
        ffb::AppInput in = input(t);
        in.exe_file = "FFB Co-op (1).exe";
        CHECK(ffb::run_app(in, io) == 0);
        CHECK(read(t.pkg() / ffb::kReportCmd) == ffb::report_cmd_text("FFB Co-op (1).exe"));
        CHECK(contains(read(t.pkg() / ffb::kReportCmd), "\"%~dp0..\\FFB Co-op (1).exe\" --report"));
    }
    {
        // Every good start keeps it: deleted, it is back after the next one.
        fs::remove(t.pkg() / ffb::kReportCmd);
        FakeIo io;
        serve_all(io);
        CHECK(ffb::run_app(input(t), io) == 0);
        CHECK(read(t.pkg() / ffb::kReportCmd) == want);
    }
}

void test_report_cmd_dev() {
    std::printf("the dev exe keeps its Report a bug.cmd in FFB Co-op dev\\, naming FFB Co-op - dev.exe\n");
    TempFolder t;
    write(t.path / "Mewgenics.exe", "game");
    FakeIo io;
    serve_dev(io);
    CHECK(ffb::run_app(dev_input(t), io) == 0);
    CHECK(read(t.dev() / ffb::kReportCmd) == ffb::report_cmd_text("FFB Co-op - dev.exe"));
    CHECK(contains(read(t.dev() / ffb::kReportCmd), "\"%~dp0..\\FFB Co-op - dev.exe\" --report"));
    CHECK(!fs::exists(t.pkg()));
}

void test_report_send() {
    std::printf("report: the list with its default ticks, Enter, a note, one upload, the code shown and on the clipboard\n");
    TempFolder t;
    FakeIo io;
    report_setup(t, io);
    io.lines = {"", "desync after the second fight"};
    CHECK(ffb::run_app(input(t, "--report"), io) == 0);
    // The list, worked out by hand from the files report_setup wrote: newest
    // first; the newest trace and the boot log ticked; 3000 bytes is 3 KB,
    // 2 MiB is 2.0 MB.
    CHECK(has(io.outs, "  [x]  1  " + kTraceNew + "  (mod trace, 3 KB, 5 min ago)"));
    CHECK(has(io.outs, "  [x]  2  " + kBoot + "  (mod boot log, 300 B, 10 min ago)"));
    CHECK(has(io.outs, "  [ ]  3  " + kTraceOld + "  (mod trace, 2.0 MB, 2 days ago)"));
    CHECK(has(io.outs, kListHelp));
    CHECK(has(io.outs, "What happened? (optional, your Discord name too if you like):"));
    CHECK(io.prompts.size() == 1 && io.prompts[0] == "> ");
    CHECK(io.net_.posts.size() == 1);
    if (io.net_.posts.size() == 1) {
        const auto& p = io.net_.posts[0];
        CHECK(p.url == kUploadUrl);
        CHECK(header(p.headers, "X-Game") == "mewgenics");
        const std::string files = header(p.headers, "X-Files");
        CHECK(files.rfind(kTraceNew + ".gz:", 0) == 0 && contains(files, "," + kBoot + ".gz:"));
        CHECK(!contains(files, kTraceOld));
        CHECK(url_decode(header(p.headers, "X-Note")) == "desync after the second fight");
        // The trace went through the scrub with this PC's names: in the file
        // on disk, gone from what was sent.
        std::string sent;
        std::size_t used = 0;
        CHECK(ffb_test::gunzip(p.body, &sent, &used));
        CHECK(contains(read(t.pkg() / "logs" / kTraceNew), "Kalle"));
        CHECK(sent.rfind("trace of <home>\\Games, user <user>\n", 0) == 0);
        CHECK(!contains(sent, "Kalle"));
    }
    CHECK(has(io.outs, "Sent. Your code is " + kCode + " -- put it in your bug report."));
    CHECK(io.clipboard.size() == 1 && io.clipboard[0] == kCode);
    CHECK(has(io.outs, "Your code " + kCode + " is on the clipboard too: paste it into your bug report on our Discord."));
    CHECK(io.keys == 1 && !io.errs.empty() && io.errs.back() == kPress);
    CHECK(io.starts.empty());

    std::printf("report: the clipboard refused -- the code is still printed, and the line says to copy it\n");
    FakeIo io2;
    report_setup(t, io2);
    io2.clipboard_ok = false;
    io2.lines = {"", ""};
    CHECK(ffb::run_app(input(t, "--report"), io2) == 0);
    CHECK(has(io2.outs, "Sent. Your code is " + kCode + " -- put it in your bug report."));
    CHECK(has(io2.errs, "Could not put the code on the clipboard -- copy " + kCode + " from here."));
    CHECK(io2.net_.posts.size() == 1 && header(io2.net_.posts[0].headers, "X-Note") == "<none>");   // no note
}

void test_report_toggle() {
    std::printf("report: typing a number ticks or unticks it; the upload carries exactly the ticked files\n");
    TempFolder t;
    FakeIo io;
    report_setup(t, io);
    io.lines = {"3", "1", "1", "1", " 2 ", "", ""};   // tick 3; untick, tick, untick 1; untick 2: only 3 left
    CHECK(ffb::run_app(input(t, "--report"), io) == 0);
    CHECK(count(io.outs, kListHelp) == 6);   // the list again after every number
    CHECK(has(io.outs, "  [x]  3  " + kTraceOld + "  (mod trace, 2.0 MB, 2 days ago)"));
    CHECK(has(io.outs, "  [ ]  1  " + kTraceNew + "  (mod trace, 3 KB, 5 min ago)"));
    CHECK(io.net_.posts.size() == 1);
    if (io.net_.posts.size() == 1) {
        const std::string files = header(io.net_.posts[0].headers, "X-Files");
        CHECK(files.rfind(kTraceOld + ".gz:", 0) == 0);
        CHECK(!contains(files, kTraceNew) && !contains(files, kBoot) && !contains(files, ","));
    }

    std::printf("report: anything else typed is one line and the list again; nothing changes\n");
    FakeIo io2;
    report_setup(t, io2);
    io2.lines = {"4", "0", "x", "q"};
    CHECK(ffb::run_app(input(t, "--report"), io2) == 0);
    CHECK(count(io2.errs, "Type a number from 1 to 3, Enter to go on, or Q to quit.") == 3);
    CHECK(io2.net_.posts.empty());
}

void test_report_untick_all() {
    std::printf("report: every file unticked -- Enter sends nothing and says so; Q then quits\n");
    TempFolder t;
    FakeIo io;
    report_setup(t, io);
    io.lines = {"1", "2", "", "Q"};
    CHECK(ffb::run_app(input(t, "--report"), io) == 0);
    CHECK(has(io.errs, "Nothing is ticked -- tick a number, or Q to quit."));
    CHECK(io.net_.posts.empty());
    CHECK(io.clipboard.empty());
    CHECK(has(io.outs, "Nothing was sent."));
    // The same screen, one file ticked back, does send: the probe above could see a POST.
    FakeIo io2;
    report_setup(t, io2);
    io2.lines = {"1", "2", "", "2", "", ""};
    CHECK(ffb::run_app(input(t, "--report"), io2) == 0);
    CHECK(io2.net_.posts.size() == 1);
}

void test_report_quit() {
    std::printf("report: Q quits at once -- nothing sent, no key wait, exit 0; the end of input is the same with exit 1\n");
    TempFolder t;
    FakeIo io;
    report_setup(t, io);
    io.lines = {"q"};
    CHECK(ffb::run_app(input(t, "--report"), io) == 0);
    CHECK(io.net_.posts.empty());
    CHECK(io.keys == 0);
    CHECK(io.outs.back() == "Nothing was sent.");
    CHECK(io.reads == 1);   // the note was never asked for

    FakeIo io2;
    report_setup(t, io2);   // nothing typed at all: input ended
    CHECK(ffb::run_app(input(t, "--report"), io2) == 1);
    CHECK(io2.net_.posts.empty() && io2.keys == 0 && io2.outs.back() == "Nothing was sent.");

    FakeIo io3;
    report_setup(t, io3);
    io3.lines = {""};   // ended at the note: nothing is sent unasked
    CHECK(ffb::run_app(input(t, "--report"), io3) == 1);
    CHECK(io3.net_.posts.empty());

    FakeIo io4;   // the positive branch: the same screen with a note line does send
    report_setup(t, io4);
    io4.lines = {"", "x"};
    CHECK(ffb::run_app(input(t, "--report"), io4) == 0);
    CHECK(io4.net_.posts.size() == 1);
}

void test_report_note_cut() {
    std::printf("report: a note over 500 characters is cut to its first 500, whole characters; 500 is not cut\n");
    TempFolder t;
    std::string a600;
    for (int i = 0; i < 600; ++i) a600 += "\xC3\xA5";   // "å", two bytes each
    const std::string a500 = a600.substr(0, 1000);
    const std::string cut_line = "Your note was cut to its first 500 characters.";
    FakeIo io;
    report_setup(t, io);
    io.lines = {"", a600};
    CHECK(ffb::run_app(input(t, "--report"), io) == 0);
    CHECK(has(io.outs, cut_line));
    CHECK(io.net_.posts.size() == 1 && url_decode(header(io.net_.posts[0].headers, "X-Note")) == a500);

    FakeIo io2;
    report_setup(t, io2);
    io2.lines = {"", a500};
    CHECK(ffb::run_app(input(t, "--report"), io2) == 0);
    CHECK(!has(io2.outs, cut_line));
    CHECK(io2.net_.posts.size() == 1 && url_decode(header(io2.net_.posts[0].headers, "X-Note")) == a500);

    // 501 characters, the last a space: folded first, so nothing is cut.
    FakeIo io3;
    report_setup(t, io3);
    io3.lines = {"", "  " + a500 + " \r"};
    CHECK(ffb::run_app(input(t, "--report"), io3) == 0);
    CHECK(!has(io3.outs, cut_line));
    CHECK(io3.net_.posts.size() == 1 && url_decode(header(io3.net_.posts[0].headers, "X-Note")) == a500);
}

void test_report_refused() {
    std::printf("report: a refused upload is one line and a key wait, exit 1, sent once, nothing on the clipboard\n");
    TempFolder t;
    FakeIo io;
    report_setup(t, io);
    io.net_.post_status = 503;
    io.net_.post_answer = "busy";
    io.lines = {"", ""};
    CHECK(ffb::run_app(input(t, "--report"), io) == 1);
    CHECK(io.net_.posts.size() == 1);
    CHECK(io.errs.size() == 3);
    if (io.errs.size() == 3) {
        CHECK(io.errs[0] == "The log server is busy -- try again in a minute.");
        CHECK(io.errs[1] == "To try again, start Report a bug again.");
        CHECK(io.errs[2] == kPress);
    }
    CHECK(io.keys == 1);
    CHECK(io.clipboard.empty());
}

void test_report_cannot() {
    std::printf("report: no games.json kept yet -- one screen, a key wait, exit 1, nothing read or sent\n");
    {
        TempFolder t;
        write(t.path / "Mewgenics.exe", "game");
        FakeIo io;
        io.lines = {""};
        CHECK(ffb::run_app(input(t, "--report"), io) == 1);
        CHECK(io.errs.size() == 3);
        if (io.errs.size() == 3) {
            CHECK(io.errs[0] == "Report a bug needs FFB Co-op set up in " + t.str() + " first.");
            CHECK(io.errs[1] == "Start FFB Co-op.exe once with the internet on, then try again.");
        }
        CHECK(io.reads == 0 && io.net_.posts.empty() && io.net_.asked.empty() && io.keys == 1);
    }
    std::printf("report: the game has no logs block -- it cannot send reports from here yet\n");
    {
        TempFolder t;
        FakeIo io;
        report_setup(t, io, false);
        CHECK(ffb::run_app(input(t, "--report"), io) == 1);
        CHECK(!io.errs.empty() && io.errs[0] == "mewgenics's co-op mod cannot send bug reports from here yet.");
        CHECK(io.reads == 0 && io.net_.posts.empty() && io.keys == 1);
    }
    std::printf("report: no logs from the last 7 days -- one screen, exit 1\n");
    {
        TempFolder t;
        FakeIo io;
        report_setup(t, io);
        fs::remove_all(t.pkg() / "logs");
        CHECK(ffb::run_app(input(t, "--report"), io) == 1);
        CHECK(io.errs.size() == 3 && io.errs[0] == "No mewgenics logs from the last 7 days were found.");
        CHECK(io.reads == 0 && io.net_.posts.empty() && io.keys == 1);
    }
    std::printf("report: the game exe gone from the folder -- the none screen\n");
    {
        TempFolder t;
        FakeIo io;
        report_setup(t, io);
        fs::remove(t.path / "Mewgenics.exe");
        CHECK(ffb::run_app(input(t, "--report"), io) == 1);
        CHECK(!io.errs.empty() && io.errs[0] == "Could not find a FFB modded game in " + t.str());
        CHECK(io.net_.posts.empty());
    }
}

void test_report_unreadable() {
    std::printf("report: a ticked file that will not pack says so and goes back to the list; untick it and it sends\n");
    TempFolder t;
    FakeIo io;
    report_setup(t, io);
    // The older trace made one byte over 64 MiB, the most the packer reads of
    // one file (docs/SPEC.md "What a report sends"), then ticked by hand.
    const fs::path big = t.pkg() / "logs" / kTraceOld;
    {
        std::ofstream f(big, std::ios::binary | std::ios::trunc);
        f.seekp(64ll * 1024 * 1024);
        f.put('x');
    }
    fs::last_write_time(big, io.now_ - std::chrono::minutes(2 * 24 * 60));
    io.lines = {"3", "", "3", "", ""};
    CHECK(ffb::run_app(input(t, "--report"), io) == 0);
    CHECK(has(io.errs, kTraceOld + " is too big to send (over 64 MiB) -- untick it."));
    CHECK(io.net_.posts.size() == 1);
    if (io.net_.posts.size() == 1) CHECK(!contains(header(io.net_.posts[0].headers, "X-Files"), kTraceOld));
}

}  // namespace

int main() {
    std::srand((unsigned)std::time(nullptr));
    test_happy_path();
    test_already_current();
    test_none_found();
    test_two_found();
    test_offline_installed();
    test_offline_not_installed();
    test_offline_file_missing();
    test_offline_empty_folder();
    test_offline_two_found();
    test_sweep();
    test_invalid_games_json();
    test_manifest_unreachable_installed();
    test_invalid_manifest();
    test_download_failed_not_installed();
    test_download_failed_installed();
    test_self_update_failed();
    test_self_update_restart();
    test_start_fails();
    test_start_blocked_by_scanner();
    test_steam_appid_reaches_start();
    test_version_switch();
    test_games_json_unsigned();
    test_games_json_default_keys();
    test_manifest_unsigned();
    test_manifest_wrong_address();
    test_games_json_wrong_address();
    test_games_json_replay();
    test_wrong_key();
    test_dev_beside_public();
    test_public_never_dev();
    test_dev_offline();
    test_dev_login_refused();
    test_dev_self_update();
    test_dev_none_found();
    test_report_switch();
    test_report_cmd_kept();
    test_report_cmd_dev();
    test_report_send();
    test_report_toggle();
    test_report_untick_all();
    test_report_quit();
    test_report_note_cut();
    test_report_refused();
    test_report_cannot();
    test_report_unreadable();
    std::printf("every key wait came after \"Press any key to exit.\"\n");
    CHECK(g_bad_waits == 0);
    return ffb_test_result();
}
