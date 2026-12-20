// net.h -- sha256 and HTTP GET, the two things every download in FFB Co-op.exe
// needs: the package update (#4) and the self-update (#5); and one HTTP POST,
// the bug report's upload (#50, src/report.h).
//
// The network sits behind the Net interface so the update code can be tested
// with no network: a test hands it a fake that serves bytes from memory. The
// real one, WinHttpNet, exists on Windows only.
//
// Ported from Magto/mewgenics-coop loader/mewcoop_update.cpp (MIT, Copyright (c)
// 2026 SanTertrust; Copyright (c) 2026 Martin Strålenhielm for the Mewgenics Coop
// fork). What changed: the sha256 is a portable implementation instead of BCrypt,
// so the unit tests also run off Windows, and the GET streams into a callback
// instead of a file, so the caller decides where the bytes go and checks them.
#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace ffb {

// --- sha256 (FIPS 180-4) ----------------------------------------------------
//
// The hash is what stands between the manifest and arbitrary bytes landing in
// the package folder, so a download is hashed as its bytes arrive -- never on a
// second read of the file, which could see a different file.
class Sha256 {
public:
    Sha256();
    void feed(const void* data, std::size_t n);
    // -> 64 lowercase hex digits. Call once; the object is spent afterwards.
    std::string finish_hex();

private:
    void block(const unsigned char* p);
    std::uint32_t h_[8];
    unsigned char buf_[64];
    std::size_t   buf_len_ = 0;
    std::uint64_t total_   = 0;
};

std::string sha256_hex(const void* data, std::size_t n);
inline std::string sha256_hex(const std::string& s) { return sha256_hex(s.data(), s.size()); }

// sha256 of a file on disk. -> false when it cannot be read (missing, locked,
// a directory). `path` is UTF-8.
bool sha256_file(const std::string& path, std::string* hex, std::uint64_t* size);

// True when `s` is exactly 64 hex digits, either case.
bool is_sha256_hex(const std::string& s);
// Two sha256 hex strings are the same hash; the spec compares without regard to case.
bool same_sha256(const std::string& a, const std::string& b);

// --- HTTP -------------------------------------------------------------------

// Receives the body as it arrives. Return false to stop the transfer (the
// caller has seen too many bytes, or could not write them).
using Sink = std::function<bool(const char* data, std::size_t n)>;

// Called before a body is delivered again from its start, from another host:
// the receiver forgets every byte it was given so far. Return false when it
// cannot; then nothing more is tried.
using Restart = std::function<bool()>;

// Request headers, (name, value), in the order they are sent.
using Headers = std::vector<std::pair<std::string, std::string>>;

class Net {
public:
    virtual ~Net() = default;
    // One GET of `url` (UTF-8). The body goes to `sink` only on HTTP 200.
    // -> the HTTP status, or 0 for a transport failure (no network, no host,
    // TLS, a read that timed out). A sink that stops the transfer does not
    // change the status; the caller knows why it stopped.
    virtual int get(const std::string& url, const Sink& sink) = 0;
    // get(), for a receiver that can start over: a Net that tries another host
    // after a transfer broke halfway (MirrorNet) calls `restart` first, then
    // delivers the whole body again. Any other Net is get() and never calls it.
    virtual int get_restartable(const std::string& url, const Sink& sink, const Restart& restart) {
        (void)restart;
        return get(url, sink);
    }
    // One POST of `body` to `url` (UTF-8) with `headers` and a Content-Length,
    // sent once: never retried, and no redirect followed. The answer's body goes
    // to `sink` whatever the status, so a refusal's reason reaches the caller.
    // -> the HTTP status, or 0 for a transport failure, as get. A Net that
    // cannot post (the tests' fakes for the update) answers 0.
    virtual int post(const std::string& url, const Headers& headers, const std::string& body, const Sink& sink) {
        (void)url; (void)headers; (void)body; (void)sink;
        return 0;
    }
};

// A GET into memory, restartable (the body is cleared). -> the HTTP status, as Net::get.
int get_body(Net& net, const std::string& url, std::string* body);

// --- ffbcoop.com, then dl.ffbcoop.com (#35, #64, src/channel.h) ---------------

// A Net that fetches every URL through first_answer(): its ffbcoop.com form,
// then -- after a transport failure (status 0: a stall of kStallMs, no answer,
// before the first byte or mid-transfer) -- the same file on the mirror, when
// the mirror serves it. A body that broke halfway is fetched again only through
// get_restartable(), after the receiver's restart; through get() it is not, so
// no receiver is ever given a body twice without knowing. A host that stalled
// is not asked again for the rest of this start while the mirror serves the
// file. `log` gets one line per file naming the host it came from
// ("[*] games.json from ffbcoop.com"), and one each time a host stalls
// ("[!] ffbcoop.com stalled on games.json -- fetching it from dl.ffbcoop.com").
class MirrorNet : public Net {
public:
    using Log = std::function<void(const std::string& line)>;
    MirrorNet(Net& inner, Log log) : inner_(inner), log_(std::move(log)) {}
    int get(const std::string& url, const Sink& sink) override;
    int get_restartable(const std::string& url, const Sink& sink, const Restart& restart) override;
    // Straight to the inner Net, once, to `url` as given: an upload is never
    // sent twice, so there is no second host to try.
    int post(const std::string& url, const Headers& headers, const std::string& body, const Sink& sink) override;

private:
    int fetch(const std::string& url, const Sink& sink, const Restart* restart);
    Net&        inner_;
    Log         log_;
    std::set<std::string> stalled_;   // hosts that stalled or did not answer this start
};

#ifdef _WIN32
// WinHTTP, the system proxy, https and http. A GET's wait for the answer and
// each of its reads may take kStallMs (src/channel.h), not the whole transfer,
// so a 45 MB file on a slow line still finishes and a stalled one fails as
// status 0. `receive_timeout_ms` bounds a POST's sends and reads the same way.
class WinHttpNet : public Net {
public:
    explicit WinHttpNet(const wchar_t* user_agent, unsigned receive_timeout_ms = 30000);
    ~WinHttpNet() override;
    int get(const std::string& url, const Sink& sink) override;
    int post(const std::string& url, const Headers& headers, const std::string& body, const Sink& sink) override;

private:
    void*    session_ = nullptr;   // HINTERNET
    unsigned timeout_ms_;
};
#endif

}  // namespace ffb
