#include "GhostTrace.h"
#include "GameAddress.h"
#include <Windows.h>
#include <cstdio>
#include <cstdarg>
#include <cstring>
#include <atomic>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include <algorithm>

namespace GL::LocalGhost { void LocalGhostSnap(const char* why); }
using GL::LocalGhost::LocalGhostSnap;
namespace GhostTrace {
struct Reloc { int dispOff, insEnd; };
struct Target { const char* name; uint32_t rva; int len; uint8_t bytes[24]; const char* spec; int perFrame; int nrel; Reloc rel[2]; };
static Target g_T[] = {
#include "GhostTraceTargets.inc"
};
static const int kN = sizeof(g_T) / sizeof(g_T[0]);
struct HookState { bool on; uint8_t* site; uint8_t* tramp; std::atomic<uint32_t> calls, logged, secCalls, secLogged; };
static HookState g_H[kN];
static int g_On = -1;
static FILE* g_F; static std::mutex g_FM; static LARGE_INTEGER g_Freq, g_T0;
static std::atomic<uint64_t> g_LastSec{0};
static const uint32_t kPerSecLimit = 20;
static std::atomic<double> g_FullUntil{0};
static const uint32_t kWinLimit = 400, kWinLimitPF = 120;
struct RingE { double t; char s[360]; }; static RingE g_Ring[2048]; static uint32_t g_RingN; static std::mutex g_RM;

static double Ms() { LARGE_INTEGER t; QueryPerformanceCounter(&t); return (t.QuadPart - g_T0.QuadPart) * 1000.0 / g_Freq.QuadPart; }

bool Enabled() {
    if (g_On >= 0) return g_On == 1;
    char v[8] = {}; bool on = GetEnvironmentVariableA("GLACIERLINK_TRACE", v, sizeof(v)) && v[0] == '1';
    if (!on) { const char* c = GetCommandLineA(); on = c && strstr(c, "-gltrace"); }
    on = on && GL::ExeKnown();
    g_On = on ? 1 : 0; return on;
}
static void Line(const char* s) {
    std::lock_guard<std::mutex> l(g_FM); if (!g_F) return;
    fprintf(g_F, "%10.1f t%05lu %s\n", Ms(), GetCurrentThreadId(), s); fflush(g_F);
}
static void Lf(const char* fmt, ...) { char b[1400]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a); Line(b); }

