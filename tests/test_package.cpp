// test_package.cpp -- the package update (#4, docs/SPEC.md "Package download")
// against a fake server in memory and a real temporary folder. No network.
//
// Fixture hashes come from ffb::sha256_hex, which test_sha256 checks against the
// FIPS vectors; the file contents themselves are made up here. The manifest's
// .sig is made with RFC 8032's test key (ffb_sign_test.h), the one key these
// runs trust (#21).
#include "ffb_test.h"
#include "ffb_sign_test.h"
#include "net.h"
#include "package.h"

#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace {

const std::string kManifestUrl = "https://example.test/update/manifest.json";
const std::string kBase        = "https://example.test/update/";

const std::string kSigUrl      = kManifestUrl + ".sig";
// The game these manifests belong to (#23): each one says "mewgenics manifest".
const std::string kGame        = "mewgenics";

// Serves whatever the test put in `pages`; anything else is a 404 -- except the
// manifest's .sig, which unless a test sets its own page is the valid signature
// of whatever manifest is served at that moment, as a correct server sends.
// Records every URL asked for, so a test can see what was (not) downloaded.
struct FakeNet : ffb::Net {
    struct Page { int status; std::string body; };
    std::map<std::string, Page> pages;
    std::vector<std::string>    asked;

    int get(const std::string& url, const ffb::Sink& sink) override {
        asked.push_back(url);
        auto it = pages.find(url);
        if (it == pages.end() && url == kSigUrl) {
            const auto m = pages.find(kManifestUrl);
            if (m == pages.end() || m->second.status != 200) return 404;
            const std::string sig = ffb_test::sign(m->second.body);
            sink(sig.data(), sig.size());
            return 200;
        }
        if (it == pages.end()) return 404;
        if (it->second.status == 200) {
            // In two pieces, the way a real transfer arrives.
            const std::string& b = it->second.body;
            const std::size_t half = b.size() / 2;
            if (sink(b.data(), half)) sink(b.data() + half, b.size() - half);
        }
        return it->second.status;
    }
    bool was_asked(const std::string& url) const {
        for (const auto& a : asked) if (a == url) return true;
        return false;
    }
    std::size_t files_asked() const {   // everything but the manifest and its .sig
        std::size_t n = 0;
        for (const auto& a : asked) if (a != kManifestUrl && a != kSigUrl) ++n;
        return n;
    }
};

struct F { std::string name, content; bool required; };

std::string file_json(const std::string& name, std::uint64_t size, const std::string& sha, bool required) {
    return "{\"name\":\"" + name + "\",\"size\":" + std::to_string(size) + ",\"sha256\":\"" + sha +
           "\",\"required\":" + (required ? "true" : "false") + "}";
}

std::string manifest_for(const std::vector<F>& files) {
    std::string s = "{\"signed_as\":\"mewgenics manifest\",\"version\":\"76.0.0\",\"wire\":34,\"files\":[";
    for (std::size_t i = 0; i < files.size(); ++i) {
        if (i) s += ",";
        s += file_json(files[i].name, files[i].content.size(), ffb::sha256_hex(files[i].content), files[i].required);
    }
    return s + "]}";
}

// A server that serves `files` correctly.
FakeNet serving(const std::vector<F>& files) {
    FakeNet net;
    net.pages[kManifestUrl] = {200, manifest_for(files)};
    for (const auto& f : files) net.pages[kBase + f.name] = {200, f.content};
    return net;
}

