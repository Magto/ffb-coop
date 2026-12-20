// test_mirror.cpp -- ffbcoop.com first, the download mirror dl.ffbcoop.com when
// it stalls (#64, docs/SPEC.md "Server"; #35 before it): the URLs mirror_urls()
// gives each URL and which have a mirror form, when MirrorNet and first_answer()
// (the self-update's rule) move on to the mirror and when they must not, that a
// body broken halfway is delivered again only to a receiver that restarted,
// that a stalled host is skipped for the rest of the start, the lines logged,
// that coopmods.com is never asked, and that the dev login goes to ffbcoop.com/dev/
// only.
//
// The inner Net is a fake that answers per URL; MirrorNet itself is the real
// one. The expected URLs come from the mirror's own paths (Magto/ffbcoop-server
// modules/download-mirror/box/Caddyfile: /ffbcoop/games.json, its .sig,
// /ffbcoop/launcher/*, /mewgenics/update/*) and the lines from the issue's Done
// looks like, not from a run.
#include "channel.h"
#include "net.h"
#include "ffb_test.h"

#include <map>
#include <string>
#include <vector>

using namespace ffb;

namespace {

// Answers each URL with {status, body}; a URL it does not know is a 404. A
// status 0 with a body sends the body and then fails, as a read that stalls
// halfway does; a status 0 without one is a stall before the first byte.
struct FakeNet : Net {
    std::map<std::string, std::pair<int, std::string>> pages;
    std::vector<std::string> asked;
    int get(const std::string& url, const Sink& sink) override {
        asked.push_back(url);
        const auto it = pages.find(url);
        if (it == pages.end()) return 404;
        if (!it->second.second.empty() && (it->second.first == 200 || it->second.first == 0))
            sink(it->second.second.data(), it->second.second.size());
        return it->second.first;
    }
};

struct Mirror {
    FakeNet                  inner;
    std::vector<std::string> log;
    MirrorNet                net{inner, [this](const std::string& l) { log.push_back(l); }};
    // Restartable, as every fetch in the exe is (get_body, the package's files).
    int get(const std::string& url, std::string* body) { return get_body(net, url, body); }
    // Plain get(): a receiver that cannot start over.
    int get_once(const std::string& url, std::string* body) {
        body->clear();
        return net.get(url, [body](const char* p, std::size_t n) { body->append(p, n); return true; });
    }
};

const std::vector<std::string> kNone;

std::vector<std::string> v(std::initializer_list<const char*> l) {
    return std::vector<std::string>(l.begin(), l.end());
}

void test_order() {
    std::printf("each public download: its ffbcoop.com URL, then the same file on dl.ffbcoop.com\n");
    CHECK(mirror_urls("https://ffbcoop.com/games.json") ==
          v({"https://ffbcoop.com/games.json", "https://dl.ffbcoop.com/ffbcoop/games.json"}));
    CHECK(mirror_urls("https://ffbcoop.com/games.json.sig") ==
          v({"https://ffbcoop.com/games.json.sig", "https://dl.ffbcoop.com/ffbcoop/games.json.sig"}));
    CHECK(mirror_urls("https://ffbcoop.com/launcher/FFB%20Co-op.exe") ==
          v({"https://ffbcoop.com/launcher/FFB%20Co-op.exe", "https://dl.ffbcoop.com/ffbcoop/launcher/FFB%20Co-op.exe"}));
    CHECK(mirror_urls("https://mewgenics.ffbcoop.com/update/manifest.json") ==
          v({"https://mewgenics.ffbcoop.com/update/manifest.json",
             "https://dl.ffbcoop.com/mewgenics/update/manifest.json"}));
    CHECK(mirror_urls("https://mewgenics.ffbcoop.com/update/manifest.json.sig") ==
          v({"https://mewgenics.ffbcoop.com/update/manifest.json.sig",
             "https://dl.ffbcoop.com/mewgenics/update/manifest.json.sig"}));
    CHECK(mirror_urls("https://mewgenics.ffbcoop.com/update/mewcoop.dll") ==
          v({"https://mewgenics.ffbcoop.com/update/mewcoop.dll", "https://dl.ffbcoop.com/mewgenics/update/mewcoop.dll"}));
    // the host in any case; the path, query and fragment exactly as given
    CHECK(mirror_urls("https://FFBcoop.COM/launcher/a%20b.exe?x=1#y") ==
          v({"https://FFBcoop.COM/launcher/a%20b.exe?x=1#y", "https://dl.ffbcoop.com/ffbcoop/launcher/a%20b.exe?x=1#y"}));
    CHECK(mirror_url("https://ffbcoop.com/games.json?x=1") == "https://dl.ffbcoop.com/ffbcoop/games.json?x=1");

    std::printf("a URL on coopmods.com: its ffbcoop.com form, then the mirror; coopmods.com itself never\n");
    CHECK(mirror_urls("https://coopmods.com/games.json") ==
          v({"https://ffbcoop.com/games.json", "https://dl.ffbcoop.com/ffbcoop/games.json"}));
    CHECK(mirror_urls("https://coopmods.com/launcher/FFB%20Co-op.exe") ==
          v({"https://ffbcoop.com/launcher/FFB%20Co-op.exe", "https://dl.ffbcoop.com/ffbcoop/launcher/FFB%20Co-op.exe"}));
    CHECK(mirror_urls("https://mewgenics.coopmods.com/update/mewcoop.dll") ==
          v({"https://mewgenics.ffbcoop.com/update/mewcoop.dll", "https://dl.ffbcoop.com/mewgenics/update/mewcoop.dll"}));
    CHECK(mirror_urls("https://www.coopmods.com/games.json") == v({"https://www.ffbcoop.com/games.json"}));
    CHECK(mirror_urls("https://CoopMods.COM/Dev/a%20b.json?x=1#y") == v({"https://ffbcoop.com/Dev/a%20b.json?x=1#y"}));
    CHECK(ffbcoop_url("https://coopmods.com") == "https://ffbcoop.com");
    CHECK(ffbcoop_url("https://ffbcoop.com/games.json") == "https://ffbcoop.com/games.json");

    std::printf("the dev channel has no mirror form, on either name\n");
    for (const char* u : {"https://ffbcoop.com/dev/games.json", "https://ffbcoop.com/dev/games.json.sig",
                          "https://ffbcoop.com/dev/launcher/FFB%20Co-op%20-%20dev.exe",
                          "https://ffbcoop.com/dev/mewgenics/manifest.json", "https://ffbcoop.com/dev/mewgenics/mewcoop.dll"}) {
        CHECK(mirror_url(u) == "");
        CHECK(mirror_urls(u) == v({u}));
    }
    CHECK(mirror_urls("https://coopmods.com/dev/games.json") == v({"https://ffbcoop.com/dev/games.json"}));
    CHECK(mirror_urls("https://coopmods.com/dev/mewgenics/manifest.json") ==
          v({"https://ffbcoop.com/dev/mewgenics/manifest.json"}));

    std::printf("anything the mirror does not serve: the URL alone\n");
    for (const char* u : {"https://www.ffbcoop.com/games.json", "https://ffbcoop.com/games.jsonx", "https://ffbcoop.com/games",
                          "https://ffbcoop.com/launcher/", "https://ffbcoop.com/", "https://ffbcoop.com",
                          "https://ffbcoop.com/report", "https://mewgenics.ffbcoop.com/dl/mewcoop.zip",
                          "https://mewgenics.ffbcoop.com/update/", "https://tab.ffbcoop.com/update/dev/manifest.json",
                          "https://dl.ffbcoop.com/ffbcoop/games.json", "https://example.test/update/manifest.json",
                          "https://ffbcoop.com.evil.test/games.json", "https://evil.test/https://ffbcoop.com/games.json",
                          "http://ffbcoop.com/games.json", "https://ffbcoop.com:8443/games.json",
                          "https://dev@ffbcoop.com/games.json", "", "ffbcoop.com/games.json"}) {
        CHECK(mirror_url(u) == "");
        CHECK(mirror_urls(u) == v({u}));
    }
}

void test_host() {
    std::printf("url_host: lowercased, https only, no port or user\n");
    CHECK(url_host("https://Mewgenics.FFBcoop.com/update/manifest.json") == "mewgenics.ffbcoop.com");
    CHECK(url_host("https://ffbcoop.com?x") == "ffbcoop.com");
    CHECK(url_host("http://ffbcoop.com/") == "");
    CHECK(url_host("https://ffbcoop.com:443/") == "");
    CHECK(url_host("https://a@ffbcoop.com/") == "");
}

void test_ffbcoop_answers() {
    std::printf("ffbcoop.com answers: one request, and one line naming the file and its host\n");
    Mirror m;
    m.inner.pages["https://ffbcoop.com/games.json"] = {200, "{}"};
    std::string body;
    CHECK(m.get("https://ffbcoop.com/games.json", &body) == 200);
    CHECK(body == "{}");
    CHECK(m.inner.asked == v({"https://ffbcoop.com/games.json"}));
    CHECK(m.log == v({"[*] games.json from ffbcoop.com"}));

    std::printf("every file gets its own line, the same host or not; %%20 is shown as a space\n");
    m.inner.pages["https://ffbcoop.com/games.json.sig"]                 = {200, "sig"};
    m.inner.pages["https://mewgenics.ffbcoop.com/update/manifest.json"] = {200, "m"};
    m.inner.pages["https://ffbcoop.com/launcher/FFB%20Co-op.exe"]       = {200, "exe"};
    CHECK(m.get("https://ffbcoop.com/games.json.sig", &body) == 200);
    CHECK(m.get("https://mewgenics.coopmods.com/update/manifest.json", &body) == 200 && body == "m");
    CHECK(m.get("https://ffbcoop.com/launcher/FFB%20Co-op.exe", &body) == 200 && body == "exe");
    CHECK(m.log == v({"[*] games.json from ffbcoop.com", "[*] games.json.sig from ffbcoop.com",
                      "[*] manifest.json from mewgenics.ffbcoop.com", "[*] FFB Co-op.exe from ffbcoop.com"}));

    std::printf("an HTTP status other than 200 is named on the line too\n");
    Mirror n;
    CHECK(n.get("https://ffbcoop.com/games.json", &body) == 404);
    CHECK(n.log == v({"[*] games.json from ffbcoop.com (HTTP 404)"}));
}

void test_stall_before_first_byte() {
    std::printf("ffbcoop.com stalls before the first byte: the same file from dl.ffbcoop.com, and the log says so\n");
    Mirror m;
    m.inner.pages["https://ffbcoop.com/games.json"]             = {0, ""};
    m.inner.pages["https://dl.ffbcoop.com/ffbcoop/games.json"] = {200, "{}"};
    std::string body;
    CHECK(m.get("https://ffbcoop.com/games.json", &body) == 200);
    CHECK(body == "{}");
    CHECK(m.inner.asked == v({"https://ffbcoop.com/games.json", "https://dl.ffbcoop.com/ffbcoop/games.json"}));
    CHECK(m.log == v({"[!] ffbcoop.com stalled on games.json -- fetching it from dl.ffbcoop.com",
                      "[*] games.json from dl.ffbcoop.com"}));

    std::printf("a Mewgenics file: mewgenics.ffbcoop.com, then dl.ffbcoop.com/mewgenics/update/\n");
    Mirror n;
    n.inner.pages["https://mewgenics.ffbcoop.com/update/mewcoop.dll"]  = {0, ""};
    n.inner.pages["https://dl.ffbcoop.com/mewgenics/update/mewcoop.dll"] = {200, "dll"};
    CHECK(n.get("https://mewgenics.ffbcoop.com/update/mewcoop.dll", &body) == 200 && body == "dll");
    CHECK(n.inner.asked == v({"https://mewgenics.ffbcoop.com/update/mewcoop.dll",
                              "https://dl.ffbcoop.com/mewgenics/update/mewcoop.dll"}));
    CHECK(n.log == v({"[!] mewgenics.ffbcoop.com stalled on mewcoop.dll -- fetching it from dl.ffbcoop.com",
                      "[*] mewcoop.dll from dl.ffbcoop.com"}));

    std::printf("the mirror stalls too: 0, both tried, nothing delivered\n");
    Mirror o;
    o.inner.pages["https://ffbcoop.com/games.json"]             = {0, ""};
    o.inner.pages["https://dl.ffbcoop.com/ffbcoop/games.json"] = {0, ""};
    CHECK(o.get("https://ffbcoop.com/games.json", &body) == 0 && body.empty());
    CHECK(o.inner.asked.size() == 2);
    CHECK(o.log == v({"[!] ffbcoop.com stalled on games.json -- fetching it from dl.ffbcoop.com"}));
}

void test_stall_mid_transfer() {
    std::printf("ffbcoop.com stalls halfway: the receiver starts over, and gets the mirror's whole file only\n");
    Mirror m;
    m.inner.pages["https://ffbcoop.com/launcher/FFB%20Co-op.exe"]             = {0, "half"};
    m.inner.pages["https://dl.ffbcoop.com/ffbcoop/launcher/FFB%20Co-op.exe"] = {200, "whole"};
    std::string body;
    CHECK(m.get("https://ffbcoop.com/launcher/FFB%20Co-op.exe", &body) == 200);
    CHECK(body == "whole");
    CHECK(m.inner.asked == v({"https://ffbcoop.com/launcher/FFB%20Co-op.exe",
                              "https://dl.ffbcoop.com/ffbcoop/launcher/FFB%20Co-op.exe"}));
    CHECK(m.log == v({"[!] ffbcoop.com stalled on FFB Co-op.exe -- fetching it from dl.ffbcoop.com",
                      "[*] FFB Co-op.exe from dl.ffbcoop.com"}));

    std::printf("the same break through plain get(), which cannot start over: not retried, no byte arrives twice\n");
    Mirror n;
    n.inner.pages = m.inner.pages;
    CHECK(n.get_once("https://ffbcoop.com/launcher/FFB%20Co-op.exe", &body) == 0);
    CHECK(body == "half");
    CHECK(n.inner.asked == v({"https://ffbcoop.com/launcher/FFB%20Co-op.exe"}));

    std::printf("a receiver whose restart fails: not retried either\n");
    Mirror o;
    o.inner.pages = m.inner.pages;
    body.clear();
    int restarts = 0;
    const int st = o.net.get_restartable(
        "https://ffbcoop.com/launcher/FFB%20Co-op.exe",
        [&](const char* p, std::size_t k) { body.append(p, k); return true; },
        [&] { ++restarts; return false; });
    CHECK(st == 0);
    CHECK(restarts == 1);
    CHECK(o.inner.asked == v({"https://ffbcoop.com/launcher/FFB%20Co-op.exe"}));

    std::printf("a receiver that stops the transfer itself (too many bytes) is not a stall: not retried\n");
    Mirror q;
    q.inner.pages["https://ffbcoop.com/games.json"]             = {200, "too long"};
    q.inner.pages["https://dl.ffbcoop.com/ffbcoop/games.json"] = {200, "{}"};
    CHECK(q.net.get_restartable(
              "https://ffbcoop.com/games.json", [](const char*, std::size_t) { return false; },
              [] { return true; }) == 200);
    CHECK(q.inner.asked == v({"https://ffbcoop.com/games.json"}));
}

void test_no_fallback() {
    std::printf("an HTTP status is ffbcoop.com's answer: never retried on the mirror\n");
    for (int status : {404, 401, 403, 500}) {
        Mirror m;
        m.inner.pages["https://ffbcoop.com/games.json"]             = {status, ""};
        m.inner.pages["https://dl.ffbcoop.com/ffbcoop/games.json"] = {200, "{}"};
        std::string body;
        CHECK(m.get("https://ffbcoop.com/games.json", &body) == status);
        CHECK(body.empty());
        CHECK(m.inner.asked == v({"https://ffbcoop.com/games.json"}));
    }

    std::printf("the dev channel never goes to the mirror: a stall there is a stall\n");
    for (const char* u : {"https://ffbcoop.com/dev/games.json", "https://coopmods.com/dev/games.json"}) {
        Mirror m;
        m.inner.pages["https://ffbcoop.com/dev/games.json"]             = {0, ""};
        m.inner.pages["https://dl.ffbcoop.com/ffbcoop/dev/games.json"] = {200, "{}"};
        m.inner.pages["https://dl.ffbcoop.com/ffbcoop/games.json"]     = {200, "{}"};
        std::string body;
        CHECK(m.get(u, &body) == 0);
        CHECK(body.empty());
        CHECK(m.inner.asked == v({"https://ffbcoop.com/dev/games.json"}));
        CHECK(m.log == kNone);
        std::printf("  control: the same stall on the public games.json does reach the mirror\n");
        m.inner.pages["https://ffbcoop.com/games.json"] = {0, ""};
        CHECK(m.get("https://ffbcoop.com/games.json", &body) == 200 && body == "{}");
        CHECK(m.inner.asked.back() == "https://dl.ffbcoop.com/ffbcoop/games.json");
    }

    std::printf("coopmods.com is never asked: its URLs go to ffbcoop.com, then the mirror or nothing\n");
    Mirror c;
    c.inner.pages["https://ffbcoop.com/games.json"]      = {0, ""};
    c.inner.pages["https://coopmods.com/games.json"]     = {200, "old"};
    c.inner.pages["https://dl.ffbcoop.com/ffbcoop/games.json"] = {200, "{}"};
    c.inner.pages["https://www.ffbcoop.com/x"]           = {0, ""};
    c.inner.pages["https://www.coopmods.com/x"]          = {200, "old"};
    std::string body;
    CHECK(c.get("https://coopmods.com/games.json", &body) == 200 && body == "{}");
    CHECK(c.get("https://www.coopmods.com/x", &body) == 0);
    CHECK(c.inner.asked == v({"https://ffbcoop.com/games.json", "https://dl.ffbcoop.com/ffbcoop/games.json",
                              "https://www.ffbcoop.com/x"}));

    std::printf("a URL on no known host: asked once, as given\n");
    Mirror e;
    e.inner.pages["https://example.test/update/manifest.json"] = {0, ""};
    CHECK(e.get("https://example.test/update/manifest.json", &body) == 0);
    CHECK(e.inner.asked == v({"https://example.test/update/manifest.json"}));
    CHECK(e.log == kNone);
}

void test_first_answer() {
    std::printf("first_answer, the rule the self-update runs: ffbcoop.com first, the mirror only after a stall\n");
    std::vector<std::string> tried, skipped;
    auto run = [&](const std::string& url, std::vector<bool> answers) {
        tried.clear();
        skipped.clear();
        return first_answer(
            url,
            [&](const std::string& u) {
                tried.push_back(u);
                return answers[tried.size() - 1];
            },
            [&](const std::string& host, const std::string& next) { skipped.push_back(host + " -> " + next); });
    };
    const std::string exe_ffb = "https://ffbcoop.com/launcher/FFB%20Co-op.exe";
    const std::string exe_old = "https://coopmods.com/launcher/FFB%20Co-op.exe";
    const std::string exe_dl  = "https://dl.ffbcoop.com/ffbcoop/launcher/FFB%20Co-op.exe";

    // ffbcoop.com answers (any status, a failed download included): nothing more is tried
    CHECK(run(exe_old, {true, true}) == exe_ffb);
    CHECK(tried == v({exe_ffb.c_str()}));
    CHECK(skipped == kNone);

    // ffbcoop.com stalls: the mirror, and one skip naming both
    CHECK(run(exe_ffb, {false, true}) == exe_dl);
    CHECK(tried == v({exe_ffb.c_str(), exe_dl.c_str()}));
    CHECK(skipped == v({"ffbcoop.com -> dl.ffbcoop.com"}));

    // both stall: "", both tried, one skip (there is no third host to try)
    CHECK(run(exe_old, {false, false}) == "");
    CHECK(tried == v({exe_ffb.c_str(), exe_dl.c_str()}) && skipped.size() == 1);

    // the dev exe's own update: ffbcoop.com/dev/ only, never the mirror
    CHECK(run("https://coopmods.com/dev/launcher/FFB%20Co-op%20-%20dev.exe", {false}) == "");
    CHECK(tried == v({"https://ffbcoop.com/dev/launcher/FFB%20Co-op%20-%20dev.exe"}) && skipped == kNone);

    // no mirror form: asked once, as given
    CHECK(run("https://example.test/x.exe", {false}) == "");
    CHECK(tried == v({"https://example.test/x.exe"}) && skipped == kNone);
}

void test_stalled_host_skipped() {
    std::printf("a host that stalled is not asked again this start while the mirror serves the file: one wait, one line\n");
    Mirror m;
    m.inner.pages["https://ffbcoop.com/games.json"]                 = {0, ""};
    m.inner.pages["https://dl.ffbcoop.com/ffbcoop/games.json"]     = {200, "{}"};
    m.inner.pages["https://dl.ffbcoop.com/ffbcoop/games.json.sig"] = {200, "sig"};
    std::string body;
    CHECK(m.get("https://ffbcoop.com/games.json", &body) == 200);
    CHECK(m.get("https://ffbcoop.com/games.json.sig", &body) == 200 && body == "sig");
    CHECK(m.inner.asked == v({"https://ffbcoop.com/games.json", "https://dl.ffbcoop.com/ffbcoop/games.json",
                              "https://dl.ffbcoop.com/ffbcoop/games.json.sig"}));
    CHECK(m.log == v({"[!] ffbcoop.com stalled on games.json -- fetching it from dl.ffbcoop.com",
                      "[*] games.json from dl.ffbcoop.com", "[*] games.json.sig from dl.ffbcoop.com"}));

    std::printf("another host is its own: mewgenics.ffbcoop.com is still asked first\n");
    m.inner.pages["https://mewgenics.ffbcoop.com/update/manifest.json"] = {200, "m"};
    CHECK(m.get("https://mewgenics.ffbcoop.com/update/manifest.json", &body) == 200 && body == "m");
    CHECK(m.inner.asked.back() == "https://mewgenics.ffbcoop.com/update/manifest.json");

    std::printf("a file the mirror does not serve is still asked of the stalled host\n");
    m.inner.pages["https://ffbcoop.com/other"] = {200, "o"};
    CHECK(m.get("https://ffbcoop.com/other", &body) == 200 && body == "o");
    CHECK(m.inner.asked.back() == "https://ffbcoop.com/other");
}

void test_dev_login() {
    std::printf("the dev login goes to ffbcoop.com/dev/, and to a coopmods.com/dev/ URL fetched there; never to the mirror\n");
    const Channel& dev = dev_channel();
    const std::string login = "dev:x";
    const std::string want  = "Authorization: Basic " + base64(login);
    CHECK(login_header(dev, login, "https://ffbcoop.com/dev/games.json") == want);
    CHECK(login_header(dev, login, "https://coopmods.com/dev/games.json") == want);
    CHECK(login_header(dev, login, "https://ffbcoop.com/dev/mewgenics/mewcoop.dll") == want);
    CHECK(login_header(dev, login, "https://ffbcoop.com/games.json") == "");
    CHECK(login_header(dev, login, "https://www.ffbcoop.com/dev/games.json") == "");
    CHECK(login_header(dev, login, "https://mewgenics.ffbcoop.com/dev/games.json") == "");
    CHECK(login_header(dev, login, "http://ffbcoop.com/dev/games.json") == "");
    CHECK(login_header(dev, login, "https://ffbcoop.com.evil.test/dev/games.json") == "");
    CHECK(login_header(dev, login, "https://dl.ffbcoop.com/ffbcoop/dev/games.json") == "");
    CHECK(login_header(dev, login, "https://dl.ffbcoop.com/ffbcoop/games.json") == "");
    CHECK(login_header(public_channel(), login, "https://ffbcoop.com/dev/games.json") == "");
}

}  // namespace

int main() {
    test_order();
    test_host();
    test_ffbcoop_answers();
    test_stall_before_first_byte();
    test_stall_mid_transfer();
    test_no_fallback();
    test_first_answer();
    test_stalled_host_skipped();
    test_dev_login();
    return ffb_test_result();
}