static size_t SafeRead(void* dst, const void* src, size_t n) {
    uintptr_t a = (uintptr_t)src; if (a < 0x10000 || a > 0x00007FFFFFFFFFFFull) return 0;
    SIZE_T got = 0; if (ReadProcessMemory(GetCurrentProcess(), src, dst, n, &got)) return got;
    size_t first = 0x1000 - (a & 0xFFF); if (first < n && ReadProcessMemory(GetCurrentProcess(), src, dst, first, &got)) return got;
    return 0;
}
static void Hex(char* out, size_t cap, const void* p, size_t n) {
    out[0] = 0; if (!p || !n) return; if (n > 128) n = 128; uint8_t buf[128]; size_t got = SafeRead(buf, p, n), o = 0;
    for (size_t i = 0; i < got && o + 3 < cap; i++) o += snprintf(out + o, cap - o, "%02x", buf[i]);
    if (got < n) snprintf(out + o, cap - o, "<unreadable>");
}
void HexDump(char* out, size_t cap, const void* p, size_t n) { Hex(out, cap, p, n); }
void Stack(const char* tag, int skip) {
    void* fr[40]; USHORT n = RtlCaptureStackBackTrace((DWORD)(skip + 1), 40, fr, nullptr); uint64_t b = (uint64_t)GetModuleHandleA(nullptr);
    char o[1200]; size_t k = snprintf(o, sizeof(o), "STACK %s n=%u:", tag, n);
    for (USHORT j = 0; j < n && k + 24 < sizeof(o); j++) { uint64_t a = (uint64_t)fr[j];
        if (a >= b && a < b + 0x3000000) k += snprintf(o + k, sizeof(o) - k, " exe+%llx", (unsigned long long)(a - b)); else k += snprintf(o + k, sizeof(o) - k, " %llx", (unsigned long long)a); }
    Line(o);
}
static uint8_t* g_CodeBase;
static bool IsCallRet(uint64_t a, uint64_t b) {
    if (a < b + 0x1000 || a >= b + 0x3000000) return false; uint8_t c[7] = {}; if (SafeRead(c, (void*)(a - 7), 7) != 7) return false;
    return c[2] == 0xE8 || (c[1] == 0xFF && c[2] == 0x15) || (c[5] == 0xFF && (c[6] & 0xF8) == 0xD0) || (c[4] == 0xFF && (c[5] & 0x38) == 0x10) || (c[3] == 0xFF && (c[4] & 0x38) == 0x10) || (c[0] == 0xFF && (c[1] & 0x38) == 0x10);
}
void Stack2(const char* tag) {
    const uint64_t b = (uint64_t)GetModuleHandleA(nullptr);
    CONTEXT c; RtlCaptureContext(&c);
    char o[1400]; size_t k = snprintf(o, sizeof(o), "[GL-12D] STACK2 %s:", tag); const char* stop = "max";
    for (int f = 0; f < 32 && k + 32 < sizeof(o); ++f) {
        DWORD64 ib = 0; PRUNTIME_FUNCTION rf = RtlLookupFunctionEntry(c.Rip, &ib, nullptr);
        if (!rf) { uint64_t ra = 0; if (SafeRead(&ra, (void*)c.Rsp, 8) != 8) { stop = "leaf-read"; break; } c.Rip = ra; c.Rsp += 8; }
        else { void* hd = nullptr; DWORD64 ef = 0; __try { RtlVirtualUnwind(UNW_FLAG_NHANDLER, ib, c.Rip, rf, &c, &hd, &ef, nullptr); } __except (EXCEPTION_EXECUTE_HANDLER) { stop = "unwind-fault"; break; } }
        if (!c.Rip) { stop = "end"; break; }
        const uint64_t a = c.Rip;
        if (a >= b && a < b + 0x3000000) k += snprintf(o + k, sizeof(o) - k, " exe+%llx", (unsigned long long)(a - b));
        else if (g_CodeBase && a >= (uint64_t)g_CodeBase && a < (uint64_t)g_CodeBase + 0x80000) k += snprintf(o + k, sizeof(o) - k, " stub+%llx", (unsigned long long)(a - (uint64_t)g_CodeBase));
        else k += snprintf(o + k, sizeof(o) - k, " %llx", (unsigned long long)a);
    }
    snprintf(o + k, sizeof(o) - k, " [stop=%s]", stop); Line(o);
    uint64_t rsp = 0; { CONTEXT c2; RtlCaptureContext(&c2); rsp = c2.Rsp; }
    k = snprintf(o, sizeof(o), "[GL-12D] SCAN %s:", tag); int n = 0; uint64_t last = 0;
    for (uint64_t p = rsp; p < rsp + 0x1800 && n < 24 && k + 24 < sizeof(o); p += 8) { uint64_t v = 0; if (SafeRead(&v, (void*)p, 8) != 8) break;
        if (v != last && IsCallRet(v, b)) { k += snprintf(o + k, sizeof(o) - k, " exe+%llx", (unsigned long long)(v - b)); ++n; last = v; } }
    Line(o);
}
static std::atomic<double> g_ReadyAt{-1e18}, g_LoadAt{-1e18};
static std::atomic<uint32_t> g_RwGen{0}; static uint32_t g_RwSeen[1024]; static uint64_t g_RwLastRet[1024]; static std::atomic<int> g_RwStacks{0};
static bool InReadyWin() { return Ms() - g_ReadyAt.load() < 3000.0; }
static int g_IdxRnBs = -1, g_IdxRnData = -1, g_IdxRnList = -1;
static std::atomic<int> g_RnStacks{0}; static std::atomic<uint32_t> g_RnSeen[256];
static void RnSend(int i, uint64_t* regs, uint64_t* stk) {
    const void* data = nullptr; int64_t len = 0; uint64_t pri = 0, rel = 0, ch = 0, addr = 0, bc = 0; const char* kind = "?";
    if (i == g_IdxRnData) { kind = "data"; data = (void*)regs[1]; len = (int32_t)regs[2]; pri = (uint32_t)regs[3]; rel = (uint32_t)stk[0]; ch = (uint8_t)stk[1]; addr = stk[2]; bc = (uint8_t)stk[3]; }
    else if (i == g_IdxRnBs) { kind = "bitstream"; int32_t bits = 0; uint64_t dp = 0; SafeRead(&bits, (void*)regs[1], 4); SafeRead(&dp, (uint8_t*)regs[1] + 0x10, 8);
        data = (void*)dp; len = bits > 0 ? (bits + 7) / 8 : 0; pri = (uint32_t)regs[2]; rel = (uint32_t)regs[3]; ch = (uint8_t)stk[0]; addr = stk[1]; bc = (uint8_t)stk[2]; }
    else { kind = "list"; int32_t cnt = (int32_t)regs[3]; uint64_t d0 = 0; SafeRead(&d0, (void*)regs[1], 8); data = (void*)d0;
        for (int j = 0; j < cnt && j < 16; ++j) { int32_t l = 0; SafeRead(&l, (uint8_t*)regs[2] + 4 * j, 4); len += l; } pri = (uint32_t)stk[0]; rel = (uint32_t)stk[1]; ch = (uint8_t)stk[2]; addr = stk[3]; bc = (uint8_t)stk[4]; }
    uint8_t id = 0; SafeRead(&id, data, 1); uint64_t guid = 0; SafeRead(&guid, (void*)addr, 8);
    const bool win = Ms() < g_FullUntil.load(); const uint32_t seen = g_RnSeen[id]++;
    const bool interesting = win || seen < 3 || (len >= 100 && len <= 400);
    if (!interesting) return;
    char h[200]; Hex(h, sizeof(h), data, len < 64 ? (size_t)len : 64);
    if (Ms() - g_ReadyAt.load() < 15000.0) { const double rd = Ms() - g_ReadyAt.load(), ld = Ms() - g_LoadAt.load();
        Lf("[GL-12F] RakSend len=%lld id=0x%02x ch=%llu at ready%+.0f ms, load%s%.0f ms%s", (long long)len, id, (unsigned long long)ch, rd, ld < 1e9 ? "+" : " n/a ", ld < 1e9 ? ld : 0.0,
           (id == 0x1b && ch == 2 && len <= 40) ? "  <== READY-STATE message (frame-loop replication)" : ""); }
    Lf("[GL-12D] RakSend %s peer=%p len=%lld id=0x%02x(#%u) pri=%llu rel=%llu ch=%llu to=%llx bcast=%llu win=%d [%s]", kind, (void*)regs[0], (long long)len, id, seen + 1,
       (unsigned long long)pri, (unsigned long long)rel, (unsigned long long)ch, (unsigned long long)guid, (unsigned long long)bc, (int)win, h);
    if (g_RnStacks.fetch_add(1) < 600) { char t[48]; snprintf(t, sizeof t, "RakSend id=0x%02x len=%lld", id, (long long)len); Stack2(t); }
}
static void Str(char* out, size_t cap, const char* p) {
    out[0] = 0; if (!p) { snprintf(out, cap, "(null)"); return; }
    char buf[121]; size_t got = SafeRead(buf, p, 120); if (!got) { snprintf(out, cap, "<bad %p>", p); return; }
    size_t i = 0; for (; i + 1 < cap && i < got && buf[i]; i++) out[i] = (buf[i] >= 32 && buf[i] < 127) ? buf[i] : '.'; out[i] = 0;
}
static std::unordered_map<std::string, std::pair<uint32_t, uint32_t>> g_ShimCnt; static std::mutex g_SM;
static void SecondTick() {
    uint64_t sec = (uint64_t)(Ms() / 1000.0), prev = g_LastSec.load();
    if (sec == prev || !g_LastSec.compare_exchange_strong(prev, sec)) return;
    for (int i = 0; i < kN; i++) {
        uint32_t c = g_H[i].secCalls.exchange(0), lg = g_H[i].secLogged.exchange(0);
        if (c > lg) Lf("SUMMARY %s @0x%llx: %u calls in last 1s (%u suppressed)", g_T[i].name, 0x140000000ull + g_T[i].rva, c, c - lg);
    }
    std::lock_guard<std::mutex> l(g_SM);
    for (auto& kv : g_ShimCnt) { if (kv.second.first > kv.second.second) Lf("SUMMARY shim:%s: %u calls in last 1s (%u suppressed)", kv.first.c_str(), kv.second.first, kv.second.first - kv.second.second); kv.second = {0, 0}; }
}
enum { F_ANIM = 1, F_LIFE = 2, F_RPC = 4, F_SEND = 8, F_RECV = 16, F_PROBE = 32, F_H5CTOR = 64, F_H5DTOR = 128, F_REBUILD = 256 };
static uint32_t g_Flag[kN];
static bool Pre(const char* n, const char* p) { return strncmp(n, p, strlen(p)) == 0; }
static void InitFlags() {
    for (int i = 0; i < kN; i++) { const char* n = g_T[i].name; uint32_t f = 0;
        if (Pre(n, "Anim_")) f |= F_ANIM; if (Pre(n, "Life_") || Pre(n, "Body_") || Pre(n, "Item_")) f |= F_LIFE; if (Pre(n, "Rpc")) f |= F_RPC;
        if (!strcmp(n, "Net_SockOverride_SendTo")) f |= F_SEND; if (!strcmp(n, "Net_SockOverride_RecvFrom")) f |= F_RECV; if (Pre(n, "P_")) f |= F_PROBE;
        if (!strcmp(n, "Life_Hitman5Ctor")) f |= F_H5CTOR; if (!strcmp(n, "Life_Hitman5Dtor")) f |= F_H5DTOR;
        if (Pre(n, "Life_ActorActivate") || Pre(n, "Life_ActorDeactivate") || Pre(n, "Life_Hitman5Activate") || !strcmp(n, "Ghost_DestCreate") || !strcmp(n, "Ghost_PlayerReplicaInit")) f |= F_REBUILD;
        g_Flag[i] = f; }
}
static std::atomic<uint32_t> g_ActSec[640];
static bool ActorBudget(int slot, uint32_t cap) {
    uint32_t sec = (uint32_t)(Ms() / 1000.0) & 0xFFFF, v = g_ActSec[slot].load();
    for (;;) { uint32_t s2 = v >> 16, c = v & 0xFFFF; uint32_t nv = (s2 == sec) ? ((sec << 16) | (c + 1)) : ((sec << 16) | 1);
        if ((s2 == sec) && c >= cap) return false; if (g_ActSec[slot].compare_exchange_weak(v, nv)) return true; }
}
struct NetDir { uint32_t n, bytes; double last, gmin, gmax, gsum; uint32_t gn; uint16_t sz[16]; uint32_t szc[16]; };
static NetDir g_Net[2]; static std::mutex g_NM; static double g_NetLastDump;
static void NetRec(int d, uint32_t len) {
    std::lock_guard<std::mutex> l(g_NM); double now = Ms(); NetDir& n = g_Net[d]; n.n++; n.bytes += len;
    if (n.last > 0) { double g = now - n.last; if (!n.gn || g < n.gmin) n.gmin = g; if (g > n.gmax) n.gmax = g; n.gsum += g; n.gn++; } n.last = now;
    int k = 0; for (; k < 16 && n.szc[k] && n.sz[k] != len; k++) {} if (k < 16) { n.sz[k] = (uint16_t)len; n.szc[k]++; }
    if (now - g_NetLastDump >= 5000) { g_NetLastDump = now;
        for (int dd = 0; dd < 2; dd++) { NetDir& m = g_Net[dd]; if (!m.n) continue; char b[600]; size_t o = 0;
            for (int j = 0; j < 16 && m.szc[j]; j++) o += snprintf(b + o, sizeof(b) - o, "%u:%u ", m.sz[j], m.szc[j]);
            Lf("NETSTAT %s 5s n=%u bytes=%u gapMs min=%.1f avg=%.1f max=%.1f sizes{%s}", dd ? "recv" : "send", m.n, m.bytes, m.gmin, m.gn ? m.gsum / m.gn : 0.0, m.gmax, b);
            double keep = m.last; memset(&m, 0, sizeof(m)); m.last = keep; } }
}
static bool Admit(int i) {
    SecondTick(); g_H[i].calls++; uint32_t c = ++g_H[i].secCalls;
    const bool win = Ms() < g_FullUntil.load();
    uint32_t lim = win ? (g_T[i].perFrame ? kWinLimitPF : kWinLimit) : (g_T[i].perFrame ? 3 : kPerSecLimit);
    if (!g_T[i].perFrame && (g_Flag[i] & F_LIFE) && lim < 200) lim = 200;
    if (c > lim) return false; g_H[i].secLogged++; return true;
}