std::string read_file(const fs::path& p) {
    std::ifstream in(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

void write_file(const fs::path& p, const std::string& s) {
    std::ofstream out(p, std::ios::binary | std::ios::trunc);
    out << s;
}

bool no_staged_files(const fs::path& dir) {
    for (const auto& e : fs::directory_iterator(dir))
        if (e.path().extension() == ".new") return false;
    return true;
}

// A fresh, empty temporary folder per case: <tmp>/ffb_test_package_<pid-ish>/<name>/FFB Co-op
struct Sandbox {
    fs::path root, pkg;
    explicit Sandbox(const std::string& name) {
        root = fs::temp_directory_path() / ("ffb_test_package_" + std::to_string(std::rand())) / name;
        fs::remove_all(root);
        fs::create_directories(root);
        pkg = root / "FFB Co-op";
    }
    ~Sandbox() { std::error_code ec; fs::remove_all(root.parent_path(), ec); }
    std::string dir() const { return pkg.u8string(); }
};

// update_package with the test's own rename (#80). The second overload is taken
// only against the code from before #80, which has no such parameter: this file
// then still compiles, and the checks that need the rename fail.
template <class Rename>
auto update_with(const Rename& rename, const std::string& dir, FakeNet& net, int)
    -> decltype(ffb::update_package(dir, kManifestUrl, kGame, "", net, nullptr, ffb_test::test_keys(), rename)) {
    return ffb::update_package(dir, kManifestUrl, kGame, "", net, nullptr, ffb_test::test_keys(), rename);
}
template <class Rename>
ffb::PackageResult update_with(const Rename&, const std::string& dir, FakeNet& net, long) {
    return ffb::update_package(dir, kManifestUrl, kGame, "", net, nullptr, ffb_test::test_keys());
}

const F kLoader{"mewcoop_loader.exe", "loader v76 bytes", true};
const F kDll{"mewcoop.dll", std::string(3000, 'd') + "dll v76", true};
const F kSwf{"mewcoop_ui.swf", std::string(5000, 's') + "swf v76", false};

bool parses(const std::string& text, std::string* why = nullptr) {
    ffb::Manifest m;
    std::string w;
    const bool ok = ffb::parse_manifest(text, &m, &w);
    if (why) *why = w;
    return ok;
}

const std::string kSha = std::string(64, 'a');

// Every file under `dir`, path -> bytes: two snapshots equal means nothing in
// the folder changed, was added or went away.
std::map<std::string, std::string> snapshot(const fs::path& dir) {
    std::map<std::string, std::string> m;
    std::error_code ec;
    if (!fs::exists(dir, ec)) return m;
    for (const auto& e : fs::recursive_directory_iterator(dir))
        m[e.path().u8string()] = e.is_regular_file() ? read_file(e.path()) : std::string("<dir>");
    return m;
}

// #64: answers by full URL, on any host, for the package update through MirrorNet.
// A status 0 with a body sends that much and then fails, as a transfer that
// stalls halfway does; a status 0 without one stalls before the first byte.
struct HostNet : ffb::Net {
    std::map<std::string, std::pair<int, std::string>> pages;
    std::vector<std::string> asked;
    int get(const std::string& url, const ffb::Sink& sink) override {
        asked.push_back(url);
        const auto it = pages.find(url);
        if (it == pages.end()) return 404;
        const std::string& b = it->second.second;
        if (!b.empty() && (it->second.first == 200 || it->second.first == 0)) {
            const std::size_t half = b.size() / 2;
            if (sink(b.data(), half)) sink(b.data() + half, b.size() - half);
        }
        return it->second.first;
    }
    bool was_asked(const std::string& url) const {
        for (const auto& a : asked) if (a == url) return true;
        return false;
    }
};

}  // namespace

int main() {
    std::srand((unsigned)std::time(nullptr));

    std::puts("manifest: a valid one parses, required defaults to true, unknown keys ignored");
    {
        ffb::Manifest m;
        std::string why;
        const std::string text = "{\"version\":\"76.0.0\",\"wire\":34,\"extra\":1,\"files\":["
                                 "{\"name\":\"a.dll\",\"size\":5,\"sha256\":\"" + kSha + "\",\"x\":0},"
                                 "{\"name\":\"b.swf\",\"size\":7,\"sha256\":\"" + kSha + "\",\"required\":false}]}";
        CHECK(ffb::parse_manifest(text, &m, &why));
        CHECK(m.version == "76.0.0");
        CHECK(m.files.size() == 2);
        CHECK(m.files.size() == 2 && m.files[0].required && !m.files[1].required);
        CHECK(m.files.size() == 2 && m.files[0].size == 5);
        CHECK(m.signed_as.empty());   // optional when parsing: a kept manifest from before #23 reads
        CHECK(parses("{\"version\":\"76\",\"files\":[" + file_json("a.dll", 1, kSha, true) + "]}"));
    }

    std::puts("manifest: \"signed_as\" is read, and must be a string (#23)");
    {
        ffb::Manifest m;
        std::string why;
        const std::string files = "\"files\":[" + file_json("a.dll", 5, kSha, true) + "]}";
        CHECK(ffb::parse_manifest("{\"signed_as\":\"tab manifest\",\"version\":\"1\"," + files, &m, &why));
        CHECK(m.signed_as == "tab manifest");
        CHECK(!ffb::parse_manifest("{\"signed_as\":7,\"version\":\"1\"," + files, &m, &why));
        CHECK(why == "\"signed_as\" is not a string");
    }

    std::puts("manifest: every rule rejects the whole file");
    {
        const std::string ok_file = file_json("a.dll", 1, kSha, true);
        CHECK(!parses("not json"));
        CHECK(!parses("[1,2]"));
        CHECK(!parses("{\"files\":[" + ok_file + "]}"));                        // no version
        CHECK(!parses("{\"version\":76,\"files\":[" + ok_file + "]}"));          // version not a string
        CHECK(!parses("{\"version\":\"1.2\",\"files\":[" + ok_file + "]}"));     // neither N nor X.Y.Z
        CHECK(!parses("{\"version\":\"1.2.x\",\"files\":[" + ok_file + "]}"));
        CHECK(!parses("{\"version\":\"1\"}"));                                   // no files
        CHECK(!parses("{\"version\":\"1\",\"files\":[]}"));                      // empty files
        CHECK(!parses("{\"version\":\"1\",\"files\":[5]}"));
        CHECK(!parses("{\"version\":\"1\",\"files\":[{\"size\":1,\"sha256\":\"" + kSha + "\"}]}"));  // no name
        CHECK(!parses("{\"version\":\"1\",\"files\":[" + ok_file + "," + file_json("A.DLL", 1, kSha, true) + "]}"));
        CHECK(!parses("{\"version\":\"1\",\"files\":[{\"name\":\"a.dll\",\"sha256\":\"" + kSha + "\"}]}"));  // no size
        CHECK(!parses("{\"version\":\"1\",\"files\":[" + file_json("a.dll", 0, kSha, true) + "]}"));
        CHECK(!parses("{\"version\":\"1\",\"files\":[{\"name\":\"a.dll\",\"size\":-3,\"sha256\":\"" + kSha + "\"}]}"));
        CHECK(!parses("{\"version\":\"1\",\"files\":[{\"name\":\"a.dll\",\"size\":1.5,\"sha256\":\"" + kSha + "\"}]}"));
        CHECK(!parses("{\"version\":\"1\",\"files\":[{\"name\":\"a.dll\",\"size\":\"1\",\"sha256\":\"" + kSha + "\"}]}"));
        CHECK(!parses("{\"version\":\"1\",\"files\":[{\"name\":\"a.dll\",\"size\":1}]}"));  // no sha256
        CHECK(!parses("{\"version\":\"1\",\"files\":[" + file_json("a.dll", 1, kSha.substr(1), true) + "]}"));
        CHECK(!parses("{\"version\":\"1\",\"files\":[" + file_json("a.dll", 1, "z" + kSha.substr(1), true) + "]}"));
        CHECK(!parses("{\"version\":\"1\",\"files\":[{\"name\":\"a.dll\",\"size\":1,\"sha256\":\"" + kSha +
                      "\",\"required\":\"yes\"}]}"));
    }

    std::puts("manifest: a network file name with a path in it is refused");
    {
        for (const char* bad : {"../evil.dll", "..\\\\evil.dll", "sub/evil.dll", "sub\\\\evil.dll",
                                "C:evil.dll", "C:/evil.dll", "..", ".", "a..b.dll", "CON", "nul.txt"}) {
            std::string why;
            const bool ok = parses("{\"version\":\"1\",\"files\":[" + file_json(bad, 1, kSha, true) + "]}", &why);
            CHECK(!ok);
            CHECK(why.find("rejected file name") != std::string::npos);
        }
    }

    std::puts("sibling_url: the manifest's last path segment becomes the file name");
    {
        CHECK(ffb::sibling_url("https://mewgenics.coopmods.com/update/manifest.json", "mewcoop.dll") ==
              "https://mewgenics.coopmods.com/update/mewcoop.dll");
        CHECK(ffb::sibling_url("https://h/update/manifest.json?x=1#y", "a.dll") == "https://h/update/a.dll");
        CHECK(ffb::sibling_url("https://h", "a.dll") == "https://h/a.dll");
        CHECK(ffb::sibling_url("https://h/m.json", "My File#1.dll") == "https://h/My%20File%231.dll");
    }

    std::puts("fresh install: required and optional files are all fetched (\"Always fetch\")");
    {
        Sandbox sb("fresh");
        FakeNet net = serving({kLoader, kDll, kSwf});
        const ffb::PackageResult r = ffb::update_package(sb.dir(), kManifestUrl, kGame, "mewcoop_loader.exe", net, nullptr, ffb_test::test_keys());
        CHECK(r.outcome == ffb::PackageOutcome::Current);
        CHECK(r.version == "76.0.0");
        CHECK(r.updated.size() == 3);
        CHECK(r.warnings.empty());
        CHECK(read_file(sb.pkg / kLoader.name) == kLoader.content);
        CHECK(read_file(sb.pkg / kDll.name) == kDll.content);
        CHECK(read_file(sb.pkg / kSwf.name) == kSwf.content);
        CHECK(no_staged_files(sb.pkg));

        std::puts("already up to date: a second run downloads nothing");
        FakeNet again = serving({kLoader, kDll, kSwf});
        const ffb::PackageResult r2 = ffb::update_package(sb.dir(), kManifestUrl, kGame, "mewcoop_loader.exe", again, nullptr, ffb_test::test_keys());
        CHECK(r2.outcome == ffb::PackageOutcome::Current);
        CHECK(r2.updated.empty());
        CHECK(again.files_asked() == 0);
    }

    std::puts("update: only the changed file is downloaded; an upper-case sha256 still matches");
    {
        Sandbox sb("changed");
        fs::create_directories(sb.pkg);
        write_file(sb.pkg / kLoader.name, kLoader.content);
        write_file(sb.pkg / kSwf.name, kSwf.content);
        write_file(sb.pkg / kDll.name, "dll v75");
        FakeNet net = serving({kLoader, kDll, kSwf});
        std::string& text = net.pages[kManifestUrl].body;
        const std::string lower = ffb::sha256_hex(kLoader.content);
        std::string upper = lower;
        for (char& c : upper) if (c >= 'a' && c <= 'f') c = (char)(c - 'a' + 'A');
        text.replace(text.find(lower), lower.size(), upper);
        const ffb::PackageResult r = ffb::update_package(sb.dir(), kManifestUrl, kGame, "", net, nullptr, ffb_test::test_keys());
        CHECK(r.outcome == ffb::PackageOutcome::Current);
        CHECK(r.updated.size() == 1 && r.updated[0] == kDll.name);
        CHECK(net.files_asked() == 1);
        CHECK(net.was_asked(kBase + kDll.name));
        CHECK(read_file(sb.pkg / kDll.name) == kDll.content);
    }

    std::puts("bad sha256 on a required file: refused, and nothing is replaced");
    {
        Sandbox sb("badsha");
        fs::create_directories(sb.pkg);
        write_file(sb.pkg / kLoader.name, "loader v75");
        write_file(sb.pkg / kDll.name, "dll v75");
        FakeNet net = serving({kLoader, kDll});
        // Same size, different bytes: only the hash can tell.
        std::string forged = kDll.content;
        forged[0] = 'X';
        net.pages[kBase + kDll.name].body = forged;
        const ffb::PackageResult r = ffb::update_package(sb.dir(), kManifestUrl, kGame, "", net, nullptr, ffb_test::test_keys());
        CHECK(r.outcome == ffb::PackageOutcome::Failed);
        CHECK(r.reason.find(kDll.name) != std::string::npos);
        CHECK(r.reason.find("sha256") != std::string::npos);
        CHECK(r.updated.empty());
        CHECK(read_file(sb.pkg / kDll.name) == "dll v75");
        CHECK(read_file(sb.pkg / kLoader.name) == "loader v75");   // fetched fine, still not replaced
        CHECK(no_staged_files(sb.pkg));
    }

    std::puts("wrong size on a required file: refused, the old file stays");
    {
        for (const std::string& body : {kDll.content + "more", kDll.content.substr(1)}) {
            Sandbox sb("badsize");
            fs::create_directories(sb.pkg);
            write_file(sb.pkg / kDll.name, "dll v75");
            FakeNet net = serving({kDll});
            net.pages[kBase + kDll.name].body = body;
            const ffb::PackageResult r = ffb::update_package(sb.dir(), kManifestUrl, kGame, "", net, nullptr, ffb_test::test_keys());
            CHECK(r.outcome == ffb::PackageOutcome::Failed);
            CHECK(read_file(sb.pkg / kDll.name) == "dll v75");
            CHECK(no_staged_files(sb.pkg));
        }
    }

    std::puts("a path in a file name: the manifest is refused and nothing is written anywhere");
    {
        for (const char* bad : {"../evil.dll", "..\\\\evil.dll", "sub/evil.dll", "C:evil.dll"}) {
            Sandbox sb("path");
            FakeNet net;
            net.pages[kManifestUrl] = {200, "{\"version\":\"1\",\"files\":[" +
                                                file_json(kDll.name, kDll.content.size(), ffb::sha256_hex(kDll.content), true) + "," +
                                                file_json(bad, 4, ffb::sha256_hex("evil"), true) + "]}"};
            net.pages[kBase + kDll.name] = {200, kDll.content};
            const ffb::PackageResult r = ffb::update_package(sb.dir(), kManifestUrl, kGame, "", net, nullptr, ffb_test::test_keys());
            CHECK(r.outcome == ffb::PackageOutcome::Invalid);
            CHECK(net.files_asked() == 0);
            CHECK(!fs::exists(sb.pkg));             // not even the package folder
            CHECK(!fs::exists(sb.root / "evil.dll"));
        }
    }

    std::puts("optional file fails on a fresh install: a warning, the required files still install");
    {
        Sandbox sb("optmissing");
        FakeNet net = serving({kLoader, kDll, kSwf});
        net.pages.erase(kBase + kSwf.name);   // 404
        const ffb::PackageResult r = ffb::update_package(sb.dir(), kManifestUrl, kGame, "mewcoop_loader.exe", net, nullptr, ffb_test::test_keys());
        CHECK(r.outcome == ffb::PackageOutcome::Current);
        CHECK(r.warnings.size() == 1 && r.warnings[0].find(kSwf.name) != std::string::npos);
        CHECK(read_file(sb.pkg / kLoader.name) == kLoader.content);
        CHECK(read_file(sb.pkg / kDll.name) == kDll.content);
        CHECK(!fs::exists(sb.pkg / kSwf.name));
        CHECK(no_staged_files(sb.pkg));
    }

    std::puts("optional file with a bad sha256: a warning, the old optional file stays");
    {
        Sandbox sb("optbadsha");
        fs::create_directories(sb.pkg);
        write_file(sb.pkg / kSwf.name, "swf v75");
        FakeNet net = serving({kDll, kSwf});
        std::string forged = kSwf.content;
        forged[0] = 'X';
        net.pages[kBase + kSwf.name].body = forged;
        const ffb::PackageResult r = ffb::update_package(sb.dir(), kManifestUrl, kGame, "", net, nullptr, ffb_test::test_keys());
        CHECK(r.outcome == ffb::PackageOutcome::Current);
        CHECK(r.warnings.size() == 1);
        CHECK(read_file(sb.pkg / kSwf.name) == "swf v75");
        CHECK(read_file(sb.pkg / kDll.name) == kDll.content);
    }

    std::puts("required file missing on the server: the update fails, nothing is replaced");
    {
        Sandbox sb("reqmissing");
        FakeNet net = serving({kLoader, kDll, kSwf});
        net.pages.erase(kBase + kDll.name);
        const ffb::PackageResult r = ffb::update_package(sb.dir(), kManifestUrl, kGame, "", net, nullptr, ffb_test::test_keys());
        CHECK(r.outcome == ffb::PackageOutcome::Failed);
        CHECK(r.reason.find(kDll.name) != std::string::npos);
        CHECK(!fs::exists(sb.pkg / kLoader.name));
        CHECK(!fs::exists(sb.pkg / kSwf.name));
        CHECK(no_staged_files(sb.pkg));
    }

    std::puts("a required file that cannot be replaced: the old one stays and the reason names it");
    {
        Sandbox sb("noreplace");
        // A non-empty folder where the file goes: no rename can put a file over it,
        // on Windows or POSIX -- the stand-in for a file the game holds open.
        fs::create_directories(sb.pkg / kDll.name / "held");
        FakeNet net = serving({kLoader, kDll});
        const ffb::PackageResult r = ffb::update_package(sb.dir(), kManifestUrl, kGame, "", net, nullptr, ffb_test::test_keys());
        CHECK(r.outcome == ffb::PackageOutcome::Failed);
        CHECK(r.reason.find("could not replace " + kDll.name) != std::string::npos);
        CHECK(r.reason.find(") -- is the game running?") != std::string::npos);   // a real error, not 225
        CHECK(fs::is_directory(sb.pkg / kDll.name / "held"));
        CHECK(read_file(sb.pkg / kLoader.name) == kLoader.content);
        CHECK(no_staged_files(sb.pkg));
    }

    std::puts("a file that cannot be replaced (#80): error 225 names the virus scanner, any other asks about the game");
    for (int code : {225, 5, 32, 226}) {
        // kDll and kSwf are refused with `code`, kLoader is really renamed.
        const auto refuse = [code](const fs::path& from, const fs::path& to) {
            std::error_code ec;
            if (to.filename() != kLoader.name) return std::error_code(code, std::system_category());
            fs::rename(from, to, ec);
            return ec;
        };
        const std::string end = code == 225
            ? " -- a virus scanner on this PC blocked it"
            : " (" + std::system_category().message(code) + ") -- is the game running?";
        Sandbox sb("blocked");
        fs::create_directories(sb.pkg);
        write_file(sb.pkg / kDll.name, "dll v75");
        write_file(sb.pkg / kSwf.name, "swf v75");
        FakeNet net = serving({kLoader, kDll, kSwf});
        const ffb::PackageResult r = update_with(refuse, sb.dir(), net, 0);
        CHECK(r.outcome == ffb::PackageOutcome::Failed);
        CHECK(r.reason == "could not replace " + kDll.name + end);                                    // required
        CHECK(r.warnings.size() == 1 && r.warnings[0] == "could not replace " + kSwf.name + end);     // optional
        CHECK(read_file(sb.pkg / kLoader.name) == kLoader.content);
        CHECK(read_file(sb.pkg / kDll.name) == "dll v75" && read_file(sb.pkg / kSwf.name) == "swf v75");
        CHECK(no_staged_files(sb.pkg));
    }

    std::puts("the manifest: unreachable, an HTTP error, invalid, not https, launcher not required");
    {
        Sandbox sb("manifest");
        FakeNet none;   // every URL a 404; a 0 needs its own page
        none.pages[kManifestUrl] = {0, ""};
        CHECK(ffb::update_package(sb.dir(), kManifestUrl, kGame, "", none, nullptr, ffb_test::test_keys()).outcome == ffb::PackageOutcome::Unreachable);
        FakeNet missing;
        CHECK(ffb::update_package(sb.dir(), kManifestUrl, kGame, "", missing, nullptr, ffb_test::test_keys()).outcome == ffb::PackageOutcome::Unreachable);
        FakeNet garbage;
        garbage.pages[kManifestUrl] = {200, "<html>"};
        CHECK(ffb::update_package(sb.dir(), kManifestUrl, kGame, "", garbage, nullptr, ffb_test::test_keys()).outcome == ffb::PackageOutcome::Invalid);
        FakeNet plain_http = serving({kDll});
        CHECK(ffb::update_package(sb.dir(), "http://example.test/update/manifest.json", kGame, "", plain_http, nullptr, ffb_test::test_keys()).outcome ==
              ffb::PackageOutcome::Invalid);
        CHECK(plain_http.asked.empty());
        FakeNet no_launcher = serving({kDll});
        CHECK(ffb::update_package(sb.dir(), kManifestUrl, kGame, "mewcoop_loader.exe", no_launcher, nullptr, ffb_test::test_keys()).outcome ==
              ffb::PackageOutcome::Invalid);
        FakeNet optional_launcher = serving({{"mewcoop_loader.exe", "x", false}});
        CHECK(ffb::update_package(sb.dir(), kManifestUrl, kGame, "mewcoop_loader.exe", optional_launcher, nullptr, ffb_test::test_keys()).outcome ==
              ffb::PackageOutcome::Invalid);
        CHECK(no_launcher.files_asked() == 0 && optional_launcher.files_asked() == 0);
    }

    std::puts("manifest signature (#21): missing, empty, wrong key, tampered -- refused, nothing downloaded, "
              "no file in the folder changes");
    {
        // The attack the signature stops: a server that swaps mewcoop.dll and the
        // manifest's sha256 for it. The forged manifest is valid in every other
        // way, so only the signature can refuse it.
        const F forged_dll{kDll.name, std::string(3000, 'E') + "evil", true};
        const std::string genuine = manifest_for({kLoader, kDll});
        const std::string forged  = manifest_for({kLoader, forged_dll});
        struct Case { const char* what; int sig_status; std::string sig; std::string served; const char* reason; };
        const Case cases[] = {
            {"no .sig (404)", 404, "", forged, "the manifest is not signed: " },
            {"empty .sig", 200, "", forged, "the manifest: the signature is not 128 hex digits"},
            {"signed by a key nobody trusts", 200,
             ffb_test::sign(forged, ffb_test::kOtherSeedHex, ffb_test::kOtherPublicHex), forged,
             "the manifest: the signature does not match"},
            {"the genuine manifest's .sig on tampered bytes", 200, ffb_test::sign(genuine), forged,
             "the manifest: the signature does not match"},
        };
        for (const Case& c : cases) {
            std::printf("  case: %s\n", c.what);
            Sandbox sb("unsigned");
            fs::create_directories(sb.pkg);
            write_file(sb.pkg / kLoader.name, "loader v75");
            write_file(sb.pkg / kDll.name, "dll v75");
            const auto before = snapshot(sb.root);
            FakeNet net = serving({kLoader, forged_dll});
            net.pages[kManifestUrl] = {200, c.served};
            net.pages[kSigUrl]      = {c.sig_status, c.sig};
            const ffb::PackageResult r =
                ffb::update_package(sb.dir(), kManifestUrl, kGame, "mewcoop_loader.exe", net, nullptr, ffb_test::test_keys());
            CHECK(r.outcome == ffb::PackageOutcome::Unsigned);
            CHECK(r.reason.rfind(c.reason, 0) == 0);
            CHECK(net.files_asked() == 0);
            CHECK(r.updated.empty());
            CHECK(snapshot(sb.root) == before);

            // A fresh install refused the same way: not even the package folder appears.
            Sandbox fresh("unsigned-fresh");
            FakeNet net2 = serving({kLoader, forged_dll});
            net2.pages[kManifestUrl] = {200, c.served};
            net2.pages[kSigUrl]      = {c.sig_status, c.sig};
            CHECK(ffb::update_package(fresh.dir(), kManifestUrl, kGame, "", net2, nullptr, ffb_test::test_keys()).outcome ==
                  ffb::PackageOutcome::Unsigned);
            CHECK(!fs::exists(fresh.pkg));
        }

        std::puts("  control: the same forged manifest, validly signed, does install -- only the signature refused it");
        Sandbox sb("signed-forged");
        FakeNet net = serving({kLoader, forged_dll});
        CHECK(ffb::update_package(sb.dir(), kManifestUrl, kGame, "", net, nullptr, ffb_test::test_keys()).outcome ==
              ffb::PackageOutcome::Current);
        CHECK(read_file(sb.pkg / kDll.name) == forged_dll.content);

        std::puts("  no answer for the .sig: unreachable, nothing downloaded");
        Sandbox sb0("sig-unreachable");
        FakeNet net0 = serving({kLoader, kDll});
        net0.pages[kSigUrl] = {0, ""};
        CHECK(ffb::update_package(sb0.dir(), kManifestUrl, kGame, "", net0, nullptr, ffb_test::test_keys()).outcome ==
              ffb::PackageOutcome::Unreachable);
        CHECK(net0.files_asked() == 0);
        CHECK(!fs::exists(sb0.pkg));

        std::puts("  the compiled-in keys by default: a manifest signed with the test key is refused");
        Sandbox sb1("default-keys");
        FakeNet net1 = serving({kLoader, kDll});
        CHECK(ffb::update_package(sb1.dir(), kManifestUrl, kGame, "", net1, nullptr).outcome == ffb::PackageOutcome::Unsigned);
        CHECK(net1.files_asked() == 0);
    }

    {
        // #23: a manifest signed with the trusted key, but for another game. The
        // signature is good, so only its name can refuse it.
        std::puts("game A's signed manifest asked for as game B's: refused, nothing downloaded, nothing changes (#23)");
        Sandbox sb("wrong-game");
        fs::create_directories(sb.pkg);
        write_file(sb.pkg / kLoader.name, "loader v75");
        write_file(sb.pkg / kDll.name, "dll v75");
        const auto before = snapshot(sb.root);
        FakeNet net = serving({kLoader, kDll});   // says "mewgenics manifest", validly signed
        const ffb::PackageResult r =
            ffb::update_package(sb.dir(), kManifestUrl, "tab", "mewcoop_loader.exe", net, nullptr, ffb_test::test_keys());
        CHECK(r.outcome == ffb::PackageOutcome::WrongAddress);
        CHECK(r.reason == "the manifest is signed as \"mewgenics manifest\", not \"tab manifest\"");
        CHECK(net.was_asked(kSigUrl));
        CHECK(net.files_asked() == 0);
        CHECK(r.updated.empty() && r.manifest_text.empty());
        CHECK(snapshot(sb.root) == before);

        std::puts("  fresh install: not even the package folder appears");
        Sandbox fresh("wrong-game-fresh");
        FakeNet net2 = serving({kLoader, kDll});
        CHECK(ffb::update_package(fresh.dir(), kManifestUrl, "tab", "", net2, nullptr, ffb_test::test_keys()).outcome ==
              ffb::PackageOutcome::WrongAddress);
        CHECK(!fs::exists(fresh.pkg));

        std::puts("  a signed manifest with no \"signed_as\": refused the same way");
        Sandbox none("no-name");
        FakeNet net3 = serving({kLoader, kDll});
        std::string& text = net3.pages[kManifestUrl].body;
        const std::string name = "\"signed_as\":\"mewgenics manifest\",";
        text.erase(text.find(name), name.size());
        const ffb::PackageResult r3 =
            ffb::update_package(none.dir(), kManifestUrl, kGame, "", net3, nullptr, ffb_test::test_keys());
        CHECK(r3.outcome == ffb::PackageOutcome::WrongAddress);
        CHECK(r3.reason == "the manifest does not say which file it is (no \"signed_as\")");
        CHECK(net3.files_asked() == 0);
        CHECK(!fs::exists(none.pkg));

        std::puts("  control: the same manifest asked for as its own game installs");
        Sandbox own("own-game");
        FakeNet net4 = serving({kLoader, kDll});
        CHECK(ffb::update_package(own.dir(), kManifestUrl, kGame, "mewcoop_loader.exe", net4, nullptr,
                                  ffb_test::test_keys()).outcome == ffb::PackageOutcome::Current);
    }

    {
        // #23 review, finding 1: TEST 2 is a game's own key, which may sign only
        // "other manifest". Its valid signature on mewgenics' manifest is refused.
        std::puts("a game's key signs another game's manifest: refused, nothing downloaded, nothing changes (#23)");
        auto by_game_key = [](const std::string& body) {
            return ffb_test::sign(body, ffb_test::kOtherSeedHex, ffb_test::kOtherPublicHex);
        };
        Sandbox sb("wrong-key");
        fs::create_directories(sb.pkg);
        write_file(sb.pkg / kLoader.name, "loader v75");
        write_file(sb.pkg / kDll.name, "dll v75");
        const auto before = snapshot(sb.root);
        FakeNet net = serving({kLoader, kDll});   // says "mewgenics manifest"
        net.pages[kSigUrl] = {200, by_game_key(net.pages[kManifestUrl].body)};
        const ffb::PackageResult r =
            ffb::update_package(sb.dir(), kManifestUrl, kGame, "mewcoop_loader.exe", net, nullptr, ffb_test::game_keys());
        CHECK(r.outcome == ffb::PackageOutcome::WrongKey);
        CHECK(r.reason == "the manifest is signed as \"mewgenics manifest\" by a key that may sign only \"other manifest\"");
        CHECK(net.files_asked() == 0);
        CHECK(r.manifest_text.empty());
        CHECK(snapshot(sb.root) == before);

        std::puts("  control: the same key on its own game's manifest installs");
        Sandbox own("own-key");
        FakeNet net2 = serving({kLoader, kDll});
        std::string& text = net2.pages[kManifestUrl].body;
        text.replace(text.find("mewgenics manifest"), std::string("mewgenics manifest").size(), "other manifest");
        net2.pages[kSigUrl] = {200, by_game_key(text)};
        CHECK(ffb::update_package(own.dir(), kManifestUrl, "other", "mewcoop_loader.exe", net2, nullptr,
                                  ffb_test::game_keys()).outcome == ffb::PackageOutcome::Current);
    }

    std::puts("#64: mewgenics.ffbcoop.com stalls halfway through a file: that file comes whole from dl.ffbcoop.com");
    {
        const std::string up = "https://mewgenics.ffbcoop.com/update/";
        const std::string dl = "https://dl.ffbcoop.com/mewgenics/update/";
        const std::string text = manifest_for({kLoader, kDll, kSwf});   // says "mewgenics manifest"
        auto origin = [&] {
            HostNet n;
            n.pages[up + "manifest.json"]     = {200, text};
            n.pages[up + "manifest.json.sig"] = {200, ffb_test::sign(text)};
            n.pages[up + kLoader.name]        = {200, kLoader.content};
            n.pages[up + kDll.name]           = {0, kDll.content.substr(0, 1200)};   // stalls after 1200 bytes
            n.pages[up + kSwf.name]           = {200, kSwf.content};
            n.pages[dl + kDll.name]           = {200, kDll.content};
            n.pages[dl + kSwf.name]           = {200, kSwf.content};
            return n;
        };
        Sandbox sb("mirror-mid");
        HostNet inner = origin();
        std::vector<std::string> lines;
        ffb::MirrorNet net(inner, [&](const std::string& l) { lines.push_back(l); });
        const ffb::PackageResult r =
            ffb::update_package(sb.dir(), up + "manifest.json", kGame, "mewcoop_loader.exe", net, nullptr, ffb_test::test_keys());
        CHECK(r.outcome == ffb::PackageOutcome::Current);
        CHECK(r.updated.size() == 3);
        CHECK(read_file(sb.pkg / kLoader.name) == kLoader.content);
        CHECK(read_file(sb.pkg / kDll.name) == kDll.content);   // the mirror's bytes only, not 1200 of them twice
        CHECK(read_file(sb.pkg / kSwf.name) == kSwf.content);
        CHECK(no_staged_files(sb.pkg));
        CHECK(inner.was_asked(up + kDll.name) && inner.was_asked(dl + kDll.name));
        // mewgenics.ffbcoop.com stalled once: the next file goes to the mirror directly
        CHECK(!inner.was_asked(up + kSwf.name) && inner.was_asked(dl + kSwf.name));
        CHECK(lines == std::vector<std::string>({"[*] manifest.json from mewgenics.ffbcoop.com",
                                                 "[*] manifest.json.sig from mewgenics.ffbcoop.com",
                                                 "[*] mewcoop_loader.exe from mewgenics.ffbcoop.com",
                                                 "[!] mewgenics.ffbcoop.com stalled on mewcoop.dll -- fetching it from dl.ffbcoop.com",
                                                 "[*] mewcoop.dll from dl.ffbcoop.com",
                                                 "[*] mewcoop_ui.swf from dl.ffbcoop.com"}));

        std::puts("  the manifest and its .sig from the mirror pass the same signature and signed_as checks");
        Sandbox sb2("mirror-manifest");
        HostNet inner2 = origin();
        inner2.pages[up + "manifest.json"]     = {0, ""};
        inner2.pages[dl + "manifest.json"]     = {200, text};
        inner2.pages[dl + "manifest.json.sig"] = {200, ffb_test::sign(text)};
        inner2.pages[dl + kLoader.name]        = {200, kLoader.content};
        ffb::MirrorNet net2(inner2, nullptr);
        CHECK(ffb::update_package(sb2.dir(), up + "manifest.json", kGame, "mewcoop_loader.exe", net2, nullptr,
                                  ffb_test::test_keys()).outcome == ffb::PackageOutcome::Current);
        CHECK(inner2.was_asked(dl + "manifest.json.sig"));
        CHECK(read_file(sb2.pkg / kDll.name) == kDll.content);

        std::puts("  a mirror file that does not match the manifest's sha256 is refused: nothing replaced");
        Sandbox sb3("mirror-forged");
        fs::create_directories(sb3.pkg);
        write_file(sb3.pkg / kDll.name, "dll v75");
        const auto before = snapshot(sb3.root);
        HostNet inner3 = origin();
        inner3.pages[dl + kDll.name] = {200, std::string(3000, 'x') + "dll v76"};   // same size, other bytes
        ffb::MirrorNet net3(inner3, nullptr);
        const ffb::PackageResult r3 =
            ffb::update_package(sb3.dir(), up + "manifest.json", kGame, "mewcoop_loader.exe", net3, nullptr, ffb_test::test_keys());
        CHECK(r3.outcome == ffb::PackageOutcome::Failed);
        CHECK(r3.reason == "mewcoop.dll does not match its sha256 -- nothing was replaced");
        CHECK(snapshot(sb3.root) == before);

        std::puts("  a mirror manifest whose .sig does not match is refused: nothing downloaded");
        Sandbox sb4("mirror-unsigned");
        HostNet inner4 = origin();
        inner4.pages[up + "manifest.json"]     = {0, ""};
        inner4.pages[dl + "manifest.json"]     = {200, text};
        inner4.pages[dl + "manifest.json.sig"] = {200, ffb_test::sign(text + " ")};
        ffb::MirrorNet net4(inner4, nullptr);
        CHECK(ffb::update_package(sb4.dir(), up + "manifest.json", kGame, "mewcoop_loader.exe", net4, nullptr,
                                  ffb_test::test_keys()).outcome == ffb::PackageOutcome::Unsigned);
        CHECK(!inner4.was_asked(dl + kDll.name) && !inner4.was_asked(up + kLoader.name));
    }

    return ffb_test_result();
}
