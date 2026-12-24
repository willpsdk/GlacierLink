#include "GameAddress.h"
#include <windows.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
namespace GL::Address {
#ifdef GL_EXE_BASE
volatile long g_State = 1;
#else
volatile long g_State = 0;
#endif
namespace {
constexpr uint32_t kStamp = 0x6b128685, kSize = 0x4a44000;
enum class Way : uint8_t { Code, Refer, Slot, Table };
struct Clue { uint32_t rva; Way way; int32_t at, add, tail; const char* text; };
constexpr Clue kClues[] = {
#include "AddressBook.inc"
};
struct Book { const Clue* p; int n; const Clue& operator[](int i) const { return p[i]; } };
constexpr Book kBook{ kClues, (int)(sizeof kClues / sizeof *kClues) };

struct Span { const uint8_t* p = nullptr; uint32_t rva = 0, size = 0; bool has(uint32_t a, uint32_t n) const { return a >= rva && n <= size && a - rva <= size - n; } const uint8_t* at(uint32_t a) const { return p + (a - rva); } };
struct Image { Span text, rdata, data, all; uint64_t base = 0; uint32_t stamp = 0, size = 0; std::string parts; };

uint32_t U32(const uint8_t* p) { uint32_t v; std::memcpy(&v, p, 4); return v; }
uint64_t U64(const uint8_t* p) { uint64_t v; std::memcpy(&v, p, 8); return v; }

bool Open(const uint8_t* p, size_t n, bool loaded, Image& o) {
    if (n < 0x400 || p[0] != 'M' || p[1] != 'Z') return false;
    const uint32_t e = U32(p + 0x3c); if (e > n - 0x200 || U32(p + e) != 0x4550) return false;
    IMAGE_NT_HEADERS64 h; std::memcpy(&h, p + e, sizeof h); if (h.OptionalHeader.Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC) return false;
    o.stamp = h.FileHeader.TimeDateStamp; o.size = h.OptionalHeader.SizeOfImage; o.base = loaded ? (uint64_t)p : h.OptionalHeader.ImageBase;
    const size_t first = (size_t)e + 24 + h.FileHeader.SizeOfOptionalHeader;
    for (unsigned i = 0; i < h.FileHeader.NumberOfSections; ++i) {
        IMAGE_SECTION_HEADER s; if (first + (i + 1) * sizeof s > n) return false; std::memcpy(&s, p + first + i * sizeof s, sizeof s);
        const uint32_t from = loaded ? s.VirtualAddress : s.PointerToRawData; uint32_t len = loaded ? s.Misc.VirtualSize : (std::min)((uint32_t)s.SizeOfRawData, (uint32_t)s.Misc.VirtualSize);
        if (from > n) len = 0; else if (len > n - from) len = (uint32_t)(n - from);
        const Span x{ p + from, s.VirtualAddress, len }; char name[9] = {}; std::memcpy(name, s.Name, 8);
        char line[96]; std::snprintf(line, sizeof line, "section %-8s at 0x%X, %u bytes\n", name, (unsigned)s.VirtualAddress, (unsigned)s.Misc.VirtualSize); o.parts += line;
        if (!std::strcmp(name, ".text")) o.text = x; else if (!std::strcmp(name, ".rdata")) o.rdata = x; else if (!std::strcmp(name, ".data")) o.data = x;
    }
    return o.text.size > 0x1000 && o.rdata.size > 0x1000;
}

int Hex(char c) { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1; }
struct Pattern { std::vector<uint8_t> want, care; uint32_t anchor = 0, value = 0; };
int Common(uint8_t b) { switch (b) { case 0: return 6; case 0x48: case 0x8b: return 4; case 0x24: case 0x89: case 0xcc: case 0xff: case 0x4c: case 0x01: return 3; case 0x5c: case 0x83: case 0xec: case 0x0f: case 0x8d: case 0xc0: case 0x44: case 0x41: case 0x40: case 0x08: case 0x10: case 0x20: return 2; default: return 0; } }
Pattern Read(const char* t) {
    Pattern p; for (; t[0] && t[1]; t += 2) { const bool any = t[0] == '.'; p.care.push_back(any ? 0 : 0xff); p.want.push_back(any ? 0 : (uint8_t)(Hex(t[0]) << 4 | Hex(t[1]))); }
    int best = 1000;
    for (uint32_t i = 0; i + 4 <= p.want.size(); ++i) { if (!p.care[i] || !p.care[i + 1] || !p.care[i + 2] || !p.care[i + 3]) continue; int c = 0; for (int k = 0; k < 4; ++k) c += Common(p.want[i + k]); if (c < best) { best = c; p.anchor = i; } }
    p.value = best < 1000 ? U32(p.want.data() + p.anchor) : 0; return p;
}
std::string Plain(std::string s) {
    for (size_t i = 0; (i = s.find("?A0x", i)) != std::string::npos;) { i += 4; size_t n = 0; while (i + n < s.size() && n < 8 && Hex(s[i + n]) >= 0) ++n; s.erase(i, n); }
    return s;
}
uint16_t Bucket(uint32_t v) { return (uint16_t)((v * 2654435761u) >> 16); }

struct Hit { uint32_t at = 0; int n = 0; };
void FindCode(const Image& im, const Book& book, std::vector<Hit>& hits) {
    std::vector<Pattern> pat(book.n); std::vector<int> head(65536, -1), next(book.n, -1);
    for (int i = 0; i < book.n; ++i) { if (book[i].way != Way::Code && book[i].way != Way::Refer) continue; pat[i] = Read(book[i].text); if (!pat[i].value) continue; const uint16_t b = Bucket(pat[i].value); next[i] = head[b]; head[b] = i; }
    const uint8_t* t = im.text.p; const uint32_t n = im.text.size;
    for (uint32_t at = 0; at + 4 <= n; ++at) {
        const uint32_t v = U32(t + at);
        for (int i = head[Bucket(v)]; i >= 0; i = next[i]) {
            const Pattern& p = pat[i]; if (p.value != v || at < p.anchor || at - p.anchor + p.want.size() > n || hits[i].n > 1) continue;
            const uint8_t* s = t + at - p.anchor; size_t k = 0; for (; k < p.want.size(); ++k) if ((s[k] ^ p.want[k]) & p.care[k]) break;
            if (k == p.want.size()) { hits[i].at = im.text.rva + at - p.anchor; ++hits[i].n; }
        }
    }
}
void FindTables(const Image& im, const Book& book, std::vector<Hit>& hits) {
    std::unordered_map<std::string, int> names; std::vector<std::vector<int>> asks;
    for (int i = 0; i < book.n; ++i) if (book[i].way == Way::Slot || book[i].way == Way::Table) { auto e = names.try_emplace(Plain(book[i].text), (int)asks.size()); if (e.second) asks.emplace_back(); asks[e.first->second].push_back(i); }
    std::unordered_map<uint32_t, int> types;
    for (const Span* s : { &im.data, &im.rdata }) for (uint32_t a = 16; a + 8 <= s->size; a += 8) {
        const uint32_t v = U32(s->p + a); if (v != 0x56413f2e && v != 0x55413f2e) continue;
        const char* c = (const char*)s->p + a + 4; const size_t room = s->size - a - 4, len = strnlen(c, room < 500 ? room : 500); const auto f = names.find(Plain(std::string(c, len))); if (f != names.end()) types[s->rva + a - 16] = f->second;
    }
    struct Head { int name; uint32_t part; }; std::unordered_map<uint64_t, Head> heads;
    const Span& r = im.rdata;
    for (uint32_t a = 0; a + 24 <= r.size; a += 4) {
        if (U32(r.p + a) != 1 || U32(r.p + a + 20) != r.rva + a) continue;
        const auto t = types.find(U32(r.p + a + 12)); if (t != types.end()) heads[im.base + r.rva + a] = { t->second, U32(r.p + a + 4) };
    }
    for (uint32_t a = 0; a + 16 <= r.size; a += 8) {
        const uint64_t v = U64(r.p + a); if (v < im.base || v - im.base > im.size) continue; const auto h = heads.find(v); if (h == heads.end()) continue;
        for (int i : asks[h->second.name]) if ((uint32_t)book[i].at == h->second.part) { hits[i].at = r.rva + a + 8; ++hits[i].n; }
    }
}
uint32_t Answer(const Image& im, const Book& book, int i, const Hit& h) {
    if (h.n != 1) return 0; const Clue& c = book[i];
    switch (c.way) {
    case Way::Code: return h.at + c.at;
    case Way::Refer: { const uint32_t o = h.at + c.at; return im.text.has(o, 4) ? o + 4 + c.tail + U32(im.text.at(o)) + c.add : 0; }
    case Way::Slot: { const uint32_t o = h.at + 8 * c.add; if (!im.rdata.has(o, 8)) return 0; const uint64_t v = U64(im.rdata.at(o)) - im.base; return v < im.size && im.text.has((uint32_t)v, 1) ? (uint32_t)v : 0; }
    case Way::Table: return h.at + c.add; }
    return 0;
}
using Map = std::unordered_map<uint32_t, uint32_t>;
void Resolve(const Image& im, Map& map, Result& out) {
    const Book& book = kBook; std::vector<Hit> hits(book.n); FindCode(im, book, hits); FindTables(im, book, hits); char line[160];
    std::vector<std::pair<uint32_t, uint32_t>> code;
    for (int i = 0; i < book.n;) {
        const uint32_t a = book[i].rva; uint32_t best = 0; int votes = 0, any = 0, j = i;
        for (; j < book.n && book[j].rva == a; ++j) { const uint32_t v = Answer(im, book, j, hits[j]); if (!v) continue; ++any; int n = 0; for (int k = i; k < book.n && book[k].rva == a; ++k) n += Answer(im, book, k, hits[k]) == v; if (n > votes) { votes = n; best = v; } }
        ++out.wanted; if (!best) { ++out.missing; std::snprintf(line, sizeof line, "missing 0x%X\n", a); out.text += line; }
        else if (votes * 2 <= any) { ++out.conflicts; std::snprintf(line, sizeof line, "unclear 0x%X\n", a); out.text += line; best = 0; }
        else { ++out.found; if (im.text.has(best, 1)) code.push_back({ a, best }); }
        map[a] = best; i = j;
    }
    std::vector<uint32_t> tail; for (const auto& c : code) { auto p = std::lower_bound(tail.begin(), tail.end(), c.second); if (p == tail.end()) tail.push_back(c.second); else *p = c.second; }
    out.disordered = (int)(code.size() - tail.size());
    for (size_t i = 0; i < code.size(); ++i) {
        const auto away = [&](size_t k) { return k >= code.size() || (int64_t)code[k].second - code[k].first - ((int64_t)code[i].second - code[i].first) > 0x20000 || (int64_t)code[i].second - code[i].first - ((int64_t)code[k].second - code[k].first) > 0x20000; };
        if (i && i + 1 < code.size() && away(i - 1) && away(i + 1)) { std::snprintf(line, sizeof line, "moved 0x%X to 0x%X\n", code[i].first, code[i].second); out.text += line; }
    }
}
void Study(const Image& im, Map& map, Result& out) {
    out.readable = true; out.stamp = im.stamp; out.size = im.size; out.known = im.stamp == kStamp && im.size == kSize; Resolve(im, map, out);
}
struct File {
    HANDLE f = INVALID_HANDLE_VALUE, m = nullptr; const uint8_t* p = nullptr; size_t n = 0;
    explicit File(const wchar_t* path) {
        f = CreateFileW(path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, FILE_FLAG_SEQUENTIAL_SCAN, nullptr); LARGE_INTEGER s{};
        if (f == INVALID_HANDLE_VALUE || !GetFileSizeEx(f, &s) || s.QuadPart < 0x1000 || s.QuadPart > 0x40000000) return;
        m = CreateFileMappingW(f, nullptr, PAGE_READONLY, 0, 0, nullptr); if (m) p = (const uint8_t*)MapViewOfFile(m, FILE_MAP_READ, 0, 0, 0); if (p) n = (size_t)s.QuadPart;
    }
    ~File() { if (p) UnmapViewOfFile(p); if (m) CloseHandle(m); if (f != INVALID_HANDLE_VALUE) CloseHandle(f); }
    File(const File&) = delete; File& operator=(const File&) = delete;
};
bool FromDisk(const wchar_t* path, Map& map, Result& out) { const File f(path); Image im; if (!f.p || !Open(f.p, f.n, false, im)) return false; Study(im, map, out); return true; }

Map& Found() { static Map s; return s; }
Result& Mine() { static Result s; return s; }
std::once_flag g_Once;
void Start() {
    const auto* own = (const uint8_t*)GetModuleHandleW(nullptr); IMAGE_NT_HEADERS64 h; std::memcpy(&h, own + U32(own + 0x3c), sizeof h); Result& r = Mine();
    r.stamp = h.FileHeader.TimeDateStamp; r.size = h.OptionalHeader.SizeOfImage;
    if (r.stamp == kStamp && r.size == kSize) { r.known = r.readable = true; InterlockedExchange(&g_State, 1); return; }
    static wchar_t path[32768]; const DWORD n = GetModuleFileNameW(nullptr, path, 32768); Map a, b; Result ra, rb; const bool file = n && n < 32768 && FromDisk(path, a, ra);
    if (!file || ra.found * 2 < ra.wanted) { Image im; if (Open(own, r.size, true, im)) Study(im, b, rb); }
    const bool memory = rb.found > ra.found; Found() = memory ? std::move(b) : std::move(a); r = memory ? std::move(rb) : std::move(ra); InterlockedExchange(&g_State, 2);
}
}
uint32_t Look(uint32_t a) {
    std::call_once(g_Once, Start); if (g_State == 1) return a;
    const auto f = Found().find(a); return f == Found().end() ? 0 : f->second;
}
const Result& Own() { Look(0); return Mine(); }
Result Check(const wchar_t* exe) { Result r; Map m; if (!FromDisk(exe, m, r)) r = {}; return r; }
namespace {
constexpr Clue kLobby[] = {
#include "LobbyBook.inc"
};
}
std::string Lobby(const wchar_t* exe) {
    const File f(exe); Image im; if (!f.p || !Open(f.p, f.n, false, im)) return {};
    const Book book{ kLobby, (int)(sizeof kLobby / sizeof *kLobby) }; std::vector<Hit> hits(book.n); FindCode(im, book, hits); FindTables(im, book, hits);
    std::string list; int all = 0, there = 0; char line[96];
    for (int i = 0, j; i < book.n; i = j) {
        const uint32_t a = book[i].rva; std::string how; uint32_t at = 0;
        for (j = i; j < book.n && book[j].rva == a; ++j) { const uint32_t v = Answer(im, book, j, hits[j]); if (!v) continue; how += "crst"[(int)book[j].way]; if (!at) at = v; else if (at != v) how += '!'; }
        ++all; there += at != 0; if (at) std::snprintf(line, sizeof line, " %X=%s:%X", a, how.c_str(), at); else std::snprintf(line, sizeof line, " %X=none", a); list += line;
    }
    return "lobby places: " + std::to_string(there) + " of " + std::to_string(all) + " found\nlobby:" + list + "\n";
}
uint32_t Place(uint32_t a) {
    Look(0); if (g_State == 1) return a;
    static std::once_flag once; static Map found;
    std::call_once(once, [] {
        static wchar_t path[32768]; const DWORD n = GetModuleFileNameW(nullptr, path, 32768); if (!n || n >= 32768) return;
        const Book book{ kLobby, (int)(sizeof kLobby / sizeof *kLobby) };
        const auto study = [&](const Image& im) {
            std::vector<Hit> hits(book.n); FindCode(im, book, hits); FindTables(im, book, hits); Map seen; std::vector<uint32_t> bad;
            for (int i = 0; i < book.n; ++i) { const uint32_t v = Answer(im, book, i, hits[i]); if (!v) continue; const auto e = seen.try_emplace(book[i].rva, v); if (!e.second && e.first->second != v) bad.push_back(book[i].rva); }
            for (const uint32_t x : bad) seen.erase(x);
            if (seen.size() > found.size()) found = std::move(seen);
        };
        { const File f(path); Image im; if (f.p && Open(f.p, f.n, false, im)) study(im); }
        const auto* own = (const uint8_t*)GetModuleHandleW(nullptr); IMAGE_NT_HEADERS64 h; std::memcpy(&h, own + U32(own + 0x3c), sizeof h);
        Image im; if (Open(own, h.OptionalHeader.SizeOfImage, true, im)) study(im);
    });
    const auto f = found.find(a); return f == found.end() ? 0 : f->second;
}
}
