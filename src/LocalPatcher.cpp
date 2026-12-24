#include "ServerStart.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "LocalSteamShim.h"
#include "SecondGame.h"
#include "OwnLobby.h"
#include "ServerPlaces.h"
#include "FileLog.h"

namespace GL::LocalGhost {
std::string OptPublic(const char* c, const char* e, const char* d);
void InstallSteamShim();
void ShutdownSteamShim();

static bool Write(uint8_t* at, const void* d, size_t n, const char* what) {
    DWORD old; if (!VirtualProtect(at, n, PAGE_EXECUTE_READWRITE, &old)) { FileLog("[LocalGhost] patch %s: VirtualProtect failed", what); return false; }
    memcpy(at, d, n); VirtualProtect(at, n, old, &old); FlushInstructionCache(GetCurrentProcess(), at, n); return true;
}
static bool Expect(uint8_t* at, const char* orig, const char* patched, size_t n, const char* what) {
    if (!memcmp(at, patched, n)) { FileLog("[LocalGhost] patch %s: already applied (external patcher?)", what); return true; }
    if (memcmp(at, orig, n)) { FileLog("[LocalGhost] patch %s: unexpected bytes, skipped", what); return false; }
    return Write(at, patched, n, what);
}

static void SafeCopy(void* dst, const void* src, size_t n) { __try { memcpy(dst, src, n); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
static char g_PatchStatus[160] = "patcher: pending";
static DWORD WINAPI PatchThread(void*) {
    auto base = (uint8_t*)GetModuleHandleA(nullptr);
    auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    size_t size = nt->OptionalHeader.SizeOfImage;
    std::string domain = OptPublic("-gldomain", "GLACIERLINK_DOMAIN", "localhost");
    std::vector<uint8_t> img(size, 0);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        size_t va = sec->VirtualAddress, vs = sec->Misc.VirtualSize; if (va + vs > size) continue;
        SafeCopy(img.data() + va, base + va, vs);
    }
    const ServerPlaces at = FindServerPlaces(img.data(), img.size());
    const size_t auth1 = at.auth1, auth2 = at.auth2, cfg = at.config, https = at.https, len = at.length, dyn = at.offline;
    FileLog("[LocalGhost] patcher AOB: auth1=%zx auth2=%zx cfg=%zx https=%zx len=%zx dynres=%zx", auth1, auth2, cfg, https, len, dyn);
    if (!at.All()) {
        sprintf_s(g_PatchStatus, "patcher: AOB scan FAILED (unsupported HITMAN3.exe build) - use the LocalGhost patcher");
        FileLog("[LocalGhost] %s", g_PatchStatus); return 0;
    }
    for (int t = 0; t < 120 * 100; ++t) { if (*(volatile char*)(base + cfg) != 0) break; Sleep(10); }
    if (*(volatile char*)(base + cfg) == 0) { sprintf_s(g_PatchStatus, "patcher: config domain never initialised"); FileLog("[LocalGhost] %s", g_PatchStatus); return 0; }
    int ok = 0;
    ok += Expect(base + auth1, "\x75\x08", "\x90\x90", 2, "authheader1");
    ok += Expect(base + auth2, "\x0f\x84\xc2\x00\x00\x00", "\x90\x90\x90\x90\x90\x90", 6, "authheader2");
    ok += Write(base + cfg, domain.c_str(), domain.size() + 1, "configdomain");
    if (!memcmp(base + https, "https://{0}", 12)) ok += Write(base + https, "http://{0}", 11, "protocol-string"); else ok++;
    ok += Expect(base + len, "\x0b", "\x0a", 1, "protocol-length");
    uint8_t zero = 0; ok += Write(base + dyn, &zero, 1, "dynres_noforceoffline");
    sprintf_s(g_PatchStatus, "patcher: %d/6 applied, domain=%s", ok, domain.c_str());
    FileLog("[LocalGhost] %s", g_PatchStatus);
    return 0;
}

static std::string ServerIp() { const std::string d = OptPublic("-gldomain", "GLACIERLINK_DOMAIN", "localhost"); in_addr a; return d.rfind("127.", 0) == 0 && inet_pton(AF_INET, d.c_str(), &a) == 1 ? d : "127.0.0.1"; }
static bool PortListening(uint16_t port) {
    WSADATA wd; WSAStartup(MAKEWORD(2, 2), &wd);
    SOCKET s = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); if (s == INVALID_SOCKET) return false;
    sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port); inet_pton(AF_INET, ServerIp().c_str(), &a.sin_addr);
    u_long nb = 1; ioctlsocket(s, FIONBIO, &nb);
    connect(s, (sockaddr*)&a, sizeof(a));
    fd_set w; FD_ZERO(&w); FD_SET(s, &w); fd_set e = w; timeval tv{0, 300000};
    bool ok = select(0, nullptr, &w, &e, &tv) > 0 && FD_ISSET(s, &w);
    closesocket(s); return ok;
}
std::string ServerDir() {
    char p[MAX_PATH]; HMODULE me = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&ServerDir, &me);
    GetModuleFileNameA(me, p, MAX_PATH); std::string d(p); d = d.substr(0, d.find_last_of("\\/"));
    if (SecondGame::Mine()) return d + "\\GlacierLink\\second\\server";
    for (std::string c : {d + "\\GlacierLink\\server", d + "\\mods\\GlacierLink\\server"}) {
        if (GetFileAttributesA((c + "\\serb.js").c_str()) != INVALID_FILE_ATTRIBUTES) return c;
    }
    GetModuleFileNameA(nullptr, p, MAX_PATH); d = p; d = d.substr(0, d.find_last_of("\\/"));
    return d + "\\mods\\GlacierLink\\server";
}
static char g_ServerStatus[200] = "server: not checked";
static void StartServerIfNeeded() {
    if (OptPublic("-glserver", "GLACIERLINK_SERVER", "1") == "0") { sprintf_s(g_ServerStatus, "server: autostart disabled"); return; }
    HANDLE mtx = CreateMutexA(nullptr, FALSE, "Local\\GlacierLink_LocalGhostServer_Start");
    if (mtx) WaitForSingleObject(mtx, 15000);
    if (PortListening(80)) { sprintf_s(g_ServerStatus, "server: already listening on :80 (reused)"); }
    else {
        std::string dir = ServerDir(), node = dir + "\\node.exe";
        if (GetFileAttributesA(node.c_str()) == INVALID_FILE_ATTRIBUTES) { sprintf_s(g_ServerStatus, "server: %s missing", node.c_str()); }
        else {
            const std::string start = ServerStartCode(ServerIp());
            std::string cmd = "\"" + node + "\" -e \"" + start + "\"";
            STARTUPINFOA si{sizeof(si)}; PROCESS_INFORMATION pi{};
            si.dwFlags = STARTF_USESHOWWINDOW; si.wShowWindow = SW_HIDE;
            std::vector<char> c(cmd.begin(), cmd.end()); c.push_back(0);
            if (CreateProcessA(nullptr, c.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, dir.c_str(), &si, &pi)) {
                CloseHandle(pi.hThread); CloseHandle(pi.hProcess);
                bool up = false; for (int i = 0; i < 40 && !(up = PortListening(80)); ++i) Sleep(250);
                sprintf_s(g_ServerStatus, "server: started pid %lu (%s)", pi.dwProcessId, up ? "listening" : "NOT listening after 10s");
            } else sprintf_s(g_ServerStatus, "server: CreateProcess failed (%lu)", GetLastError());
        }
    }
    if (mtx) { ReleaseMutex(mtx); CloseHandle(mtx); }
    FileLog("[LocalGhost] %s", g_ServerStatus);
}

void InstallAll() {
    static bool once = false; if (once) return; once = true;
    SecondGame::Announce();
    StartServerIfNeeded();
    InstallSteamShim();
    GL::OwnLobby::Install();
    if (OptPublic("-glpatch", "GLACIERLINK_PATCH", "1") != "0") CloseHandle(CreateThread(nullptr, 0, &PatchThread, nullptr, 0, nullptr));
    else sprintf_s(g_PatchStatus, "patcher: disabled");
}
void Shutdown() { ShutdownSteamShim(); }
}