struct ActorInfo { uintptr_t actor; int kind; int idx; char name[48]; std::atomic<uint32_t> sec; };
static ActorInfo g_Act[640]; static int g_ActN; static SRWLOCK g_AL = SRWLOCK_INIT;
struct ActorStage { uintptr_t actor; int kind; int idx; char name[48]; }; static ActorStage g_StAct[640]; static int g_StN;
static std::unordered_map<uintptr_t, int> g_StMap; static std::atomic<uint32_t> g_TagBusy{0};
static std::unordered_map<uintptr_t, int> g_PtrMap, g_MissCache; static std::mutex g_MissM;
static std::unordered_map<uintptr_t, int> g_Hitmen; static std::mutex g_HM; static std::atomic<int> g_RebuildReq{0};
static const char* KindName(int k) { return k == 1 ? "HERO" : k == 2 ? "GHOST" : k == 3 ? "GLAV" : "NPC"; }
static void MapAdd(uintptr_t p, int slot) {
    if (p < 0x10000 || p > 0x00007FFFFFFFFFFFull || (p >= 0x140000000ull && p < 0x146000000ull)) return;
    auto it = g_StMap.find(p); if (it == g_StMap.end()) g_StMap[p] = slot; else if (it->second != slot && it->second >= 0) it->second = -1;
}
static void MapScan(uintptr_t obj, size_t bytes, int slot) {
    uint64_t q[0x1200 / 8]; size_t n = SafeRead(q, (void*)obj, bytes > sizeof(q) ? sizeof(q) : bytes) / 8;
    for (size_t k = 0; k < n; k++) MapAdd(q[k], slot);
}

