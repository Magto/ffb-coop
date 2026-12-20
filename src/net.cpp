// net.cpp -- see net.h. Ported from Magto/mewgenics-coop loader/mewcoop_update.cpp
// (MIT, Copyright (c) 2026 SanTertrust; Copyright (c) 2026 Martin Strålenhielm for
// the Mewgenics Coop fork); the sha256 here is new, written from FIPS 180-4.
#include "net.h"

#include "channel.h"

#include <cstring>
#include <filesystem>
#include <fstream>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#include <winhttp.h>
#pragma comment(lib, "winhttp.lib")
#endif

namespace ffb {

// --- sha256 -----------------------------------------------------------------

namespace {

const std::uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2,
};

inline std::uint32_t rotr(std::uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }

int hex_value(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

}  // namespace

Sha256::Sha256() {
    const std::uint32_t init[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a,
                                   0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    std::memcpy(h_, init, sizeof(h_));
}

void Sha256::block(const unsigned char* p) {
    std::uint32_t w[64];
    for (int i = 0; i < 16; ++i)
        w[i] = (std::uint32_t)p[i * 4] << 24 | (std::uint32_t)p[i * 4 + 1] << 16 |
               (std::uint32_t)p[i * 4 + 2] << 8 | (std::uint32_t)p[i * 4 + 3];
    for (int i = 16; i < 64; ++i) {
        const std::uint32_t s0 = rotr(w[i - 15], 7) ^ rotr(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const std::uint32_t s1 = rotr(w[i - 2], 17) ^ rotr(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    std::uint32_t a = h_[0], b = h_[1], c = h_[2], d = h_[3], e = h_[4], f = h_[5], g = h_[6], h = h_[7];
    for (int i = 0; i < 64; ++i) {
        const std::uint32_t t1 = h + (rotr(e, 6) ^ rotr(e, 11) ^ rotr(e, 25)) + ((e & f) ^ (~e & g)) + kK[i] + w[i];
        const std::uint32_t t2 = (rotr(a, 2) ^ rotr(a, 13) ^ rotr(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    h_[0] += a; h_[1] += b; h_[2] += c; h_[3] += d; h_[4] += e; h_[5] += f; h_[6] += g; h_[7] += h;
}

void Sha256::feed(const void* data, std::size_t n) {
    const unsigned char* p = static_cast<const unsigned char*>(data);
    total_ += n;
    while (n > 0) {
        const std::size_t take = (64 - buf_len_ < n) ? 64 - buf_len_ : n;
        std::memcpy(buf_ + buf_len_, p, take);
        buf_len_ += take; p += take; n -= take;
        if (buf_len_ == 64) { block(buf_); buf_len_ = 0; }
    }
}

std::string Sha256::finish_hex() {
    const std::uint64_t bits = total_ * 8;
    const unsigned char one = 0x80, zero = 0;
    feed(&one, 1);
    while (buf_len_ != 56) feed(&zero, 1);
    unsigned char len[8];
    for (int i = 0; i < 8; ++i) len[i] = (unsigned char)(bits >> (56 - 8 * i));
    feed(len, 8);
    static const char digits[] = "0123456789abcdef";
    std::string hex;
    for (std::uint32_t v : h_)
        for (int shift = 28; shift >= 0; shift -= 4) hex += digits[(v >> shift) & 0xf];
    return hex;
}

std::string sha256_hex(const void* data, std::size_t n) {
    Sha256 s;
    s.feed(data, n);
    return s.finish_hex();
}

bool sha256_file(const std::string& path, std::string* hex, std::uint64_t* size) {
    std::error_code ec;
    const std::filesystem::path p = std::filesystem::u8path(path);
    if (!std::filesystem::is_regular_file(p, ec)) return false;
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    Sha256 s;
    std::vector<char> buf(1 << 20);
    std::uint64_t total = 0;
    while (in.read(buf.data(), (std::streamsize)buf.size()) || in.gcount() > 0) {
        s.feed(buf.data(), (std::size_t)in.gcount());
        total += (std::uint64_t)in.gcount();
        if (!in) break;
    }
    if (in.bad()) return false;
    *hex  = s.finish_hex();
    *size = total;
    return true;
}

bool is_sha256_hex(const std::string& s) {
    if (s.size() != 64) return false;
    for (char c : s)
        if (hex_value(c) < 0) return false;
    return true;
}

bool same_sha256(const std::string& a, const std::string& b) {
    if (!is_sha256_hex(a) || !is_sha256_hex(b)) return false;
    for (std::size_t i = 0; i < 64; ++i)
        if (hex_value(a[i]) != hex_value(b[i])) return false;
    return true;
}

// --- HTTP -------------------------------------------------------------------

int get_body(Net& net, const std::string& url, std::string* body) {
    body->clear();
    return net.get_restartable(
        url, [body](const char* p, std::size_t n) { body->append(p, n); return true; },
        [body] { body->clear(); return true; });
}

// --- ffbcoop.com, then dl.ffbcoop.com (#35, #64) ---------------------------

namespace {

// The last path segment of `url`, its %XX decoded, for the log: "FFB Co-op.exe".
std::string file_name(const std::string& url) {
    const std::string path = url.substr(0, url.find_first_of("?#"));
    const std::string seg  = path.substr(path.rfind('/') + 1);
    std::string out;
    for (std::size_t i = 0; i < seg.size(); ++i) {
        if (seg[i] == '%' && i + 2 < seg.size() && hex_value(seg[i + 1]) >= 0 && hex_value(seg[i + 2]) >= 0) {
            out += (char)(hex_value(seg[i + 1]) * 16 + hex_value(seg[i + 2]));
            i += 2;
        } else {
            out += seg[i];
        }
    }
    return out.empty() ? url : out;
}

}  // namespace

int MirrorNet::get(const std::string& url, const Sink& sink) { return fetch(url, sink, nullptr); }

int MirrorNet::get_restartable(const std::string& url, const Sink& sink, const Restart& restart) {
    return fetch(url, sink, restart ? &restart : nullptr);
}

int MirrorNet::fetch(const std::string& url, const Sink& sink, const Restart* restart) {
    const std::string last = mirror_urls(url).back();
    const std::string name = file_name(url);
    int  status    = 0;
    bool delivered = false;   // the sink holds bytes from a broken transfer
    const std::string served = first_answer(
        url,
        [&](const std::string& u) {
            // A host that stalled once this start is not asked again while
            // another is left: a throttled line costs its wait once, not once
            // per file.
            if (u != last && stalled_.count(url_host(u))) return false;
            status = inner_.get(u, [&](const char* p, std::size_t n) {
                delivered = true;
                return sink(p, n);
            });
            if (status != 0) return true;
            if (delivered) {
                // Bytes the receiver cannot take back: no other host is tried.
                if (!restart || !(*restart)()) return true;
                delivered = false;
            }
            return false;
        },
        [&](const std::string& host, const std::string& next) {
            if (stalled_.insert(host).second && log_)
                log_("[!] " + host + " stalled on " + name + " -- fetching it from " + next);
        });
    if (status != 0 && log_) {
        const std::string host = url_host(served);
        log_("[*] " + name + " from " + (host.empty() ? served : host) +
             (status == 200 ? std::string() : " (HTTP " + std::to_string(status) + ")"));
    }
    return status;
}

int MirrorNet::post(const std::string& url, const Headers& headers, const std::string& body, const Sink& sink) {
    return inner_.post(url, headers, body, sink);
}

#ifdef _WIN32

namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

}  // namespace

WinHttpNet::WinHttpNet(const wchar_t* user_agent, unsigned receive_timeout_ms)
    : timeout_ms_(receive_timeout_ms) {
    session_ = WinHttpOpen(user_agent, WINHTTP_ACCESS_TYPE_DEFAULT_PROXY, WINHTTP_NO_PROXY_NAME,
                           WINHTTP_NO_PROXY_BYPASS, 0);
}

WinHttpNet::~WinHttpNet() {
    if (session_) WinHttpCloseHandle(session_);
}

int WinHttpNet::get(const std::string& url_utf8, const Sink& sink) {
    if (!session_) return 0;
    const std::wstring url = widen(url_utf8);

    // Null buffers with length -1: WinHttpCrackUrl points into `url` instead of
    // copying, so no fixed-size host or path buffer can truncate.
    URL_COMPONENTS uc = {sizeof(uc)};
    uc.dwSchemeLength = uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return 0;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && uc.nScheme != INTERNET_SCHEME_HTTP) return 0;
    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    if (host.empty()) return 0;
    if (path.empty()) path = L"/";

    HINTERNET conn = WinHttpConnect(session_, host.c_str(), uc.nPort, 0);
    if (!conn) return 0;
    HINTERNET req = WinHttpOpenRequest(conn, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!req) { WinHttpCloseHandle(conn); return 0; }
    // 3 s to resolve and connect: the host either answers at once or is not there.
    // Then kStallMs for the answer and for each read: a host that sends nothing
    // for that long has stalled, and the read fails as status 0 (#64).
    WinHttpSetTimeouts(req, 3000, 3000, (int)kStallMs, (int)kStallMs);

    // The dev login (#26), for a URL under the dev channel's prefix only. Never
    // followed through a redirect: the header would go wherever it points.
    const std::wstring login = widen(process_login_header(url_utf8));
    if (!login.empty()) {
        DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never));
    }

    DWORD status = 0;
    if (!WinHttpSendRequest(req, login.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : login.c_str(),
                            login.empty() ? 0 : (DWORD)-1L, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) ||
        !WinHttpReceiveResponse(req, nullptr)) {
        WinHttpCloseHandle(req); WinHttpCloseHandle(conn);
        return 0;
    }
    DWORD sz = sizeof(status);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
    if (status == 200) {
        std::vector<char> buf(64 * 1024);
        for (;;) {
            DWORD n = 0;
            if (!WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &n)) { status = 0; break; }
            if (n == 0) break;
            if (!sink(buf.data(), n)) break;
        }
    }
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    return (int)status;
}

int WinHttpNet::post(const std::string& url_utf8, const Headers& headers, const std::string& body, const Sink& sink) {
    if (!session_) return 0;
    if (body.size() > 0xFFFFFFFEu) return 0;   // WinHTTP's lengths are 32-bit
    const std::wstring url = widen(url_utf8);
    URL_COMPONENTS uc = {sizeof(uc)};
    uc.dwSchemeLength = uc.dwHostNameLength = uc.dwUrlPathLength = uc.dwExtraInfoLength = (DWORD)-1;
    if (!WinHttpCrackUrl(url.c_str(), 0, 0, &uc)) return 0;
    if (uc.nScheme != INTERNET_SCHEME_HTTPS && uc.nScheme != INTERNET_SCHEME_HTTP) return 0;
    const std::wstring host(uc.lpszHostName, uc.dwHostNameLength);
    std::wstring path(uc.lpszUrlPath, uc.dwUrlPathLength);
    path.append(uc.lpszExtraInfo, uc.dwExtraInfoLength);
    if (host.empty()) return 0;
    if (path.empty()) path = L"/";

    HINTERNET conn = WinHttpConnect(session_, host.c_str(), uc.nPort, 0);
    if (!conn) return 0;
    HINTERNET req = WinHttpOpenRequest(conn, L"POST", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                       WINHTTP_DEFAULT_ACCEPT_TYPES,
                                       uc.nScheme == INTERNET_SCHEME_HTTPS ? WINHTTP_FLAG_SECURE : 0);
    if (!req) { WinHttpCloseHandle(conn); return 0; }
    // 3 s to resolve and connect, as get; each send and each read of the answer
    // may take the receive timeout, so a 30 MB upload on a slow line still goes.
    WinHttpSetTimeouts(req, 3000, 3000, (int)timeout_ms_, (int)timeout_ms_);
    // A redirect would send the files somewhere the caller did not name.
    DWORD never = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
    WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &never, sizeof(never));

    // The headers as one block; WinHTTP adds Content-Length from the length
    // given below, and sends no Expect and no chunked encoding.
    std::wstring head;
    for (const auto& h : headers) head += widen(h.first) + L": " + widen(h.second) + L"\r\n";

    DWORD status = 0;
    const DWORD len = (DWORD)body.size();
    if (!WinHttpSendRequest(req, head.empty() ? WINHTTP_NO_ADDITIONAL_HEADERS : head.c_str(),
                            head.empty() ? 0 : (DWORD)-1L,
                            len ? (LPVOID)body.data() : WINHTTP_NO_REQUEST_DATA, len, len, 0) ||
        !WinHttpReceiveResponse(req, nullptr)) {
        WinHttpCloseHandle(req); WinHttpCloseHandle(conn);
        return 0;
    }
    DWORD sz = sizeof(status);
    WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER,
                        WINHTTP_HEADER_NAME_BY_INDEX, &status, &sz, WINHTTP_NO_HEADER_INDEX);
    // The answer is one line or a small JSON object, read whatever the status.
    // A read that fails after the status came keeps the status: the server has
    // answered, and a refusal's connection is closed after its line.
    std::vector<char> buf(16 * 1024);
    for (;;) {
        DWORD n = 0;
        if (!WinHttpReadData(req, buf.data(), (DWORD)buf.size(), &n)) break;
        if (n == 0) break;
        if (!sink(buf.data(), n)) break;
    }
    WinHttpCloseHandle(req);
    WinHttpCloseHandle(conn);
    return (int)status;
}

#endif  // _WIN32

}  // namespace ffb
