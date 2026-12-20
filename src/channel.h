// channel.h -- which ffbcoop.com channel this exe reads, and where it installs
// (#26, docs/SPEC.md "Dev channel"), and the server's name and its mirror (#35, #64).
//
// One source, two exes. `FFB Co-op.exe` is the public channel. `FFB Co-op -
// dev.exe` is the same code built with FFB_DEV_CHANNEL defined (the
// ffb_coop_dev target in CMakeLists.txt): it reads games.json from
// ffbcoop.com/dev/, behind one shared password, and installs into
// `FFB Co-op dev\` beside the public `FFB Co-op\`. Everything else -- the
// signature check, the self-update rules, the package update -- is the same
// code with these values in place of the public ones.
//
// Both channels are always compiled in, so the unit tests run the dev values
// against the real flow without a second build; the build switch only picks
// which one this_channel() answers.
#pragma once

#include <functional>
#include <string>
#include <vector>

namespace ffb {

struct Channel {
    const char* name;            // "public" or "dev"
    const char* exe_name;        // the file players see: "FFB Co-op.exe"
    const char* games_json_url;  // fetched once per start
    const char* package_dir;     // the package folder's name inside the game folder
    // Every URL under this prefix is fetched with the dev login; nothing else
    // ever is. nullptr: this channel sends no login at all.
    const char* login_prefix;
    // Set in the environment the package launcher inherits ("NAME=VALUE"), or
    // nullptr. The dev channel sets MEWCOOP_NOUPDATE=1: the dev exe is the
    // package's updater, and the Mewgenics loader's own update would put the
    // public build back over the dev one.
    const char* launcher_env;
};

// The public channel's two names, also exported by app.h as kGamesJsonUrl and
// kPackageDirName. Constants, so those are set before any other file's
// statics read them.
inline constexpr char kPublicGamesJsonUrl[] = "https://ffbcoop.com/games.json";
inline constexpr char kPublicPackageDir[]   = "FFB Co-op";

const Channel& public_channel();
const Channel& dev_channel();

// The channel this exe was built for: dev_channel() with FFB_DEV_CHANNEL
// defined, public_channel() otherwise.
const Channel& this_channel();

// --- ffbcoop.com, then its mirror dl.ffbcoop.com (#35, #64; docs/SPEC.md "Server") --
//
// Every download comes from ffbcoop.com. A URL on the old name, coopmods.com
// (www. and mewgenics. under it too), is fetched at its ffbcoop.com form: the
// dev games.json still names coopmods.com/dev/ (docs/SPEC.md "Dev channel"),
// and the server answers both names with the same files. coopmods.com itself
// is never asked any more (#64).
//
// When ffbcoop.com stalls on a file -- no data for kStallMs, before the first
// byte or mid-transfer -- or does not answer at all, that one file is fetched
// again from the download mirror, dl.ffbcoop.com (Magto/ffbcoop-server
// modules/download-mirror), which serves a byte-identical, sha256-checked copy
// of the public download sets under one folder per host. Only those sets have
// a mirror form: never the dev channel, never anything the mirror does not
// serve. An HTTP status -- a 404 or a 401 included -- is the server's answer
// and is never retried. One rule, first_answer() below, used by both
// downloaders: MirrorNet (src/net.h) and the self-update (src/selfupdate_win.cpp).

// The download mirror's host.
inline constexpr char kMirrorHost[] = "dl.ffbcoop.com";

// How long a download may send nothing before it counts as stalled: before the
// first byte or between two reads (Martin, #64: "No data for 15 s at any point
// of a file").
inline constexpr unsigned kStallMs = 15000;

// The host of an https URL, lowercased; "" when it is not https or carries a
// port or a user name.
std::string url_host(const std::string& url);

// `url` on ffbcoop.com: a URL on coopmods.com, www.coopmods.com or
// mewgenics.coopmods.com becomes the same path on ffbcoop.com, www.ffbcoop.com or
// mewgenics.ffbcoop.com; anything else is returned as given.
std::string ffbcoop_url(const std::string& url);

// The same file on the mirror, or "" when the mirror does not serve it. The
// mirror's folders are the ones its Caddyfile serves:
//   https://ffbcoop.com/games.json, /games.json.sig, /launcher/<file>
//       -> https://dl.ffbcoop.com/ffbcoop/<the same path>
//   https://mewgenics.ffbcoop.com/update/<file>
//       -> https://dl.ffbcoop.com/mewgenics/update/<file>
// Taken from ffbcoop_url(url), so the coopmods.com forms map the same way.
// Nothing under https://ffbcoop.com/dev/ has one.
std::string mirror_url(const std::string& url);

// The URLs to try for `url`, in order: ffbcoop_url(url), then mirror_url(url)
// when there is one.
std::vector<std::string> mirror_urls(const std::string& url);

// Tries mirror_urls(url) in order until one serves. `attempt` fetches one URL
// and returns true when that is the end of it: the file came, or the server
// answered with a status; false when the host stalled or did not answer, so the
// next URL is tried. `on_skip(host, next_host)` is called for each URL that
// returned false, before the next is tried.
// -> the URL whose attempt returned true, or "" when none did.
std::string first_answer(const std::string& url,
                         const std::function<bool(const std::string& url)>& attempt,
                         const std::function<void(const std::string& host, const std::string& next)>& on_skip);

// --- the dev login ----------------------------------------------------------
//
// HTTP Basic with one fixed credential, "dev:<the shared password>", checked by
// Caddy's basic_auth on ffbcoop.com/dev/* and coopmods.com/dev/* (site/README.md). The password is
// built into the dev exe only, from outside the repo (cmake/dev_password.cmake);
// the public exe has none and sends nothing.

// The user name of the one dev credential.
inline constexpr char kDevLoginUser[] = "dev";

// RFC 4648 base64 with padding.
std::string base64(const std::string& bytes);

// The header line to send with a GET of `url`: "Authorization: Basic <...>" when
// the channel has a login prefix, ffbcoop_url(url) -- so a coopmods.com/dev/ URL
// from the dev games.json carries it too -- starts with it, and `login` is a
// "user:password" with a non-empty user; "" otherwise. Only an https prefix is
// ever set, so a login never travels in the clear.
std::string login_header(const Channel& ch, const std::string& login, const std::string& url);

// The login the Windows downloaders send (WinHttpNet and the self-update):
// set once at start by the dev exe (src/app_win.cpp), never by the public one.
// Empty by default.
void set_process_login(const Channel& ch, const std::string& login);
// login_header() for `url` with the channel and login set above.
std::string process_login_header(const std::string& url);

}  // namespace ffb