void SafeZStr(const void* zs, char* out, size_t cap) {
    if (!out || !cap) return; out[0] = 0;
    struct { uint32_t len; uint32_t pad; const char* d; } h{};
    if (!zs || SafeRead(&h, zs, sizeof(h)) != sizeof(h)) { snprintf(out, cap, "<bad zstr %p>", zs); return; }
    size_t n = h.len & 0x3fffffff; if (n >= cap) n = cap - 1; if (n > 120) n = 120;
    char b[128]; size_t got = n ? SafeRead(b, h.d, n) : 0;
    if (n && got != n) { snprintf(out, cap, "<bad data %p>", (const void*)h.d); return; }
    for (size_t i = 0; i < n; i++) out[i] = (b[i] >= 32 && b[i] < 127) ? b[i] : '.'; out[n] = 0;
}
size_t SafeCopy(void* dst, const void* src, size_t n) { return src ? SafeRead(dst, src, n) : 0; }
uint32_t TagBusyCount() { return g_TagBusy.load(); }
uint64_t SafeQ(const void* p) { uint64_t v = 0; if (p) SafeRead(&v, p, 8); return v; }
static uint64_t RdQ(uintptr_t a) { uint64_t v = 0; SafeRead(&v, (void*)a, 8); return v; }
void ActorsBegin() { g_StMap.clear(); g_StMap.reserve(1 << 16); g_StN = 0; }
void ActorAdd(void* a, int kind, const char* name) {
    if (!a || g_StN >= 640) return; int slot = g_StN++; ActorStage& ai = g_StAct[slot];
    ai.actor = (uintptr_t)a; ai.kind = kind; ai.idx = -1; SafeRead(&ai.idx, (uint8_t*)a + 0x119c, 4); if (ai.idx < -1 || ai.idx > 4096) ai.idx = -1;
    snprintf(ai.name, sizeof(ai.name), "%s", name ? name : "");
    g_StMap[ai.actor] = slot;
    MapScan(ai.actor, 0x1200, slot);
    for (uint32_t off : {0x88u, 0x10b8u, 0x11b8u}) {
        uintptr_t o = RdQ(ai.actor + off); if (!o) continue; MapAdd(o, slot); MapScan(o, 0x200, slot);
        if (off == 0x88) for (uint32_t o2 : {0x150u, 0xC8u, 0x18u}) { uintptr_t n = RdQ(o + o2); if (!n) continue; MapAdd(n, slot); MapScan(n, 0x200, slot); uintptr_t c = RdQ(n + 0x18); if (c) { MapAdd(c, slot); MapScan(c, 0x100, slot); } }
    }
}
static std::vector<std::pair<uintptr_t, int>> g_Ranges;
int ActorsEnd() {
    int n = g_StN; std::vector<std::pair<uintptr_t, int>> rg; rg.reserve(n); for (int k = 0; k < n; k++) rg.push_back({g_StAct[k].actor, k}); std::sort(rg.begin(), rg.end());
    AcquireSRWLockExclusive(&g_AL);
    g_PtrMap.swap(g_StMap); g_Ranges.swap(rg);
    for (int k = 0; k < n; k++) { ActorInfo& d = g_Act[k]; const ActorStage& a = g_StAct[k]; d.actor = a.actor; d.kind = a.kind; d.idx = a.idx; memcpy(d.name, a.name, sizeof(d.name)); d.sec = 0; }
    g_ActN = n;
    ReleaseSRWLockExclusive(&g_AL);
    { std::lock_guard<std::mutex> l(g_MissM); g_MissCache.clear(); }
    g_StMap.clear(); return n;
}
void HitmenSnapshot(void** out, int cap, int* n) { std::lock_guard<std::mutex> l(g_HM); *n = 0; for (auto& kv : g_Hitmen) if (*n < cap) out[(*n)++] = (void*)kv.first; }
bool TakeRebuildRequest() { return g_RebuildReq.exchange(0) != 0; }
static int Lookup(uintptr_t p, bool deep) {
    if (p < 0x10000) return -1; int r = -1;
    if (!TryAcquireSRWLockShared(&g_AL)) { g_TagBusy++; return -1; }
    auto it = g_PtrMap.find(p); if (it != g_PtrMap.end()) r = it->second;
    if (r < 0 && !g_Ranges.empty()) { auto ub = std::upper_bound(g_Ranges.begin(), g_Ranges.end(), std::make_pair(p, 0x7fffffff));
        if (ub != g_Ranges.begin()) { --ub; if (p - ub->first < 0x1200) r = ub->second; } }
    ReleaseSRWLockShared(&g_AL);
    if (r >= 0 || !deep) return r;
    { std::lock_guard<std::mutex> l(g_MissM); auto m = g_MissCache.find(p); if (m != g_MissCache.end()) return m->second; }
    uint64_t q[16]; size_t n = SafeRead(q, (void*)p, sizeof(q)) / 8;
    if (!TryAcquireSRWLockShared(&g_AL)) { g_TagBusy++; return -1; }
    for (size_t k = 0; k < n && r < 0; k++) { auto i2 = g_PtrMap.find(q[k]); if (i2 != g_PtrMap.end() && i2->second >= 0) r = i2->second; }
    ReleaseSRWLockShared(&g_AL);
    std::lock_guard<std::mutex> l(g_MissM); if (g_MissCache.size() < 200000) g_MissCache[p] = r; return r;
}
static void TagOf(int slot, char* out, size_t cap) {
    out[0] = 0; if (slot < 0 || slot >= 640) return;
    if (!TryAcquireSRWLockShared(&g_AL)) { g_TagBusy++; snprintf(out, cap, "{?busy}"); return; }
    if (slot < g_ActN) { const ActorInfo& a = g_Act[slot];
        if (a.kind == 0) snprintf(out, cap, "{NPC:%s#%d}", a.name, a.idx); else snprintf(out, cap, "{%s#%d}", KindName(a.kind), a.idx); }
    ReleaseSRWLockShared(&g_AL);
}
void TagPtr(const void* p, char* out, size_t cap) { TagOf(Lookup((uintptr_t)p, false), out, cap); }
static void FmtArgs(int i, const uint64_t* r, const uint64_t* stk, char* out, size_t cap, uint64_t ret, bool post) {
    const char* sp = g_T[i].spec; size_t o = 0; out[0] = 0;
    for (int a = 0; a < 4 && sp[a]; a++) {
        uint64_t v = a < 4 ? r[a] : stk[a - 4]; char t[300];
        switch (sp[a]) {
        case 'm': { char h[140]; Hex(h, sizeof(h), (void*)v, 64); snprintf(t, sizeof(t), "%p[%s]", (void*)v, h); } break;
        case 'f': if (!post) { float f; memcpy(&f, &r[6 + 2 * a], 4); snprintf(t, sizeof(t), "%g", f); } else snprintf(t, sizeof(t), "-"); break;
        case 'i': snprintf(t, sizeof(t), "%lld", (long long)(int32_t)v); break;
        case 's': { char s[130]; Str(s, sizeof(s), (const char*)v); snprintf(t, sizeof(t), "\"%s\"", s); } break;
        case 'b': { char h[70]; Hex(h, sizeof(h), (void*)v, a + 1 < 4 ? (uint32_t)r[a + 1] : 0); snprintf(t, sizeof(t), "%p[%s]", (void*)v, h); } break;
        case 'r': if (post) { char h[70]; Hex(h, sizeof(h), (void*)v, (int32_t)ret > 0 ? (uint32_t)ret : 0); snprintf(t, sizeof(t), "%p[%s]", (void*)v, h); } else snprintf(t, sizeof(t), "%p", (void*)v); break;
        default: snprintf(t, sizeof(t), "0x%llx", (unsigned long long)v);
        }
        o += snprintf(out + o, cap - o, "%sa%d=%s", a ? " " : "", a, t); if (o >= cap) break;
        if (sp[a] == 'x' || sp[a] == 'm') { int sl = Lookup(v, g_T[i].name[0] == 'A' && g_T[i].name[1] == 'n'); if (sl >= 0) { char tg[80]; TagOf(sl, tg, sizeof(tg)); o += snprintf(out + o, cap - o, "%s", tg); if (o >= cap) break; } }
    }
}
static thread_local int t_Depth;
static void FlushPre(double now) {
    std::lock_guard<std::mutex> l(g_RM); uint32_t n = g_RingN < 2048 ? g_RingN : 2048, k = 0;
    for (uint32_t j = 0; j < n; j++) { RingE& r = g_Ring[(g_RingN - n + j) & 2047]; if (r.t >= now - 10000.0 && r.s[0]) { Lf("PRE[%.1f] %s", r.t, r.s); k++; } r.s[0] = 0; }
    g_RingN = 0; if (k) Lf("PRE: flushed %u pre-roll lines (last 10 s)", k);
}
void OpenWindow(double ms, const char* why) {
    if (!g_F) return; double now = Ms(), u = now + ms, cur = g_FullUntil.load();
    while (u > cur && !g_FullUntil.compare_exchange_weak(cur, u)) {}
    Lf("WINDOW open %.0f ms (%s)", ms, why);
}
static thread_local int t_InLog;
static int g_IdxDestS4 = -1, g_IdxAspUpd = -1, g_IdxSpawn = -1;
static std::atomic<uint64_t> g_SpThis{0}, g_SpCalls{0}, g_SpTick{0}; static std::atomic<uint32_t> g_SpChosen{0};
static bool g_CaptureOn = false; static char g_CapRep[900];
bool CaptureActive() { return g_CaptureOn; }
const char* CaptureReport() { return g_CapRep; }
uint64_t SpawnSelectInfo(void** thisp, uint32_t* chosen, uint64_t* tick) { if (thisp) *thisp = (void*)g_SpThis.load(); if (chosen) *chosen = g_SpChosen.load(); if (tick) *tick = g_SpTick.load(); return g_SpCalls.load(); }
static std::atomic<uint64_t> g_GDest{0}, g_GAsp{0}, g_GDestTick{0}, g_GDestCalls{0}, g_GArg{0};
void* GhostDest() { return (void*)g_GDest.load(); }
void* GhostAspect() { return (void*)g_GAsp.load(); }
void* GhostArg() { return (void*)g_GArg.load(); }
static std::atomic<uint64_t> g_GRef{0}, g_GIf{0};
bool GhostCharacter(uint64_t* ref, uint64_t* iface) {
    const uint64_t r = g_GRef.load(); if (!r || GetTickCount64() - g_GDestTick.load() > 2500) return false;
    if (ref) *ref = r; if (iface) *iface = g_GIf.load(); return true;
}
uint64_t GhostDestLastTick() { return g_GDestTick.load(); }
uint64_t GhostDestCalls() { return g_GDestCalls.load(); }
void ResetGhostCapture() { g_GDest = 0; g_GAsp = 0; g_GDestTick = 0; g_GRef = 0; g_GIf = 0; }
size_t SafeReadPub(void* d, const void* s, size_t n) { return SafeRead(d, s, n); }
bool OriginalMatches(uint32_t rva, const uint8_t* ex, size_t n) {
    for (int i = 0; i < kN; i++) {
        if (g_T[i].rva != rva || !g_H[i].on || !g_H[i].tramp) continue;
        const size_t a = n < (size_t)g_T[i].len ? n : (size_t)g_T[i].len;
        if (memcmp(g_H[i].tramp, ex, a) != 0) return false;
        uint8_t tail[32]; if (n - a > sizeof(tail)) return false;
        if (n > a && SafeRead(tail, g_H[i].site + a, n - a) != n - a) return false;
        return n == a || memcmp(tail, ex + a, n - a) == 0;
    }
    return false;
}
extern "C" void GT_Pre(uint64_t i, uint64_t* regs, uint64_t* stk) {
    DWORD e = GetLastError(); t_Depth++;
    if ((int)i == g_IdxDestS4) { g_GDest = regs[0]; g_GArg = regs[1];
        uint64_t f[4] = {}; if (regs[0] > 0x10000 && regs[0] < 0x00007FFFFFFF0000ull && SafeRead(f, (const void*)(regs[0] + 0x18), 32) == 32) {
            const auto ok = [](uint64_t p) { return p > 0x10000 && p < 0x00007FFFFFFF0000ull && (p & 7) == 0; };
            if (ok(f[0]) && f[2] == f[0] && ok(f[3])) { g_GRef = f[0]; g_GIf = f[3]; }
        }
        g_GDestTick = GetTickCount64(); g_GDestCalls++; }
    else if ((int)i == g_IdxAspUpd) g_GAsp = regs[0];
    else if ((int)i == g_IdxSpawn) g_SpThis = regs[0];
    if (!g_F) { regs[4] = 0; SetLastError(e); return; }
    if (t_InLog) { regs[4] = 0; SetLastError(e); return; }
    struct G { G() { t_InLog++; } ~G() { t_InLog--; } } g_;
    if ((int)i == g_IdxRnData || (int)i == g_IdxRnBs || (int)i == g_IdxRnList) { RnSend((int)i, regs, stk); regs[4] = 0; SetLastError(e); return; }
    if (!strcmp(g_T[i].name, "UI_SetReadyExec")) { g_ReadyAt = Ms(); g_RwGen++; g_RwStacks = 0; memset(g_RwSeen, 0, sizeof g_RwSeen); Lf("[GL-12F] READY press: 3 s first-call/transition window open"); }
    if (InReadyWin() && i < 1024 && g_RwSeen[i] != g_RwGen.load()) { g_RwSeen[i] = g_RwGen.load(); g_RwLastRet[i] = 0xDEADBEEFDEADBEEFull;
        Lf("[GL-12F] first after ready +%.0f ms: %s a0=%llx a1=%llx a2=%llx a3=%llx", Ms() - g_ReadyAt.load(), g_T[i].name, (unsigned long long)regs[0], (unsigned long long)regs[1], (unsigned long long)regs[2], (unsigned long long)regs[3]);
        if (g_RwStacks.fetch_add(1) < 80) { char t[96]; snprintf(t, sizeof t, "first-after-ready %s", g_T[i].name); Stack2(t); } }
    if (!strcmp(g_T[i].name, "UI_SetReadyExec")) { OpenWindow(15000, "ready"); Lf("[GL-12D] READY press: window 15 s; lobby snapshot -> GlacierLink log"); LocalGhostSnap("UI_SetReadyExec"); Stack2("UI_SetReadyExec"); }
    if (g_T[i].name[0] == 'R' && g_T[i].name[1] == 'p' && g_T[i].name[2] == 'c') { FlushPre(Ms()); OpenWindow(10000, g_T[i].name); }
    if (g_T[i].name[0] == 'K' && g_T[i].name[1] == '_') { FlushPre(Ms()); OpenWindow(10000, g_T[i].name); }
    const uint32_t fl = g_Flag[i];
    if (fl & F_H5CTOR) { std::lock_guard<std::mutex> l(g_HM); g_Hitmen[regs[0]] = 1; g_RebuildReq = 1; }
    if (fl & F_H5DTOR) { std::lock_guard<std::mutex> l(g_HM); g_Hitmen.erase(regs[0]); g_RebuildReq = 1; }
    if (fl & F_REBUILD) g_RebuildReq = 1;
    bool adm;
    if (fl & F_ANIM) {
        int sl = Lookup(regs[0], true); const bool win = Ms() < g_FullUntil.load();
        if (sl >= 0 && g_Act[sl].kind != 0) { adm = Admit((int)i); if (!adm && ActorBudget(sl, win ? 60 : 10)) { adm = true; g_H[i].secLogged++; } }
        else if (sl >= 0) adm = ActorBudget(sl, win ? 5 : 1) && Admit((int)i);
        else adm = Admit((int)i);
    } else adm = Admit((int)i);
    if (!adm && g_T[i].perFrame && !(fl & F_PROBE) && g_H[i].secCalls.load() <= kWinLimitPF) {
        char a[300]; FmtArgs((int)i, regs, stk, a, sizeof(a), 0, false);
        std::lock_guard<std::mutex> l(g_RM); RingE& r = g_Ring[g_RingN++ & 2047]; r.t = Ms(); snprintf(r.s, sizeof(r.s), "> %s %s", g_T[i].name, a);
    }
    if (!strcmp(g_T[i].name, "Net_SockOverride_SendTo") && regs[2] >= 170 && regs[2] < 65536) { static std::atomic<int> s_Sb{0}; if (s_Sb++ < 300) { Lf("SENDBIG len=%llu", (unsigned long long)regs[2]); Stack("SendTo>=170", 0); } }
    if (adm && (!strncmp(g_T[i].name, "R_", 2) || !strcmp(g_T[i].name, "UI_SetReadyExec") || !strncmp(g_T[i].name, "MR_", 3))) { static std::atomic<int> s_St{0}; if (s_St++ < 400) Stack(g_T[i].name, 0); }
    if (adm) { char a[700]; FmtArgs((int)i, regs, stk, a, sizeof(a), 0, false); Lf("%*s> %s @0x%llx %s", (t_Depth - 1) * 2 > 20 ? 20 : (t_Depth - 1) * 2, "", g_T[i].name, 0x140000000ull + g_T[i].rva, a); regs[4] = 1;
        if (!strcmp(g_T[i].name, "K_DamageControlApply")) { char tg[96]; TagOf(Lookup(regs[0] - 0x11b0, true), tg, sizeof(tg));
            Lf("  dmgctl actor=%p%s type=%d sub=%d a3=0x%llx a5=0x%llx item=0x%llx setpiece=0x%llx", (void*)(regs[0] - 0x11b0), tg, (int)regs[1], (int)regs[2], (unsigned long long)regs[3], (unsigned long long)RdQ((uintptr_t)stk), (unsigned long long)RdQ((uintptr_t)stk + 8), (unsigned long long)RdQ((uintptr_t)stk + 16)); }
        if (fl & F_RPC) { uint64_t q = RdQ(regs[1] + 8); char h[300]; Hex(h, sizeof(h), (void*)q, 128); Lf("  rpcpayload %s *(a1+8)=%p [%s]", g_T[i].name, (void*)q, h);
            for (int r = 2; r <= 3; r++) { char h2[300]; Hex(h2, sizeof(h2), (void*)regs[r], 128); uint64_t p0 = RdQ(regs[r]), p8 = RdQ(regs[r] + 8);
                char h3[200]; Hex(h3, sizeof(h3), (void*)p8, 64); Lf("  rpcpayload %s a%d=%p [%s] *(a%d+0)=%p *(a%d+8)=%p [%s]", g_T[i].name, r, (void*)regs[r], h2, r, (void*)p0, r, (void*)p8, h3); } } }
    else regs[4] = 0;
    SetLastError(e);
}
extern "C" void GT_Post(uint64_t i, uint64_t ret, uint64_t* regs) {
    DWORD e = GetLastError();
    if ((int)i == g_IdxSpawn) { uint32_t c = 0; if (SafeRead(&c, (const uint8_t*)g_SpThis.load() + 0x170, 4) == 4) g_SpChosen = c; g_SpTick = GetTickCount64(); g_SpCalls++; }
    if (!g_F) { t_Depth--; SetLastError(e); return; }
    if (i < 1024 && !t_InLog && InReadyWin() && g_RwSeen[i] == g_RwGen.load() && g_RwLastRet[i] != ret) {
        t_InLog++; Lf("[GL-12F] ret change +%.0f ms: %s 0x%llx -> 0x%llx", Ms() - g_ReadyAt.load(), g_T[i].name, (unsigned long long)g_RwLastRet[i], (unsigned long long)ret);
        g_RwLastRet[i] = ret; t_InLog--; }
    if ((g_Flag[i] & (F_SEND | F_RECV)) && !t_InLog && (int64_t)ret > 0 && (int64_t)ret < 65536) { t_InLog++; NetRec((g_Flag[i] & F_RECV) ? 1 : 0, (uint32_t)ret); t_InLog--; }
    if (regs[4] && !t_InLog) { t_InLog++; const char* sp = g_T[i].spec; char a[700] = ""; if (strchr(sp, 'r')) FmtArgs((int)i, regs, nullptr, a, sizeof(a), ret, true);
        Lf("%*s< %s ret=0x%llx %s", (t_Depth - 1) * 2 > 20 ? 20 : (t_Depth - 1) * 2, "", g_T[i].name, (unsigned long long)ret, a); t_InLog--; }
    t_Depth--; SetLastError(e);
}

