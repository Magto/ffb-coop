// app_win.cpp -- the Windows AppIo: WinHTTP for games.json and the package,
// the self-update's own Windows side, CreateProcess for the package launcher,
// and the console for lines and the key press. See app.h. The dev exe (#26)
// also hands the dev channel's shared password, built in, to both downloaders.
#include "app.h"
#include "child_env.h"
#include "ffb_version.h"
#ifdef FFB_DEV_CHANNEL
// In the build tree only, written by cmake/dev_password.cmake; never committed.
#include "ffb_dev_password.h"
#endif

#include <windows.h>
#include <conio.h>
#include <shlobj.h>

#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

namespace ffb {
namespace {

std::wstring widen(const std::string& s) {
    if (s.empty()) return std::wstring();
    const int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w((size_t)n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), &w[0], n);
    return w;
}

std::string narrow(const std::wstring& w) {
    if (w.empty()) return std::string();
    const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), &s[0], n, nullptr, nullptr);
    return s;
}

bool is_console(DWORD which) {
    DWORD mode = 0;
    return GetConsoleMode(GetStdHandle(which), &mode) != 0;
}

// FFB_COOP_OFFLINE=1 -- for the exe's own ctest checks only: every fetch fails
// as if there were no network, so a test can never reach the server, and with
// no games.json there is no self-update of the build either.
bool offline_for_tests() {
    wchar_t flag[8] = {};
    return GetEnvironmentVariableW(L"FFB_COOP_OFFLINE", flag, 8) > 0 && flag[0] == L'1';
}

// A known folder's path, or empty when Windows has none for this user.
std::filesystem::path known_folder(REFKNOWNFOLDERID id) {
    PWSTR p = nullptr;
    std::filesystem::path out;
    if (SUCCEEDED(SHGetKnownFolderPath(id, KF_FLAG_DEFAULT, nullptr, &p)) && p) out = p;
    CoTaskMemFree(p);
    return out;
}

class NoNet : public Net {
public:
    int get(const std::string&, const Sink&) override { return 0; }
};

class WindowsAppIo : public AppIo {
public:
    WindowsAppIo()
        : net_(L"FFBCoop/1"), offline_(offline_for_tests()),
          mirror_(offline_ ? static_cast<Net&>(no_net_) : net_, [](const std::string& line) {
              std::printf("%s\n", line.c_str());
              std::fflush(stdout);
          }) {}

    // ffbcoop.com first, the mirror dl.ffbcoop.com when it stalls (#64, src/net.h).
    Net& net() override { return mirror_; }
    SelfUpdateIo& self_update_io() override { return windows_self_update_io(); }

    bool start_process(const std::string& exe, const std::string& cmdline,
                       const std::string& workdir, std::uint64_t steam_appid,
                       std::string* why) override {
        const std::wstring wexe = widen(exe), wdir = widen(workdir);
        std::wstring wcmd = widen(cmdline);
        std::vector<wchar_t> mutable_cmd(wcmd.begin(), wcmd.end());
        mutable_cmd.push_back(0);

        // SteamAppId for a genuine Steam copy (#28); with no id the launcher
        // inherits this process's environment as before.
        std::wstring env;
        if (steam_appid > 0) {
            wchar_t* own = GetEnvironmentStringsW();
            env = environment_block(child_environment(environment_strings(own), steam_appid));
            if (own) FreeEnvironmentStringsW(own);
        }

        // No new console: the package launcher writes into the window the
        // player is already looking at, and keeps it open after this exits.
        STARTUPINFOW        si = {sizeof(si)};
        PROCESS_INFORMATION pi = {};
        if (!CreateProcessW(wexe.c_str(), mutable_cmd.data(), nullptr, nullptr, FALSE,
                            env.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT,
                            env.empty() ? nullptr : &env[0], wdir.c_str(), &si, &pi)) {
            start_error_ = GetLastError();
            *why = "error " + std::to_string(start_error_);
            return false;
        }
        start_error_ = 0;
        CloseHandle(pi.hThread);
        CloseHandle(pi.hProcess);
        return true;
    }

    unsigned long start_error() override { return start_error_; }

    void wait_key() override {
        std::fflush(stdout);
        std::fflush(stderr);
        // Only a player at a console can press a key. With stdin or stdout
        // redirected (ctest, a script) nobody is looking, and waiting would hang.
        if (!is_console(STD_INPUT_HANDLE) || !is_console(STD_OUTPUT_HANDLE)) return;
        FlushConsoleInputBuffer(GetStdHandle(STD_INPUT_HANDLE));
        _getch();
    }

    // Flushed per line, so stdout and stderr keep their order in a pipe too.
    void out(const std::string& line) override {
        std::printf("%s\n", line.c_str());
        std::fflush(stdout);
    }
    void err(const std::string& line) override {
        std::fflush(stdout);
        std::fprintf(stderr, "%s\n", line.c_str());
        std::fflush(stderr);
    }

