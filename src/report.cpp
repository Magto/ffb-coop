// report.cpp -- see report.h.
#include "report.h"

#include "channel.h"
#include "gzip.h"

#include <json.hpp>

#include <algorithm>
#include <fstream>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#endif

namespace ffb {

namespace {

// The largest single file a report reads (docs/SPEC.md, the logs block's tail_kb).
constexpr std::uint64_t kMaxReadBytes = 64ull * 1024 * 1024;
// The most of an answer kept: a code's JSON or one line.
constexpr std::size_t kMaxAnswerBytes = 64 * 1024;
// The most of the server's own line shown.
constexpr std::size_t kMaxReasonBytes = 300;

const char kUtf16Bom[] = "\xFF\xFE";

unsigned char lower_ascii(unsigned char c) { return (c >= 'A' && c <= 'Z') ? (unsigned char)(c - 'A' + 'a') : c; }

// A byte that is part of a word: an ASCII letter or digit, or any byte of a
// non-ASCII character (so "Mårten" is one word).
bool word_byte(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c >= 0x80;
}

void append_utf8(std::string& out, std::uint32_t cp) {
    if (cp < 0x80) {
        out.push_back((char)cp);
    } else if (cp < 0x800) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

// UTF-16LE (no byte order mark) to UTF-8; an unpaired surrogate is U+FFFD, an
// odd last byte is dropped.
std::string utf16le_to_utf8(const char* p, std::size_t n) {
    std::string out;
    out.reserve(n / 2);
    const unsigned char* u = (const unsigned char*)p;
    for (std::size_t i = 0; i + 1 < n; i += 2) {
        std::uint32_t c = u[i] | (std::uint32_t)u[i + 1] << 8;
        if (c >= 0xD800 && c <= 0xDBFF) {
            if (i + 3 < n) {
                const std::uint32_t d = u[i + 2] | (std::uint32_t)u[i + 3] << 8;
                if (d >= 0xDC00 && d <= 0xDFFF) {
                    append_utf8(out, 0x10000 + ((c - 0xD800) << 10) + (d - 0xDC00));
                    i += 2;
                    continue;
                }
            }
            c = 0xFFFD;
        } else if (c >= 0xDC00 && c <= 0xDFFF) {
            c = 0xFFFD;
        }
        append_utf8(out, c);
    }
    return out;
}

// `s` as valid UTF-8: every byte that does not start a well-formed sequence
// (RFC 3629: no overlong forms, no surrogates, nothing past U+10FFFF) is U+FFFD.
std::string valid_utf8(const std::string& s) {
    std::string out;
    const unsigned char* u = (const unsigned char*)s.data();
    const std::size_t n = s.size();
    std::size_t i = 0;
    while (i < n) {
        const unsigned char c = u[i];
        std::size_t len = 0;
        std::uint32_t cp = 0, min = 0;
        if (c < 0x80) { out.push_back((char)c); ++i; continue; }
        if ((c & 0xE0) == 0xC0) { len = 2; cp = c & 0x1F; min = 0x80; }
        else if ((c & 0xF0) == 0xE0) { len = 3; cp = c & 0x0F; min = 0x800; }
        else if ((c & 0xF8) == 0xF0) { len = 4; cp = c & 0x07; min = 0x10000; }
        bool ok = len > 0 && i + len <= n;
        for (std::size_t k = 1; ok && k < len; ++k) {
            if ((u[i + k] & 0xC0) != 0x80) ok = false;
            else cp = cp << 6 | (u[i + k] & 0x3F);
        }
        if (ok && (cp < min || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF))) ok = false;
        if (ok) { out.append(s, i, len); i += len; }
        else { append_utf8(out, 0xFFFD); ++i; }
    }
    return out;
}

struct Needle {
    std::string text;
    const char* token;
};

bool matches_at(const std::string& s, std::size_t i, const std::string& needle) {
    if (needle.empty() || i + needle.size() > s.size()) return false;
    for (std::size_t k = 0; k < needle.size(); ++k)
        if (lower_ascii((unsigned char)s[i + k]) != lower_ascii((unsigned char)needle[k])) return false;
    return true;
}

std::string replace_all(std::string s, char from, const std::string& to) {
    std::string out;
    for (char c : s) {
        if (c == from) out += to;
        else out.push_back(c);
    }
    return out;
}

// One left-to-right pass: at each place the longest needle that is there as a
// whole word is replaced, and what replaced it is never looked at again (so a
// user named "home" does not touch "<home>").
std::string scrub_text(const std::string& text, std::vector<Needle> needles) {
    needles.erase(std::remove_if(needles.begin(), needles.end(), [](const Needle& n) { return n.text.empty(); }),
                  needles.end());
    std::stable_sort(needles.begin(), needles.end(),
                     [](const Needle& a, const Needle& b) { return a.text.size() > b.text.size(); });
    if (needles.empty()) return text;
    std::string out;
    out.reserve(text.size());
    std::size_t i = 0;
    while (i < text.size()) {
        const Needle* hit = nullptr;
        const bool after_word = i > 0 && word_byte((unsigned char)text[i - 1]);
        for (const Needle& n : needles) {
            if (!matches_at(text, i, n.text)) continue;
            if (after_word && word_byte((unsigned char)n.text.front())) continue;   // the end of a longer word
            const std::size_t end = i + n.text.size();
            if (end < text.size() && word_byte((unsigned char)text[end]) && word_byte((unsigned char)n.text.back()))
                continue;   // the start of a longer word
            hit = &n;
            break;
        }
        if (hit) {
            out += hit->token;
            i += hit->text.size();
        } else {
            out.push_back(text[i++]);
        }
    }
    return out;
}

bool ends_with_ci(const std::string& s, const std::string& suffix) {
    return s.size() >= suffix.size() && matches_at(s, s.size() - suffix.size(), suffix);
}

std::string lower(std::string s) {
    for (char& c : s) c = (char)lower_ascii((unsigned char)c);
    return s;
}

bool name_char(unsigned char c) {
    return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '.' || c == '_' ||
           c == '-';
}

// The route's own rule for a file name (receiver.py SAFE and SUFFIXES).
bool route_takes_name(const std::string& name) {
    if (name.empty() || name.size() > 96) return false;
    const unsigned char first = (unsigned char)name[0];
    if (!name_char(first) || first == '.' || first == '_' || first == '-') return false;
    for (char c : name)
        if (!name_char((unsigned char)c)) return false;
    return ends_with_ci(name, ".log.gz") || ends_with_ci(name, ".txt.gz");
}

// `name` with " -<n>" put before its last seven characters (.log.gz / .txt.gz),
// the part before cut so the whole stays within 96.
std::string numbered(const std::string& name, int n) {
    const std::string tag = "-" + std::to_string(n);
    const std::string suffix = name.substr(name.size() - 7);
    std::string stem = name.substr(0, name.size() - 7);
    if (stem.size() + tag.size() + suffix.size() > 96) stem.resize(96 - tag.size() - suffix.size());
    return stem + tag + suffix;
}

// Reads `c`: the whole file, or its last tail_bytes. A UTF-16LE file keeps its
// byte order mark in front, and its tail starts on a whole character.
bool read_candidate(const LogCandidate& c, std::string* out, std::string* line) {
    std::ifstream in(c.path, std::ios::binary);
    if (!in) { *line = "Could not read " + c.name + " -- untick it and try again."; return false; }
    in.seekg(0, std::ios::end);
    const std::streamoff end = in.tellg();
    if (end < 0) { *line = "Could not read " + c.name + " -- untick it and try again."; return false; }
    const std::uint64_t size = (std::uint64_t)end;
    char bom[2] = {0, 0};
    in.seekg(0);
    if (size >= 2) in.read(bom, 2);
    const bool utf16 = size >= 2 && std::string(bom, 2) == std::string(kUtf16Bom, 2);
    std::uint64_t start = 0;
    if (c.tail_bytes > 0 && size > c.tail_bytes) {
        start = size - c.tail_bytes;
        if (utf16 && (start % 2) != 0) ++start;
    }
    if (size - start > kMaxReadBytes) {
        *line = c.name + " is too big to send (over 64 MiB) -- untick it.";
        return false;
    }
    std::string data((std::size_t)(size - start), '\0');
    in.clear();
    in.seekg((std::streamoff)start);
    if (!data.empty()) in.read(&data[0], (std::streamsize)data.size());
    if (!in || in.gcount() != (std::streamsize)data.size()) {
        *line = "Could not read " + c.name + " -- untick it and try again.";
        return false;
    }
    *out = (utf16 && start > 0) ? std::string(kUtf16Bom, 2) + data : data;
    return true;
}

// The server's own line, safe to show: its first line, control characters
// dropped, trimmed, at most kMaxReasonBytes on a whole character.
std::string server_reason(const std::string& body) {
    std::string s = body.substr(0, body.find_first_of("\r\n"));
    s = valid_utf8(s);
    std::string out;
    for (char c : s)
        if ((unsigned char)c >= 0x20 && c != 0x7F) out.push_back(c);
    const auto b = out.find_first_not_of(' ');
    const auto e = out.find_last_not_of(' ');
    out = b == std::string::npos ? std::string() : out.substr(b, e - b + 1);
    if (out.size() > kMaxReasonBytes) {
        std::size_t cut = kMaxReasonBytes;
        while (cut > 0 && ((unsigned char)out[cut] & 0xC0) == 0x80) --cut;
        out = out.substr(0, cut) + "...";
    }
    return out;
}

bool is_code(const std::string& s) {
    static const std::string letters = "23456789ABCDEFGHJKLMNPQRSTUVWXYZ";
    if (s.size() != 13 || s[3] != '-' || s[8] != '-') return false;
    for (int i = 0; i < 3; ++i)
        if (s[i] < 'A' || s[i] > 'Z') return false;
    for (int i : {4, 5, 6, 7, 9, 10, 11, 12})
        if (letters.find(s[i]) == std::string::npos) return false;
    return true;
}

ReportAnswer refused_here(const std::string& line) {
    ReportAnswer a;
    a.line = line;
    return a;
}

#ifdef _WIN32
// `s` (UTF-8) in the ANSI code page `code_page`, or empty when that code page
// cannot hold every character of it (#59). A log written in such a code page
// stores a non-ASCII letter as other bytes than UTF-8's: cp1252's a-ring is one.
// Also empty when the code page is UTF-8 (a PC set to it): Windows refuses
// these flags there, and the form would be the UTF-8 one anyway.
std::string ansi_form(const std::string& s, unsigned code_page) {
    if (s.empty()) return s;
    const int wlen = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), nullptr, 0);
    if (wlen <= 0) return std::string();
    std::wstring w((std::size_t)wlen, L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, s.data(), (int)s.size(), &w[0], wlen) <= 0)
        return std::string();
    BOOL used_default = FALSE;
    const int alen =
        WideCharToMultiByte(code_page, WC_NO_BEST_FIT_CHARS, w.data(), wlen, nullptr, 0, nullptr, &used_default);
    if (alen <= 0 || used_default) return std::string();
    std::string out((std::size_t)alen, '\0');
    if (WideCharToMultiByte(code_page, WC_NO_BEST_FIT_CHARS, w.data(), wlen, &out[0], alen, nullptr, &used_default) !=
            alen ||
        used_default)
        return std::string();
    return out;
}
#endif

}  // namespace