static uint8_t* AllocNear(uint8_t* base, size_t sz) {
    SYSTEM_INFO si; GetSystemInfo(&si); uintptr_t g = si.dwAllocationGranularity;
    for (uintptr_t a = ((uintptr_t)base & ~(g - 1)) - g; a > (uintptr_t)base - 0x70000000ull; a -= g)
        if (void* p = VirtualAlloc((void*)a, sz, MEM_RESERVE | MEM_COMMIT, PAGE_EXECUTE_READWRITE)) return (uint8_t*)p;
    return nullptr;
}
struct Emit { uint8_t* p; void b(std::initializer_list<uint8_t> l) { for (auto x : l) *p++ = x; } void q(uint64_t v) { memcpy(p, &v, 8); p += 8; } void d(uint32_t v) { memcpy(p, &v, 4); p += 4; } };
static const uint32_t FR = 0x1F8;
static uint8_t* g_Code; static RUNTIME_FUNCTION g_RF[kN]; static bool g_RFAdded;
static void StQ(Emit& e, int r, uint32_t off) { e.b({(uint8_t)(0x48 | (r >= 8 ? 4 : 0)), 0x89, (uint8_t)(0x84 | ((r & 7) << 3)), 0x24}); e.d(off); }
static void LdQ(Emit& e, int r, uint32_t off) { e.b({(uint8_t)(0x48 | (r >= 8 ? 4 : 0)), 0x8B, (uint8_t)(0x84 | ((r & 7) << 3)), 0x24}); e.d(off); }
static void StX(Emit& e, int x, uint32_t off) { e.b({0xF3, 0x0F, 0x7F, (uint8_t)(0x84 | ((x & 7) << 3)), 0x24}); e.d(off); }
static void LdX(Emit& e, int x, uint32_t off) { e.b({0xF3, 0x0F, 0x6F, (uint8_t)(0x84 | ((x & 7) << 3)), 0x24}); e.d(off); }
enum { RAX = 0, RCX = 1, RDX = 2, R8 = 8, R9 = 9, R10 = 10, R11 = 11 };
static const uint32_t XIN[6] = {0x90, 0xA0, 0xB0, 0xC0, 0xF0, 0x100};
static const uint32_t XOUT[6] = {0x90, 0x140, 0x150, 0x160, 0x170, 0x180};

