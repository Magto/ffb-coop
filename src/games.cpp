// games.cpp -- see games.h. The rules are docs/SPEC.md's "Validation, field by
// field" table, in its order; unknown keys are ignored everywhere.
#include "games.h"

#include "plain_name.h"

#include <set>

#include "json.hpp"

namespace ffb {

using nlohmann::json;

namespace {

// Thrown by the checks below and caught once in parse_games_json, so each rule
// is one line and the first broken rule is the message.
struct Invalid {
    std::string what;
};

[[noreturn]] void invalid(const std::string& field, const std::string& why) {
    throw Invalid{field + ": " + why};
}

// A pointer, not a reference: `field` is often a temporary, and GCC's
// -Wdangling-reference cannot tell the result does not point into it.
const json* require(const json& obj, const char* key, const std::string& field) {
    auto it = obj.find(key);
    if (it == obj.end()) invalid(field, "missing");
    return &*it;
}

std::string require_string(const json& obj, const char* key, const std::string& field) {
    const json& v = *require(obj, key, field);
    if (!v.is_string()) invalid(field, "must be a string");
    return v.get<std::string>();
}

// nlohmann keeps a non-negative integer literal as number_unsigned and a
// negative one as number_integer; 1.0 is a float and is not an integer here.
std::uint64_t require_uint(const json& obj, const char* key, const std::string& field,
                           std::uint64_t min) {
    const json& v = *require(obj, key, field);
    if (!v.is_number_integer()) invalid(field, "must be an integer");
    if (!v.is_number_unsigned()) invalid(field, "must be at least " + std::to_string(min));
    const std::uint64_t n = v.get<std::uint64_t>();
    if (n < min) invalid(field, "must be at least " + std::to_string(min));
    return n;
}

bool is_https_url(const std::string& s) {
    static const std::string scheme = "https://";
    if (s.size() <= scheme.size() || ascii_lower(s.substr(0, scheme.size())) != scheme)
        return false;
    for (unsigned char c : s)
        if (c <= 0x20 || c == 0x7F) return false;
    const char host0 = s[scheme.size()];
    return host0 != '/' && host0 != '?' && host0 != '#';
}

std::string require_https_url(const json& obj, const char* key, const std::string& field) {
    std::string s = require_string(obj, key, field);
    if (!is_https_url(s)) invalid(field, "\"" + s + "\" is not an absolute https:// URL");
    return s;
}

bool is_sha256_hex(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s)
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F')))
            return false;
    return true;
}

bool is_game_id(const std::string& s) {
    if (s.empty() || s.size() > 32) return false;
    for (char c : s)
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '-')) return false;
    return true;
}

std::string require_exe_name(const json& obj, const char* key, const std::string& field) {
    std::string s = require_string(obj, key, field);
    std::string why;
    if (!is_plain_file_name(s, &why)) invalid(field, "\"" + s + "\" is not a plain file name (" + why + ")");
    if (!ends_with_exe(s)) invalid(field, "\"" + s + "\" does not end in .exe");
    return s;
}

LauncherInfo read_launcher(const json& root) {
    const json& l = *require(root, "launcher", "launcher");
    if (!l.is_object()) invalid("launcher", "must be an object");
    LauncherInfo out;
    out.version = require_string(l, "version", "launcher.version");
    std::uint64_t parts[3];
    if (!parse_version(out.version, parts))
        invalid("launcher.version", "\"" + out.version + "\" is not MAJOR.MINOR.PATCH");
    out.url = require_https_url(l, "url", "launcher.url");
    out.sha256 = require_string(l, "sha256", "launcher.sha256");
    if (!is_sha256_hex(out.sha256)) invalid("launcher.sha256", "must be exactly 64 hex digits");
    out.size = require_uint(l, "size", "launcher.size", 1);
    return out;
}

// --- the "logs" block (#49) --------------------------------------------------

const char* const kLogRoots[] = {"{package}", "{appdata}", "{localappdata}", "{locallow}", "{wer}"};

// One segment of `in` or `match` after the root: a plain file name once each
// `*` stands for a letter, and no brace, so a root can only open `in`.
void check_log_segment(const std::string& seg, const std::string& field) {
    if (seg.find_first_of("{}") != std::string::npos)
        invalid(field, "\"" + seg + "\": a root may only open \"in\"");
    std::string plain = seg;
    for (char& c : plain)
        if (c == '*') c = 'x';
    std::string why;
    if (!is_plain_file_name(plain, &why)) invalid(field, "\"" + seg + "\" is not a plain name (" + why + ")");
}

// Splits on backslashes; an empty segment (a leading, doubled or trailing
// backslash) is refused, which also refuses \\server paths.
std::vector<std::string> log_segments(const std::string& s, const std::string& field) {
    std::vector<std::string> out;
    std::size_t start = 0;
    for (;;) {
        const std::size_t end = s.find('\\', start);
        const std::string seg = s.substr(start, end == std::string::npos ? std::string::npos : end - start);
        if (seg.empty()) invalid(field, "\"" + s + "\" has an empty part");
        out.push_back(seg);
        if (end == std::string::npos) return out;
        start = end + 1;
    }
}

