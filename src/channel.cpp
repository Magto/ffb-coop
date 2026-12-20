// channel.cpp -- see channel.h.
#include "channel.h"

#include <cctype>

namespace ffb {

namespace {

const Channel kPublic = {
    "public",
    "FFB Co-op.exe",
    kPublicGamesJsonUrl,
    kPublicPackageDir,
    nullptr,
    nullptr,
};

const Channel kDev = {
    "dev",
    "FFB Co-op - dev.exe",
    "https://ffbcoop.com/dev/games.json",
    "FFB Co-op dev",
    "https://ffbcoop.com/dev/",
    "MEWCOOP_NOUPDATE=1",
};

const Channel* g_login_channel = nullptr;
std::string    g_login;

bool starts_with(const std::string& s, const char* prefix) {
    const std::string p(prefix);
    return s.size() >= p.size() && s.compare(0, p.size(), p) == 0;
}

const char kHttps[] = "https://";

// The old name and the name every download now uses (#35, #64): the same
// server, the same files.
const char* const kOldNames[][2] = {
    {"coopmods.com", "ffbcoop.com"},
    {"www.coopmods.com", "www.ffbcoop.com"},
    {"mewgenics.coopmods.com", "mewgenics.ffbcoop.com"},
};

// What the mirror serves, as its Caddyfile's known paths: a URL that starts
// with `from` (an exact file when it does not end in '/') is served at `to`
// followed by the same rest (Magto/ffbcoop-server
// modules/download-mirror/box/Caddyfile and box/sets.json).
struct MirrorPath { const char* from; const char* to; };
const MirrorPath kMirrorPaths[] = {
    {"https://ffbcoop.com/games.json", "https://dl.ffbcoop.com/ffbcoop/games.json"},
    {"https://ffbcoop.com/games.json.sig", "https://dl.ffbcoop.com/ffbcoop/games.json.sig"},
    {"https://ffbcoop.com/launcher/", "https://dl.ffbcoop.com/ffbcoop/launcher/"},
    {"https://mewgenics.ffbcoop.com/update/", "https://dl.ffbcoop.com/mewgenics/update/"},
};

}  // namespace

const Channel& public_channel() { return kPublic; }
const Channel& dev_channel() { return kDev; }

const Channel& this_channel() {
#ifdef FFB_DEV_CHANNEL
    return kDev;
#else
    return kPublic;
#endif
}

std::string url_host(const std::string& url) {
    const std::size_t start = sizeof(kHttps) - 1;
    if (url.size() < start) return std::string();
    for (std::size_t i = 0; i < start; ++i)
        if (std::tolower((unsigned char)url[i]) != kHttps[i]) return std::string();
    const std::size_t end = url.find_first_of("/?#", start);
    std::string host = url.substr(start, end == std::string::npos ? std::string::npos : end - start);
    if (host.find_first_of(":@") != std::string::npos) return std::string();
    for (char& c : host) c = (char)std::tolower((unsigned char)c);
    return host;
}

std::string ffbcoop_url(const std::string& url) {
    const std::string host = url_host(url);
    if (!host.empty())
        for (const auto& name : kOldNames)
            if (host == name[0]) return kHttps + std::string(name[1]) + url.substr(sizeof(kHttps) - 1 + host.size());
    return url;
}

std::string mirror_url(const std::string& url) {
    std::string u = ffbcoop_url(url);
    const std::string host = url_host(u);
    if (host.empty()) return std::string();
    // The scheme and host lowercased, as the table writes them; the path as given.
    u = kHttps + host + u.substr(sizeof(kHttps) - 1 + host.size());
    const std::string path = u.substr(0, u.find_first_of("?#"));
    for (const auto& m : kMirrorPaths) {
        const std::string from(m.from);
        const bool folder = from.back() == '/';
        if (folder ? path.size() > from.size() && starts_with(path, m.from) : path == from)
            return m.to + u.substr(from.size());
    }
    return std::string();
}

std::vector<std::string> mirror_urls(const std::string& url) {
    std::vector<std::string> urls{ffbcoop_url(url)};
    const std::string mirror = mirror_url(url);
    if (!mirror.empty()) urls.push_back(mirror);
    return urls;
}

std::string first_answer(const std::string& url,
                         const std::function<bool(const std::string& url)>& attempt,
                         const std::function<void(const std::string& host, const std::string& next)>& on_skip) {
    const std::vector<std::string> urls = mirror_urls(url);
    for (std::size_t i = 0; i < urls.size(); ++i) {
        if (attempt(urls[i])) return urls[i];
        if (i + 1 < urls.size() && on_skip) on_skip(url_host(urls[i]), url_host(urls[i + 1]));
    }
    return std::string();
}

std::string base64(const std::string& bytes) {
    static const char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    std::size_t i = 0;
    for (; i + 3 <= bytes.size(); i += 3) {
        const unsigned v = (unsigned char)bytes[i] << 16 | (unsigned char)bytes[i + 1] << 8 |
                           (unsigned char)bytes[i + 2];
        out += kAlphabet[v >> 18 & 63];
        out += kAlphabet[v >> 12 & 63];
        out += kAlphabet[v >> 6 & 63];
        out += kAlphabet[v & 63];
    }
    const std::size_t rest = bytes.size() - i;
    if (rest) {
        unsigned v = (unsigned char)bytes[i] << 16;
        if (rest == 2) v |= (unsigned char)bytes[i + 1] << 8;
        out += kAlphabet[v >> 18 & 63];
        out += kAlphabet[v >> 12 & 63];
        out += rest == 2 ? kAlphabet[v >> 6 & 63] : '=';
        out += '=';
    }
    return out;
}

std::string login_header(const Channel& ch, const std::string& login, const std::string& url) {
    if (!ch.login_prefix || !starts_with(ch.login_prefix, "https://")) return std::string();
    if (!starts_with(ffbcoop_url(url), ch.login_prefix)) return std::string();
    const std::size_t colon = login.find(':');
    if (colon == std::string::npos || colon == 0) return std::string();
    return "Authorization: Basic " + base64(login);
}

void set_process_login(const Channel& ch, const std::string& login) {
    g_login_channel = &ch;
    g_login         = login;
}

std::string process_login_header(const std::string& url) {
    return g_login_channel ? login_header(*g_login_channel, g_login, url) : std::string();
}

}  // namespace ffb