static uint8_t* BuildStub(Emit& e, int i, uint8_t* tramp) {
    uint8_t* s = e.p;
    e.b({0x48, 0x81, 0xEC}); e.d(FR);
    StQ(e, RCX, 0x60); StQ(e, RDX, 0x68); StQ(e, R8, 0x70); StQ(e, R9, 0x78);
    StQ(e, R10, 0xD8); StQ(e, R11, 0xE0); StQ(e, RAX, 0xE8);
    for (int x = 0; x < 6; x++) StX(e, x, XIN[x]);
    e.b({0x48, 0xB9}); e.q(i);
    e.b({0x48, 0x8D, 0x54, 0x24, 0x60});
    e.b({0x4C, 0x8D, 0x84, 0x24}); e.d(FR + 0x28);
    e.b({0x48, 0xB8}); e.q((uint64_t)&GT_Pre); e.b({0xFF, 0xD0});
    for (int k = 0; k < 8; k++) { LdQ(e, RAX, FR + 0x28 + 8 * k); e.b({0x48, 0x89, 0x44, 0x24, (uint8_t)(0x20 + 8 * k)}); }
    for (int x = 0; x < 6; x++) LdX(e, x, XIN[x]);
    LdQ(e, RCX, 0x60); LdQ(e, RDX, 0x68); LdQ(e, R8, 0x70); LdQ(e, R9, 0x78);
    LdQ(e, R10, 0xD8); LdQ(e, R11, 0xE0);
    LdQ(e, RAX, 0xE8);
    e.b({0xFF, 0x15, 0x02, 0x00, 0x00, 0x00, 0xEB, 0x08}); e.q((uint64_t)tramp);
    StQ(e, RAX, 0xD0);
    StQ(e, RCX, 0x110); StQ(e, RDX, 0x118); StQ(e, R8, 0x120); StQ(e, R9, 0x128); StQ(e, R10, 0x130); StQ(e, R11, 0x138);
    for (int x = 0; x < 6; x++) StX(e, x, XOUT[x]);
    e.b({0x48, 0xB9}); e.q(i); e.b({0x48, 0x89, 0xC2});
    e.b({0x4C, 0x8D, 0x44, 0x24, 0x60});
    e.b({0x48, 0xB8}); e.q((uint64_t)&GT_Post); e.b({0xFF, 0xD0});
    for (int x = 0; x < 6; x++) LdX(e, x, XOUT[x]);
    LdQ(e, RCX, 0x110); LdQ(e, RDX, 0x118); LdQ(e, R8, 0x120); LdQ(e, R9, 0x128); LdQ(e, R10, 0x130); LdQ(e, R11, 0x138);
    LdQ(e, RAX, 0xD0);
    e.b({0x48, 0x81, 0xC4}); e.d(FR); e.b({0xC3});
    return s;
}
void Install() {
    if (g_Code) return;
    const bool full = Enabled();
    QueryPerformanceFrequency(&g_Freq); QueryPerformanceCounter(&g_T0); InitFlags();
    if (full) {
    char path[MAX_PATH]; GetModuleFileNameA(nullptr, path, MAX_PATH); if (char* s = strrchr(path, '\\')) *s = 0;
    char dir[MAX_PATH]; snprintf(dir, sizeof(dir), "%s\\mods\\GlacierLink", path); CreateDirectoryA(dir, nullptr);
    char f[MAX_PATH]; snprintf(f, sizeof(f), "%s\\ghosttrace_%lu.log", dir, GetCurrentProcessId());
    g_F = _fsopen(f, "a", _SH_DENYNO);
    }
    SYSTEMTIME st; GetLocalTime(&st);
    Lf("GhostTrace start %04d-%02d-%02d %02d:%02d:%02d local, pid %lu, cmdline: %s", st.wYear, st.wMonth, st.wDay, st.wHour, st.wMinute, st.wSecond, GetCurrentProcessId(), GetCommandLineA());
    uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr);
    g_Code = AllocNear(base, 0x80000); if (!g_Code) { Lf("GhostTrace: no near memory; tracing disabled"); return; }
    g_CodeBase = g_Code;
    uint8_t* ui = g_Code; ui[0] = 1; ui[1] = 7; ui[2] = 2; ui[3] = 0; ui[4] = 7; ui[5] = 0x01; *(uint16_t*)(ui + 6) = FR / 8;
    Emit e{g_Code + 16}; int ok = 0;
    for (int i = 0; i < kN; i++) { if (!strcmp(g_T[i].name, "P_Vs_CharacterGhostDestination_s4")) g_IdxDestS4 = i; if (!strcmp(g_T[i].name, "Ghost_AspectUpdate")) g_IdxAspUpd = i; if (!strcmp(g_T[i].name, "Vs_SpawnSelect")) g_IdxSpawn = i; if (!strcmp(g_T[i].name, "RN_SendBitStream")) g_IdxRnBs = i; if (!strcmp(g_T[i].name, "RN_SendData")) g_IdxRnData = i; if (!strcmp(g_T[i].name, "RN_SendList")) g_IdxRnList = i; }
    Lf("12a: ghost capture idx dest_s4=%d aspectUpdate=%d spawnSelect=%d", g_IdxDestS4, g_IdxAspUpd, g_IdxSpawn);
    int rl = snprintf(g_CapRep, sizeof(g_CapRep), "mode=%s idx dest_s4=%d aspect=%d spawn=%d;", full ? "full-trace" : "capture-only", g_IdxDestS4, g_IdxAspUpd, g_IdxSpawn);
    for (int i = 0; i < kN; i++) {
        Target& t = g_T[i]; uint8_t* site = base + t.rva;
        if (!full && i != g_IdxDestS4 && i != g_IdxAspUpd && i != g_IdxSpawn) continue;
        if (memcmp(site, t.bytes, t.len) != 0) { if (rl > 0 && rl < (int)sizeof(g_CapRep)) rl += snprintf(g_CapRep + rl, sizeof(g_CapRep) - rl, " SKIP %s(prologue mismatch)", t.name); char h[70]; Hex(h, sizeof(h), site, t.len); Lf("SKIP %s @0x%llx: prologue mismatch (%s)", t.name, 0x140000000ull + t.rva, h); continue; }
        uint8_t* tramp = e.p; memcpy(tramp, t.bytes, t.len);
        bool bad = false;
        for (int r = 0; r < t.nrel; r++) {
            int32_t disp; memcpy(&disp, t.bytes + t.rel[r].dispOff, 4);
            int64_t target = (int64_t)(site + t.rel[r].insEnd) + disp, nd = target - (int64_t)(tramp + t.rel[r].insEnd);
            if (nd != (int32_t)nd) bad = true; int32_t nd32 = (int32_t)nd; memcpy(tramp + t.rel[r].dispOff, &nd32, 4);
        }
        if (bad) { Lf("SKIP %s: reloc out of range", t.name); continue; }
        e.p += t.len; e.b({0xFF, 0x25, 0, 0, 0, 0}); e.q((uint64_t)(site + t.len));
        while ((uintptr_t)e.p & 15) *e.p++ = 0xCC;
        uint8_t* stub = BuildStub(e, i, tramp);
        g_RF[ok].BeginAddress = (DWORD)(stub - g_Code); g_RF[ok].EndAddress = (DWORD)(e.p - g_Code); g_RF[ok].UnwindData = 0;
        while ((uintptr_t)e.p & 15) *e.p++ = 0xCC;
        g_H[i].site = site; g_H[i].tramp = tramp; ok++;
    }
    g_RFAdded = RtlAddFunctionTable(g_RF, ok, (DWORD64)g_Code);
    FlushInstructionCache(GetCurrentProcess(), g_Code, 0x80000);
    int k = 0;
    for (int i = 0; i < kN; i++) {
        if (!g_H[i].site) continue; uint8_t* stub = g_Code + g_RF[k++].BeginAddress; DWORD old;
        if (!VirtualProtect(g_H[i].site, 14, PAGE_EXECUTE_READWRITE, &old)) { Lf("SKIP %s: VirtualProtect", g_T[i].name); continue; }
        uint8_t j[14] = {0xFF, 0x25, 0, 0, 0, 0}; memcpy(j + 6, &stub, 8); memcpy(g_H[i].site, j, 14);
        VirtualProtect(g_H[i].site, 14, old, &old); FlushInstructionCache(GetCurrentProcess(), g_H[i].site, 14);
        g_H[i].on = true; if ((i == g_IdxDestS4 || i == g_IdxAspUpd || i == g_IdxSpawn) && rl > 0 && rl < (int)sizeof(g_CapRep)) rl += snprintf(g_CapRep + rl, sizeof(g_CapRep) - rl, " HOOK %s", g_T[i].name); Lf("HOOK %-38s @0x%llx (%d-byte prologue, %d reloc)", g_T[i].name, 0x140000000ull + g_T[i].rva, g_T[i].len, g_T[i].nrel);
    }
    Lf("GhostTrace: %d/%d hooks active", ok, kN);
    g_CaptureOn = g_IdxDestS4 >= 0 && g_H[g_IdxDestS4].on;
}
void Shutdown() {
    if (!g_Code) return;
    for (int i = 0; i < kN; i++) if (g_H[i].on) { DWORD old; VirtualProtect(g_H[i].site, 14, PAGE_EXECUTE_READWRITE, &old); memcpy(g_H[i].site, g_T[i].bytes, 14); VirtualProtect(g_H[i].site, 14, old, &old); g_H[i].on = false; }
    FlushInstructionCache(GetCurrentProcess(), nullptr, 0);
    Lf("GhostTrace: hooks removed (stub memory kept for in-flight calls)");
}
void ReadyMark(const char* what, bool isLoad) {
    if (!g_F || t_InLog) return; t_InLog++;
    if (isLoad) g_LoadAt = Ms();
    Lf("[GL-12F] %s at ready%+.0f ms", what, Ms() - g_ReadyAt.load()); Stack2(what); t_InLog--;
}
void Event(const char* fmt, ...) {
    if (!g_F) return; char b[1300]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a); Lf("ev:%s", b);
}
void Shim(const char* name, const void* p, size_t n, const char* fmt, ...) {
    if (!g_F) return; SecondTick();
    if (!strcmp(name, "SendP2PPacket") || !strcmp(name, "ReadP2PPacket")) {
        static std::atomic<double> s_Last{0}; const double now = Ms(), prev = s_Last.exchange(now);
        if (prev > 0 && now - prev > 700) Lf("[GL-12D] p2p quiet gap %.0f ms ended by %s len=%zu", now - prev, name, n);
        if (n == 50 && name[0] == 'R') { Lf("[GL-12D] p2p 50 B in (peer ready/unready msg)"); OpenWindow(15000, "peer50"); LocalGhostSnap("peer 50 B"); }
        if (n >= 170 && n <= 190 && name[0] == 'S') Lf("[GL-12D] p2p START-SIZED send len=%zu (see RakSend lines just before)", n);
        if (n >= 170 && n <= 190 && name[0] == 'R') Lf("[GL-12D] p2p START-SIZED receive len=%zu", n);
    }
    { std::lock_guard<std::mutex> l(g_SM); auto& c = g_ShimCnt[name]; c.first++; if (c.first > kPerSecLimit) return; c.second++; }
    char b[700]; va_list a; va_start(a, fmt); vsnprintf(b, sizeof(b), fmt, a); va_end(a);
    char h[70] = ""; if (p) Hex(h, sizeof(h), p, n);
    if (p) Lf("shim:%s %s len=%zu [%s]", name, b, n, h); else Lf("shim:%s %s", name, b);
}
}