// --- scrub ------------------------------------------------------------------

std::string scrub_log(const std::string& bytes, const PcIdentity& who) {
    const bool utf16 = bytes.size() >= 2 && bytes.compare(0, 2, kUtf16Bom, 2) == 0;
    const std::string text = utf16 ? utf16le_to_utf8(bytes.data() + 2, bytes.size() - 2) : bytes;

    std::vector<Needle> needles;
    std::string profile = who.profile;
    while (!profile.empty() && (profile.back() == '\\' || profile.back() == '/')) profile.pop_back();
    if (!profile.empty()) {
        const std::string back = replace_all(profile, '/', "\\");
        needles.push_back({back, kScrubProfile});
        needles.push_back({replace_all(back, '\\', "/"), kScrubProfile});
        needles.push_back({replace_all(back, '\\', "\\\\"), kScrubProfile});
    }
    needles.push_back({who.user, kScrubUser});
    for (const std::string& name : who.computer) needles.push_back({name, kScrubComputer});
#ifdef _WIN32
    // A log written in the Windows ANSI code page holds the same names as
    // different bytes; look for those too. A name the code page cannot hold is
    // skipped in that form. A form equal to the UTF-8 one is already there.
    const std::size_t utf8_needles = needles.size();
    for (std::size_t k = 0; k < utf8_needles; ++k) {
        const std::string ansi = ansi_form(needles[k].text, who.ansi_code_page);
        if (!ansi.empty() && ansi != needles[k].text) needles.push_back({ansi, needles[k].token});
    }
#endif
    return scrub_text(text, needles);
}

