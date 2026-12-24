#include "GameAddress.h"
#include "ServerPlaces.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>
#include <vector>
namespace {
struct Exe {
    std::vector<uint8_t> m; std::string parts; IMAGE_NT_HEADERS64 h{}; bool ok = false; uint32_t text = 0, textEnd = 0;
    template <class T> T At(size_t a) const { T v{}; if (a + sizeof v <= m.size()) std::memcpy(&v, m.data() + a, sizeof v); return v; }
    std::string Text(size_t a, size_t most = 200) const { std::string s; for (; a < m.size() && m[a] && s.size() < most; ++a) s += m[a] >= 32 && m[a] < 127 ? (char)m[a] : '?'; return s; }
    explicit Exe(const wchar_t* path) {
        HANDLE f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr); if (f == INVALID_HANDLE_VALUE) return;
        LARGE_INTEGER z{}; std::vector<uint8_t> d; DWORD got = 0; bool read = false;
        if (GetFileSizeEx(f, &z) && z.QuadPart > 0x1000 && z.QuadPart < 0x40000000) { d.resize((size_t)z.QuadPart); read = ReadFile(f, d.data(), (DWORD)d.size(), &got, nullptr) && got == d.size(); } CloseHandle(f);
        if (!read || d[0] != 'M' || d[1] != 'Z') return;
        uint32_t e; std::memcpy(&e, &d[0x3c], 4); if (e > d.size() - sizeof h) return; std::memcpy(&h, &d[e], sizeof h);
        if (h.Signature != IMAGE_NT_SIGNATURE || h.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC || h.OptionalHeader.SizeOfImage > 0x20000000) return;
        m.assign(h.OptionalHeader.SizeOfImage, 0); std::memcpy(m.data(), d.data(), std::min<size_t>({ d.size(), m.size(), h.OptionalHeader.SizeOfHeaders }));
        for (unsigned i = 0; i < h.FileHeader.NumberOfSections; ++i) {
            IMAGE_SECTION_HEADER s; const size_t at = e + 24 + h.FileHeader.SizeOfOptionalHeader + i * sizeof s; if (at + sizeof s > d.size()) return; std::memcpy(&s, &d[at], sizeof s);
            size_t n = std::min(s.SizeOfRawData, s.Misc.VirtualSize); if (s.PointerToRawData > d.size() || s.VirtualAddress > m.size()) continue; n = std::min({ n, d.size() - s.PointerToRawData, m.size() - s.VirtualAddress });
            std::memcpy(&m[s.VirtualAddress], &d[s.PointerToRawData], n); char line[96]; std::snprintf(line, sizeof line, "section %-8.8s at 0x%lX, %lu bytes\n", (const char*)s.Name, s.VirtualAddress, s.Misc.VirtualSize); parts += line; if (!std::strncmp((const char*)s.Name, ".text", 8)) text = s.VirtualAddress, textEnd = s.VirtualAddress + (uint32_t)n;
        }
        ok = true;
    }
};
bool Has(const std::string& s, std::initializer_list<const char*> words) { for (const char* w : words) if (s.find(w) != std::string::npos) return true; return false; }
void Libraries(const Exe& x, std::string& out) {
    out += "libraries:"; std::set<std::string> all; const auto dir = [&](int i) { return x.h.OptionalHeader.DataDirectory[i].VirtualAddress; };
    if (size_t a = dir(IMAGE_DIRECTORY_ENTRY_IMPORT)) for (int i = 0; i < 300; ++i, a += 20) { const uint32_t n = x.At<uint32_t>(a + 12); if (!n) break; all.insert(x.Text(n)); }
    if (size_t a = dir(IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT)) for (int i = 0; i < 300; ++i, a += 32) { const uint32_t n = x.At<uint32_t>(a + 4); if (!n) break; all.insert(x.Text(n) + " (later)"); }
    for (const std::string& s : all) if (!Has(s, { "api-ms-", "KERNEL", "USER32", "GDI32", "ADVAPI", "ole32", "OLEAUT", "SHELL32" })) out += " " + s; out += "\n";
}
void Classes(const Exe& x, std::string& out) {
    std::set<std::string> found; const uint8_t* p = x.m.data(); const size_t n = x.m.size();
    for (size_t i = 0; i + 8 < n; ++i) {
        const void* q = std::memchr(p + i, '.', n - 8 - i); if (!q) break; i = (size_t)((const uint8_t*)q - p); if (std::memcmp(p + i, ".?AV", 4) && std::memcmp(p + i, ".?AU", 4)) continue;
        const std::string s = x.Text(i + 4, 160);
        if (Has(s, { "Lobby", "Epic", "EOS", "SocketOverride", "Galaxy", "Steam", "ZNetworkComponent", "ZNetworkContext", "ZNetworkManager", "ZNetworkState", "ZOnlineManager", "OnlineAuth", "PlatformUser", "ZNetPlayer", "ZNetGame", "Entitlement" }) && !Has(s, { "lambda", "?$" })) found.insert(s.substr(0, s.find("@@")));
    }
    out += "classes (" + std::to_string(found.size()) + "):"; for (const std::string& s : found) out += " " + s; out += "\n";
}
#ifdef GL_LOBBY_PLACES
uint32_t FunctionOf(const Exe& x, uint32_t a) {
    const auto& d = x.h.OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXCEPTION]; size_t lo = 0, hi = d.Size / 12;
    while (lo < hi) { const size_t mid = (lo + hi) / 2; const uint32_t from = x.At<uint32_t>(d.VirtualAddress + mid * 12); if (from && from <= a) lo = mid + 1; else hi = mid; }
    if (!lo) return 0; size_t e = d.VirtualAddress + (lo - 1) * 12; if (a >= x.At<uint32_t>(e + 4)) return 0;
    for (int i = 0; i < 8; ++i) { const uint32_t u = x.At<uint32_t>(e + 8); if (!(x.At<uint8_t>(u) >> 3 & UNW_FLAG_CHAININFO)) break; e = u + 4 + ((x.At<uint8_t>(u + 2) + 1) & ~1) * 2; }
    return x.At<uint32_t>(e);
}
std::map<uint32_t, std::string> Imports(const Exe& x) {
    std::map<uint32_t, std::string> out; const auto dir = [&](int i) { return (size_t)x.h.OptionalHeader.DataDirectory[i].VirtualAddress; };
    const auto list = [&](const std::string& dll, size_t names, size_t at) {
        if (!Has(dll, { "EOS", "eos", "steam_api" })) return;
        for (int i = 0; i < 2000; ++i, names += 8, at += 8) { const uint64_t n = x.At<uint64_t>(names); if (!n) break; out[(uint32_t)at] = n >> 63 ? "#" + std::to_string(n & 0xffff) : x.Text((size_t)(n & 0x7fffffff) + 2, 80); }
    };
    if (size_t a = dir(IMAGE_DIRECTORY_ENTRY_IMPORT)) for (int i = 0; i < 300; ++i, a += 20) { const uint32_t n = x.At<uint32_t>(a + 12), first = x.At<uint32_t>(a), at = x.At<uint32_t>(a + 16); if (!n) break; list(x.Text(n), first ? first : at, at); }
    if (size_t a = dir(IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT)) for (int i = 0; i < 300; ++i, a += 32) { const uint32_t n = x.At<uint32_t>(a + 4); if (!n) break; list(x.Text(n), x.At<uint32_t>(a + 16), x.At<uint32_t>(a + 12)); }
    return out;
}
void Lobby(const Exe& x, std::string& out) {
    const uint8_t* p = x.m.data(); const size_t n = x.m.size(); std::map<uint32_t, std::string> types, heads; std::map<uint32_t, std::string> slots; char line[120];
    for (size_t i = 16; i + 8 < n; ++i) {
        const void* q = std::memchr(p + i, '.', n - 8 - i); if (!q) break; i = (size_t)((const uint8_t*)q - p); if (std::memcmp(p + i, ".?AV", 4)) continue;
        std::string s = x.Text(i + 4, 160); s = s.substr(0, s.find("@@"));
        if (Has(s, { "ZLobby", "LobbyManager", "SocketOverride", "ZNetworkState", "ZNetworkComponent", "ZNetworkContext", "ZNetworkManager", "ZOnlineManager" }) && !Has(s, { "Error", "@", "?" })) types[(uint32_t)i - 16] = s;
    }
    for (size_t a = 0; a + 24 <= n; a += 4) { if (x.At<uint32_t>(a) != 1 || x.At<uint32_t>(a + 20) != a) continue; const auto t = types.find(x.At<uint32_t>(a + 12)); if (t != types.end()) heads[(uint32_t)a] = t->second + (x.At<uint32_t>(a + 4) ? "+" + std::to_string(x.At<uint32_t>(a + 4)) : ""); }
    const uint64_t base = x.h.OptionalHeader.ImageBase; const auto code = [&](size_t a) { const uint64_t v = x.At<uint64_t>(a) - base; return v >= x.text && v < x.textEnd ? (uint32_t)v : 0u; };
    for (size_t a = 0; a + 16 <= n; a += 8) {
        const uint64_t v = x.At<uint64_t>(a) - base; if (v >= n) continue; const auto h = heads.find((uint32_t)v); if (h == heads.end()) continue;
        std::snprintf(line, sizeof line, "table %s %X:", h->second.c_str(), (unsigned)(a + 8)); out += line;
        for (int i = 0; i < 64; ++i) { const uint32_t f = code(a + 8 + i * 8); if (!f) break; std::snprintf(line, sizeof line, " %X", f); out += line; slots.try_emplace(f, h->second + ":" + std::to_string(i)); } out += "\n";
    }
    const std::map<uint32_t, std::string> in = Imports(x); std::map<std::string, std::set<uint32_t>> calls; std::map<uint32_t, std::string> stubs; for (const auto& [a, s] : in) calls[s];
    if (!in.empty()) {
        const uint32_t from = in.begin()->first, to = in.rbegin()->first;
        for (uint32_t a = x.text + 2; a + 4 <= x.textEnd; ++a) {
            const uint32_t t = a + 4 + x.At<uint32_t>(a); if (t < from || t > to) continue; const uint8_t b = p[a - 2], c = p[a - 1]; if (!(b == 0xff && (c == 0x15 || c == 0x25)) && !(b == 0x8b && (c & 0xc7) == 5)) continue;
            const auto f = in.find(t); if (f == in.end()) continue; if (const uint32_t w = FunctionOf(x, a)) calls[f->second].insert(w); else if (c == 0x25) stubs[a - 2] = f->second;
        }
        if (!stubs.empty()) for (uint32_t a = x.text + 1; a + 4 <= x.textEnd; ++a) { if (p[a - 1] != 0xe8 && p[a - 1] != 0xe9) continue; const auto f = stubs.find(a + 4 + x.At<uint32_t>(a)); if (f != stubs.end()) if (const uint32_t w = FunctionOf(x, a)) calls[f->second].insert(w); }
    }
    out += "network functions (" + std::to_string(calls.size()) + ")\n";
    for (const auto& [s, who] : calls) {
        out += "  " + s + ":"; int k = 0; for (const uint32_t w : who) { if (++k > 10) { out += " and " + std::to_string(who.size() - 10) + " more"; break; } std::snprintf(line, sizeof line, " %X", w); out += line; const auto f = slots.find(w); if (f != slots.end()) out += "=" + f->second; } out += "\n";
    }
    std::set<std::string> loose; for (size_t i = 0; i + 8 < n; ++i) { const void* q = std::memchr(p + i, 'E', n - 8 - i); if (!q) break; i = (size_t)((const uint8_t*)q - p); if (std::memcmp(p + i, "EOS_", 4) || (i && p[i - 1] >= 32)) continue; const std::string s = x.Text(i, 80); if (!calls.count(s)) loose.insert(s); }
    if (!loose.empty()) { out += "other network names:"; for (const std::string& s : loose) out += " " + s; out += "\n"; }
}
#endif
}
extern "C" __declspec(dllexport) int __stdcall GlacierLinkCheckGame(const wchar_t* path, wchar_t* text, int room) {
    std::string out; int answer = 0; const GL::Address::Result r = GL::Address::Check(path);
    if (r.readable) {
        const Exe x(path); char line[300]; const GL::LocalGhost::ServerPlaces s = x.ok ? GL::LocalGhost::FindServerPlaces(x.m.data(), x.m.size()) : GL::LocalGhost::ServerPlaces{};
        answer = r.known ? 1 : !r.missing && !r.conflicts && s.All() ? 2 : 3;
        std::snprintf(line, sizeof line, "build 0x%08X, size 0x%X%s\nplaces: %d of %d found, %d missing, %d unclear, %d out of order\nserver places:%s%s%s%s%s%s\n", r.stamp, r.size, r.known ? " (the known one)" : "", r.found, r.wanted, r.missing, r.conflicts, r.disordered,
            s.auth1 != s.kNone ? " login1" : "", s.auth2 != s.kNone ? " login2" : "", s.config != s.kNone ? " address" : "", s.https != s.kNone ? " protocol" : "", s.length != s.kNone ? " length" : "", s.offline != s.kNone ? " offline" : ""); out += line;
        out += r.text;
#ifdef GL_LOBBY_PLACES
        out += GL::Address::Lobby(path);
#endif
        if (x.ok) { out += x.parts; Libraries(x, out); Classes(x, out);
#ifdef GL_LOBBY_PLACES
            Lobby(x, out);
#endif
        }
    } else out = "The file could not be read.\n";
    if (text && room > 0) { const size_t n = std::min(out.size(), (size_t)room - 1); for (size_t i = 0; i < n; ++i) text[i] = (unsigned char)out[i]; text[n] = 0; }
    return answer;
}