LogFileRule read_log_rule(const json& f, const std::string& at) {
    if (!f.is_object()) invalid(at, "must be an object");
    LogFileRule out;
    out.in = require_string(f, "in", at + ".in");
    const std::vector<std::string> in = log_segments(out.in, at + ".in");
    bool root = false;
    for (const char* r : kLogRoots) root = root || in[0] == r;
    if (!root)
        invalid(at + ".in", "\"" + out.in + "\" must start with {package}, {appdata}, {localappdata}, "
                            "{locallow} or {wer}");
    for (std::size_t i = 1; i < in.size(); ++i) check_log_segment(in[i], at + ".in");
    out.match = require_string(f, "match", at + ".match");
    for (const std::string& seg : log_segments(out.match, at + ".match")) check_log_segment(seg, at + ".match");
    const std::string what = require_string(f, "what", at + ".what");
    if (what == "trace") out.what = LogWhat::Trace;
    else if (what == "boot") out.what = LogWhat::Boot;
    else if (what == "crash") out.what = LogWhat::Crash;
    else invalid(at + ".what", "\"" + what + "\" is not trace, boot or crash");
    if (f.contains("tail_kb")) {
        out.tail_kb = require_uint(f, "tail_kb", at + ".tail_kb", 1);
        // 64 MiB, the largest single file a report takes (the #80 plan, section 2).
        if (out.tail_kb > 65536) invalid(at + ".tail_kb", "must be at most 65536");
    }
    return out;
}

GameLogs read_logs(const json& l, const std::string& at) {
    if (!l.is_object()) invalid(at, "must be an object");
    GameLogs out;
    out.kind = require_string(l, "kind", at + ".kind");
    bool known = false;
    for (std::size_t i = 0; i < kLogUploadKindCount; ++i) known = known || out.kind == kLogUploadKinds[i];
    if (!known) invalid(at + ".kind", "\"" + out.kind + "\" is not an upload this launcher knows");
    out.upload = require_https_url(l, "upload", at + ".upload");
    const json& files = *require(l, "files", at + ".files");
    if (!files.is_array()) invalid(at + ".files", "must be an array");
    if (files.empty()) invalid(at + ".files", "has no entries");
    for (std::size_t i = 0; i < files.size(); ++i)
        out.files.push_back(read_log_rule(files[i], at + ".files[" + std::to_string(i) + "]"));
    return out;
}

GameEntry read_game(const json& g, const std::string& at) {
    if (!g.is_object()) invalid(at, "must be an object");
    GameEntry out;
    out.id = require_string(g, "id", at + ".id");
    if (!is_game_id(out.id))
        invalid(at + ".id", "\"" + out.id + "\" must be 1-32 characters from a-z, 0-9 and -");
    out.name = require_string(g, "name", at + ".name");
    if (out.name.empty()) invalid(at + ".name", "is empty");
    out.exe = require_exe_name(g, "exe", at + ".exe");
    out.steam_appid = require_uint(g, "steam_appid", at + ".steam_appid", 0);
    out.manifest = require_https_url(g, "manifest", at + ".manifest");
    out.launcher = require_exe_name(g, "launcher", at + ".launcher");
    // Optional, and on its own: a broken block costs this game its bug report,
    // never the file (docs/SPEC.md "The logs block").
    const auto logs = g.find("logs");
    if (logs != g.end()) {
        try {
            out.logs = read_logs(*logs, at + ".logs");
            out.has_logs = true;
        } catch (const Invalid& e) {
            out.logs = GameLogs{};
            out.logs_error = e.what;
        }
    }
    return out;
}

}  // namespace

const char* const kLogUploadKinds[] = {"launcher-v1"};
const std::size_t kLogUploadKindCount = sizeof(kLogUploadKinds) / sizeof(kLogUploadKinds[0]);

bool parse_version(const std::string& s, std::uint64_t out[3]) {
    std::size_t i = 0;
    for (int part = 0; part < 3; ++part) {
        if (part > 0) {
            if (i >= s.size() || s[i] != '.') return false;
            ++i;
        }
        const std::size_t start = i;
        std::uint64_t n = 0;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') {
            const std::uint64_t d = static_cast<std::uint64_t>(s[i] - '0');
            if (n > (UINT64_MAX - d) / 10) return false;  // does not fit
            n = n * 10 + d;
            ++i;
        }
        if (i == start) return false;
        out[part] = n;
    }
    return i == s.size();
}

GamesJsonResult parse_games_json(const std::string& text) {
    GamesJsonResult r;
    // No exceptions, no comments: strict JSON, and a parse error is a discarded value.
    const json root = json::parse(text, nullptr, false, false);
    if (root.is_discarded()) {
        r.error = "not valid JSON";
        return r;
    }
    try {
        if (!root.is_object()) invalid("(top level)", "must be an object");

        const json& schema = *require(root, "schema", "schema");
        if (!schema.is_number_integer()) invalid("schema", "must be an integer");
        if (!schema.is_number_unsigned() || schema.get<std::uint64_t>() != 1)
            invalid("schema", schema.dump() + " is not a format this launcher knows (only 1)");

        const auto signed_as = root.find("signed_as");
        if (signed_as != root.end()) {
            if (!signed_as->is_string()) invalid("signed_as", "must be a string");
            r.value.signed_as = signed_as->get<std::string>();
        }

        r.value.launcher = read_launcher(root);

        const json& games = *require(root, "games", "games");
        if (!games.is_array()) invalid("games", "must be an array");
        if (games.empty()) invalid("games", "has no entries");
        std::set<std::string> ids, exes;
        for (std::size_t i = 0; i < games.size(); ++i) {
            const std::string at = "games[" + std::to_string(i) + "]";
            GameEntry g = read_game(games[i], at);
            if (!ids.insert(g.id).second) invalid(at + ".id", "\"" + g.id + "\" appears twice");
            if (!exes.insert(ascii_lower(g.exe)).second)
                invalid(at + ".exe", "\"" + g.exe + "\" appears twice");
            r.value.games.push_back(std::move(g));
        }
    } catch (const Invalid& e) {
        r.value = GamesJson{};
        r.error = e.what;
        return r;
    }
    r.ok = true;
    return r;
}

}  // namespace ffb