    // --- the Report a bug screen (#51) ---

    // At a console, ReadConsoleW, so any character the player types arrives
    // as itself whatever the code page; from a pipe or a file, the bytes as
    // they are, taken as UTF-8.
    bool read_line(std::string* line) override {
        std::fflush(stdout);
        line->clear();
        if (is_console(STD_INPUT_HANDLE)) {
            std::wstring w;
            wchar_t buf[512];
            for (;;) {
                DWORD got = 0;
                if (!ReadConsoleW(GetStdHandle(STD_INPUT_HANDLE), buf, 512, &got, nullptr) || got == 0)
                    return false;
                w.append(buf, got);
                if (w.back() == L'\n') break;
            }
            while (!w.empty() && (w.back() == L'\n' || w.back() == L'\r')) w.pop_back();
            *line = narrow(w);
            return true;
        }
        int c;
        bool any = false;
        while ((c = std::getchar()) != EOF) {
            any = true;
            if (c == '\n') break;
            *line += static_cast<char>(c);
        }
        if (!line->empty() && line->back() == '\r') line->pop_back();
        return any;
    }

    void prompt(const std::string& text) override {
        std::printf("%s", text.c_str());
        std::fflush(stdout);
    }

    // CF_UNICODETEXT, through a message-only window of our own: the clipboard
    // wants an owner window, and a console program has none.
    bool set_clipboard(const std::string& text) override {
        const std::wstring w = widen(text);
        HWND owner = CreateWindowExW(0, L"STATIC", L"", 0, 0, 0, 0, 0, HWND_MESSAGE, nullptr, nullptr, nullptr);
        bool ok = false;
        if (OpenClipboard(owner)) {
            if (EmptyClipboard()) {
                const SIZE_T bytes = (w.size() + 1) * sizeof(wchar_t);
                HGLOBAL h = GlobalAlloc(GMEM_MOVEABLE, bytes);
                if (h) {
                    if (void* p = GlobalLock(h)) {
                        std::memcpy(p, w.c_str(), bytes);
                        GlobalUnlock(h);
                        ok = SetClipboardData(CF_UNICODETEXT, h) != nullptr;
                    }
                    if (!ok) GlobalFree(h);   // the clipboard owns it only once set
                }
            }
            CloseClipboard();
        }
        if (owner) DestroyWindow(owner);
        return ok;
    }

    KnownFolders known_folders() override {
        KnownFolders k;
        k.appdata      = known_folder(FOLDERID_RoamingAppData);
        k.localappdata = known_folder(FOLDERID_LocalAppData);
        k.locallow     = known_folder(FOLDERID_LocalAppDataLow);
        k.programdata  = known_folder(FOLDERID_ProgramData);
        return k;
    }

    PcIdentity pc_identity() override { return this_pc_identity(); }

private:
    WinHttpNet net_;
    NoNet      no_net_;
    bool       offline_;
    MirrorNet  mirror_;
    DWORD      start_error_ = 0;
};

std::wstring self_path() {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        const DWORD n = GetModuleFileNameW(nullptr, buf.data(), (DWORD)buf.size());
        if (n == 0) return std::wstring();
        if (n < buf.size()) return std::wstring(buf.data(), n);
        buf.resize(buf.size() * 2);
    }
}

std::wstring self_folder() {
    const std::wstring path = self_path();
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : path.substr(0, slash);
}

// The exe's own file name, as the player has it (Report a bug.cmd starts it).
std::wstring self_file() {
    const std::wstring path = self_path();
    const size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

}  // namespace

// Called by main.cpp: the game folder is the folder the exe sits in, never the
// working directory, which a shortcut can set to anywhere.
int run_windows() {
    SetConsoleOutputCP(CP_UTF8);   // game folders can hold any character
    SetConsoleTitleW(widen(ffb_window_title()).c_str());   // "FFB Co-op v1" (#24)
    AppInput in;
    in.game_folder = narrow(self_folder());
    in.arg_tail    = command_line_tail(narrow(GetCommandLineW()));
    in.running     = running_version();
    in.channel     = &this_channel();
    in.exe_file    = narrow(self_file());
    // Inherited by the package launcher (src/channel.h, launcher_env).
    if (const char* env = in.channel->launcher_env) {
        const std::string kv(env);
        const size_t eq = kv.find('=');
        SetEnvironmentVariableW(widen(kv.substr(0, eq)).c_str(), widen(kv.substr(eq + 1)).c_str());
    }
#ifdef FFB_DEV_CHANNEL
    // The one dev credential (docs/SPEC.md "Dev channel"): the downloaders send
    // it under the channel's login prefix only (src/channel.h).
    set_process_login(*in.channel, std::string(kDevLoginUser) + ":" + FFB_DEV_PASSWORD);
#endif
    WindowsAppIo io;
    return run_app(in, io);
}

}  // namespace ffb