// --- pack -------------------------------------------------------------------

std::string report_file_name(const std::string& game_id, const LogCandidate& file) {
    std::string base;
    for (char c : file.name) base.push_back(name_char((unsigned char)c) ? c : '_');
    if (file.what == LogWhat::Crash) base = (game_id == "mewgenics" ? "mewcoop_gamecrash_" : "gamecrash_") + base;
    else if (base.empty() || !word_byte((unsigned char)base[0])) base = "log_" + base;   // must start with a letter or digit
    const std::string suffix = (ends_with_ci(base, ".log") || ends_with_ci(base, ".txt")) ? ".gz" : ".txt.gz";
    if (base.size() + suffix.size() > 96) {
        // Keep the part's own ending (.log, .txt) with the suffix: cut the middle.
        const std::size_t keep_end = suffix == ".gz" ? 4 : 0;
        const std::size_t room = 96 - suffix.size();
        base = base.substr(0, room - keep_end) + base.substr(base.size() - keep_end);
    }
    return base + suffix;
}

bool pack_report(const std::string& game_id, const std::vector<LogCandidate>& chosen, const PcIdentity& who,
                 std::vector<ReportFile>* out, std::string* line) {
    out->clear();
    if (chosen.empty()) { *line = "No files are ticked -- tick at least one."; return false; }
    if (chosen.size() > kMaxReportFiles) {
        *line = "At most " + std::to_string(kMaxReportFiles) + " files can be sent at once -- untick some.";
        return false;
    }
    std::vector<ReportFile> packed;
    std::vector<std::string> taken;
    for (const LogCandidate& c : chosen) {
        std::string data;
        if (!read_candidate(c, &data, line)) return false;
        const std::string clean = scrub_log(data, who);
        const std::vector<std::uint8_t> gz = gzip_bytes(clean);
        std::string name = report_file_name(game_id, c);
        for (int n = 2; std::find(taken.begin(), taken.end(), lower(name)) != taken.end(); ++n)
            name = numbered(report_file_name(game_id, c), n);
        taken.push_back(lower(name));
        packed.push_back({name, std::string(gz.begin(), gz.end())});
    }
    *out = std::move(packed);
    return true;
}

