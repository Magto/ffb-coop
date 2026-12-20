// test_winhttp_stall.cpp -- the real WinHttpNet against a server on 127.0.0.1
// that stops sending (#64): "no data for 15 s at any point of a file, before the
// first byte or mid-transfer" is a stall, status 0, which is what sends MirrorNet
// to the mirror (tests/test_mirror.cpp proves that half over a fake). A transfer
// that keeps moving is never cut, however long the whole takes.
//
// The 15 s is Martin's number (Decision on #64, Ledung question #2886), not one
// read from a run; the bounds allow WinHTTP's own slack. Takes about a minute.
#include "channel.h"
#include "net.h"
#include "ffb_test.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <chrono>
#include <string>
#include <thread>

#pragma comment(lib, "ws2_32.lib")

using namespace ffb;

namespace {

// One connection on 127.0.0.1: reads the request, sends `head`, then each of
// `drip` one byte every `drip_ms`, then waits (up to 30 s) for the client to
// hang up before closing -- so nothing more arrives unless the test sends it.
class Server {
public:
    Server(std::string head, std::string drip = std::string(), int drip_ms = 0)
        : head_(std::move(head)), drip_(std::move(drip)), drip_ms_(drip_ms) {
        listen_ = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        sockaddr_in a = {};
        a.sin_family      = AF_INET;
        a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
        a.sin_port        = 0;
        bind(listen_, (sockaddr*)&a, sizeof(a));
        int len = sizeof(a);
        getsockname(listen_, (sockaddr*)&a, &len);
        port_ = ntohs(a.sin_port);
        listen(listen_, 1);
        thread_ = std::thread([this] { serve(); });
    }
    ~Server() {
        thread_.join();
        closesocket(listen_);
    }
    std::string url() const { return "http://127.0.0.1:" + std::to_string(port_) + "/file.bin"; }

private:
    void serve() {
        SOCKET c = accept(listen_, nullptr, nullptr);
        if (c == INVALID_SOCKET) return;
        DWORD wait = 30000;
        setsockopt(c, SOL_SOCKET, SO_RCVTIMEO, (const char*)&wait, sizeof(wait));
        std::string req;
        char buf[4096];
        while (req.find("\r\n\r\n") == std::string::npos) {
            const int n = recv(c, buf, sizeof(buf), 0);
            if (n <= 0) { closesocket(c); return; }
            req.append(buf, n);
        }
        if (!head_.empty()) send(c, head_.data(), (int)head_.size(), 0);
        for (char b : drip_) {
            Sleep(drip_ms_);
            send(c, &b, 1, 0);
        }
        while (recv(c, buf, sizeof(buf), 0) > 0) {}   // until the client hangs up, or 30 s
        closesocket(c);
    }

    std::string head_, drip_;
    int         drip_ms_;
    SOCKET      listen_ = INVALID_SOCKET;
    int         port_   = 0;
    std::thread thread_;
};

struct Result {
    int         status;
    std::string body;
    long long   ms;
};

Result fetch(const std::string& url) {
    WinHttpNet net(L"FFBCoopTest/1");
    Result r{0, std::string(), 0};
    const auto t0 = std::chrono::steady_clock::now();
    r.status = net.get(url, [&](const char* p, std::size_t n) { r.body.append(p, n); return true; });
    r.ms = (long long)std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    std::printf("  status %d, %zu bytes, %lld ms\n", r.status, r.body.size(), r.ms);
    return r;
}

bool about_15s(long long ms) { return ms >= 14000 && ms < 20000; }

}  // namespace

int main() {
    WSADATA wsa;
    WSAStartup(MAKEWORD(2, 2), &wsa);

    CHECK(kStallMs == 15000);

    std::printf("control: a server that answers at once -- 200, the whole body, no wait\n");
    {
        Server s("HTTP/1.1 200 OK\r\nContent-Length: 5\r\nConnection: close\r\n\r\nhello");
        const Result r = fetch(s.url());
        CHECK(r.status == 200);
        CHECK(r.body == "hello");
        CHECK(r.ms < 5000);
    }

    std::printf("no data before the first byte: status 0 after about 15 s\n");
    {
        Server s("");
        const Result r = fetch(s.url());
        CHECK(r.status == 0);
        CHECK(r.body.empty());
        CHECK(about_15s(r.ms));
    }

    std::printf("no data mid-transfer: the bytes so far, then status 0 after about 15 s\n");
    {
        Server s("HTTP/1.1 200 OK\r\nContent-Length: 1000\r\nConnection: close\r\n\r\n" + std::string(100, 'a'));
        const Result r = fetch(s.url());
        CHECK(r.status == 0);
        CHECK(r.body == std::string(100, 'a'));
        CHECK(about_15s(r.ms));
    }

    std::printf("a transfer that keeps moving (a byte every 6 s, 18 s in all) is not a stall\n");
    {
        Server s("HTTP/1.1 200 OK\r\nContent-Length: 3\r\nConnection: close\r\n\r\n", "abc", 6000);
        const Result r = fetch(s.url());
        CHECK(r.status == 200);
        CHECK(r.body == "abc");
        CHECK(r.ms >= 17000);
    }

    WSACleanup();
    return ffb_test_result();
}