// --- send -------------------------------------------------------------------

std::string fold_note(const std::string& note) {
    const std::string s = valid_utf8(note);
    std::string out;
    bool space = false;
    for (char ch : s) {
        const unsigned char c = (unsigned char)ch;
        // Python's str.split() whitespace in ASCII, \x1c-\x1f among it; then,
        // as the route does after folding, the control characters dropped.
        if (c == ' ' || (c >= 0x09 && c <= 0x0D) || (c >= 0x1C && c <= 0x1F)) { space = true; continue; }
        if (space && !out.empty()) out.push_back(' ');
        space = false;
        out.push_back(ch);
    }
    std::string kept;
    for (char ch : out)
        if ((unsigned char)ch >= 0x20 && ch != 0x7F) kept.push_back(ch);
    return kept;
}

std::size_t utf8_chars(const std::string& s) {
    std::size_t n = 0;
    for (char c : s)
        if (((unsigned char)c & 0xC0) != 0x80) ++n;
    return n;
}

std::string url_encode(const std::string& s) {
    static const char hex[] = "0123456789ABCDEF";
    std::string out;
    for (char ch : s) {
        const unsigned char c = (unsigned char)ch;
        if ((c >= '0' && c <= '9') || (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || c == '-' || c == '.' ||
            c == '_' || c == '~') {
            out.push_back(ch);
        } else {
            out.push_back('%');
            out.push_back(hex[c >> 4]);
            out.push_back(hex[c & 15]);
        }
    }
    return out;
}

ReportAnswer send_report(Net& net, const std::string& upload_url, const std::string& game_id,
                         const std::vector<ReportFile>& files, const std::string& note) {
    if (files.empty()) return refused_here("No files are ticked -- tick at least one.");
    if (files.size() > kMaxReportFiles)
        return refused_here("At most " + std::to_string(kMaxReportFiles) + " files can be sent at once -- untick some.");
    std::uint64_t total = 0;
    std::string x_files;
    for (const ReportFile& f : files) {
        if (!route_takes_name(f.name) || f.gz.empty())
            return refused_here("Could not pack " + f.name + " for the log server -- tell us on Discord.");
        total += f.gz.size();
        if (!x_files.empty()) x_files += ",";
        x_files += f.name + ":" + std::to_string(f.gz.size());
    }
    if (total > kMaxReportBytes)
        return refused_here("The logs are too big to send (" + std::to_string((total + (1 << 20) - 1) >> 20) +
                            " MiB packed, at most 30) -- untick some.");
    const std::string folded = fold_note(note);
    if (utf8_chars(folded) > kMaxReportNote)
        return refused_here("The note is too long (" + std::to_string(utf8_chars(folded)) + " characters, at most " +
                            std::to_string(kMaxReportNote) + ") -- shorten it.");

    Headers headers = {{"X-Game", game_id}, {"X-Files", x_files}};
    if (!folded.empty()) headers.push_back({"X-Note", url_encode(folded)});
    headers.push_back({"Content-Type", "application/octet-stream"});
    std::string body;
    body.reserve((std::size_t)total);
    for (const ReportFile& f : files) body += f.gz;

    std::string answer;
    ReportAnswer a;
    a.posted = true;
    a.status = net.post(upload_url, headers, body, [&](const char* p, std::size_t n) {
        answer.append(p, std::min(n, kMaxAnswerBytes - answer.size()));
        return answer.size() < kMaxAnswerBytes;
    });

    const std::string reason = server_reason(answer);
    const std::string said = reason.empty() ? "it did not say why" : reason;
    switch (a.status) {
    case 200: {
        const nlohmann::json j = nlohmann::json::parse(answer, nullptr, false);
        if (j.is_object() && j.contains("code") && j["code"].is_string() && is_code(j["code"].get<std::string>())) {
            a.sent = true;
            a.code = j["code"].get<std::string>();
            a.line = "Sent. Your code is " + a.code + " -- put it in your bug report.";
        } else {
            a.line = "The log server took the upload but sent back no code -- tell us on Discord.";
        }
        break;
    }
    case 0: {
        const std::string host = url_host(upload_url);
        a.line = "Could not reach " + (host.empty() ? std::string("the log server") : host) +
                 " -- check the connection and try again.";
        break;
    }
    case 400: a.line = "The log server refused the upload: " + said; break;
    case 408: a.line = "The connection was too slow and the log server gave up -- try again."; break;
    case 413: a.line = "The logs are too big for the log server: " + said; break;
    case 429: a.line = "Too many uploads from this connection for now: " + said; break;
    case 503: a.line = "The log server is busy -- try again in a minute."; break;
    case 507: a.line = "The log server could not store the upload: " + said + " -- tell us on Discord."; break;
    default:
        a.line = "The log server answered HTTP " + std::to_string(a.status) + " -- tell us on Discord.";
        break;
    }
    return a;
}

// --- this PC ----------------------------------------------------------------

#ifdef _WIN32

namespace {

std::string narrow(const wchar_t* w, int n) {
    if (n <= 0) return std::string();
    const int len = WideCharToMultiByte(CP_UTF8, 0, w, n, nullptr, 0, nullptr, nullptr);
    std::string s(len, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w, n, &s[0], len, nullptr, nullptr);
    return s;
}

std::string env_utf8(const wchar_t* name) {
    wchar_t buf[1024];
    const DWORD n = GetEnvironmentVariableW(name, buf, 1024);
    return (n == 0 || n >= 1024) ? std::string() : narrow(buf, (int)n);
}

std::string computer_name(COMPUTER_NAME_FORMAT format) {
    wchar_t buf[256];
    DWORD n = 256;
    return GetComputerNameExW(format, buf, &n) ? narrow(buf, (int)n) : std::string();
}

}  // namespace

PcIdentity this_pc_identity() {
    PcIdentity who;
    who.profile = env_utf8(L"USERPROFILE");
    who.user = env_utf8(L"USERNAME");
    for (COMPUTER_NAME_FORMAT f : {ComputerNameNetBIOS, ComputerNameDnsHostname}) {
        const std::string name = computer_name(f);
        if (!name.empty() && std::find(who.computer.begin(), who.computer.end(), name) == who.computer.end())
            who.computer.push_back(name);
    }
    return who;
}

#endif  // _WIN32

}  // namespace ffb
