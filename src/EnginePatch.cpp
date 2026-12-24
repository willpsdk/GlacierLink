#include <intrin.h>
#include "GameAddress.h"
#include "EnginePatch.h"
#include "FileLog.h"
#include "GhostTrace.h"
#include <Windows.h>
#include <cstring>
#include <cstdint>
#include <cstdio>
namespace GL {
static uint8_t* EmitAbsJmp(uint8_t* p, uint64_t tgt) { p[0] = 0xFF; p[1] = 0x25; memset(p + 2, 0, 4); memcpy(p + 6, &tgt, 8); return p + 14; }

static const uint32_t kSkipMgr = 0x30d7840_rva, kSkipVt = 0x1d59fe8_rva, kSkipVf7 = 0x4f3fb0_rva, kSkipReq = 0x2e7b10_rva;
static const uint8_t kSkipReqExpect[6] = { 0x40,0x53,0x48,0x83,0xEC,0x40 };
using SkipVf7Fn = void(*)(void*, const void*, const void*);
static SkipVf7Fn g_SkipOrig = nullptr; static void** g_SkipSlot = nullptr; static char g_SkipStatus[128] = "not installed";
static volatile LONG g_SkipMode = 0, g_SkipHostPending = 0, g_SkipBlocked = 0, g_SkipObserved = 0;
static bool g_SkipApplyingRemote = false;
static bool IsSkipRequestPin(const void* pin) {
    __try {
        const uint32_t len = *(const uint32_t*)pin & 0x3FFFFFFF; const char* c = *(const char* const*)((const uint8_t*)pin + 8);
        return len == 11 && c && memcmp(c, "SkipRequest", 11) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void SkipVf7Hook(void* th, const void* pin, const void* data) {
    if (pin && IsSkipRequestPin(pin)) {
        InterlockedIncrement(&g_SkipObserved);
        if (g_SkipMode == 2 && !g_SkipApplyingRemote) { InterlockedIncrement(&g_SkipBlocked); return; }
        if (g_SkipMode == 1) InterlockedIncrement(&g_SkipHostPending);
    }
    g_SkipOrig(th, pin, data);
}
bool InstallSkipHook() {
    if (g_SkipSlot) return true;
    uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr);
    void** slot = (void**)(base + kSkipVt + 7 * 8);
    __try {
        void* mgrVt = *(void**)(base + kSkipMgr);
        const bool bad = *slot != (void*)(base + kSkipVf7) || (mgrVt && mgrVt != (void*)(base + kSkipVt)) ||
                         memcmp(base + kSkipReq, kSkipReqExpect, 6) != 0;
        if (bad) {
            strcpy_s(g_SkipStatus, "bytes/vtable mismatch -> skip sync disabled"); FileLog("skip hook: %s", g_SkipStatus); return false;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { strcpy_s(g_SkipStatus, "unreadable"); return false; }
    DWORD old;
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) { strcpy_s(g_SkipStatus, "VirtualProtect failed"); return false; }
    g_SkipOrig = (SkipVf7Fn)*slot;
    InterlockedExchangePointer(slot, (void*)&SkipVf7Hook);
    VirtualProtect(slot, 8, old, &old);
    g_SkipSlot = slot;
    strcpy_s(g_SkipStatus, "active (ZHM5SequenceSkipManager vf7)");
    FileLog("skip hook: %s", g_SkipStatus);
    return true;
}
void RemoveSkipHook() {
    if (!g_SkipSlot) return;
    DWORD old;
    if (VirtualProtect(g_SkipSlot, 8, PAGE_READWRITE, &old)) { InterlockedExchangePointer(g_SkipSlot, (void*)g_SkipOrig); VirtualProtect(g_SkipSlot, 8, old, &old); }
    g_SkipSlot = nullptr; strcpy_s(g_SkipStatus, "removed");
}
void SetSkipMode(int m) { InterlockedExchange(&g_SkipMode, m); }
unsigned TakeHostSkips() { return (unsigned)InterlockedExchange(&g_SkipHostPending, 0); }
unsigned SkipBlockedCount() { return (unsigned)g_SkipBlocked; }
const char* SkipHookStatus() { return g_SkipStatus; }
int ActiveSkippables() {
    uint8_t* mgr = (uint8_t*)GetModuleHandleA(nullptr) + kSkipMgr;
    __try {
        const uint64_t fl = *(uint64_t*)(mgr + 0x18);
        uint64_t* b; uint64_t* e;
        if ((fl >> 62) & 1) { b = (uint64_t*)(mgr + 8); e = b + (fl & 0xFF) * 2; }
        else { b = *(uint64_t**)(mgr + 8); e = *(uint64_t**)(mgr + 0x10); }
        if (!b || e < b || e - b > 512) return 0;
        int n = 0;
        for (uint64_t* p = b; p < e; p += 2) { const uint8_t* ent = (const uint8_t*)p[1]; if (ent && ent[0x18]) ++n; }
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
static int CallSkipReq(void* fn) { __try { ((void(*)())fn)(); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
bool ApplyRemoteSkip() {
    if (!g_SkipSlot) return false;
    g_SkipApplyingRemote = true;
    const int ok = CallSkipReq((uint8_t*)GetModuleHandleA(nullptr) + kSkipReq);
    g_SkipApplyingRemote = false;
    FileLog("skip: replayed host skip via FUN_1402d0df0 %s", ok ? "ok" : "SEH");
    return ok != 0;
}
}

#include "FileLog.h"
namespace GL {
using StartFn = void(*)(void*, void*, void*, void*);
static StartFn g_TrampA = nullptr, g_TrampB = nullptr;
static char g_ProbeStatus[128] = "not installed";
static volatile LONG g_ProbeHits = 0;
static void ProbeDump(const char* tag, void* a, void* b, void* c, void* d, void* ret) {
    const uint64_t base = (uint64_t)GetModuleHandleA(nullptr);
    auto rva = [&](uint64_t v) -> long long { return (v > base && v < base + 0x5000000) ? (long long)(v - base) : -1; };
    __try {
        uint64_t* q = (uint64_t*)b; const char* cid = (q && q[1]) ? (const char*)q[1] : "";
        char id[80] = {}; for (int i = 0; i < 79 && cid[i]; ++i) id[i] = cid[i];
        FileLog("PROBE %s: ret=+0x%llX a1=%p (a1-0xF8 vt=+0x%llX) id='%s' len=0x%llX", tag, rva((uint64_t)ret), a,
                a ? rva(*(uint64_t*)((uint8_t*)a - 0xF8)) : -1, id, q ? q[0] : 0);
        for (int k = 0; k < 2; ++k) {
            uint64_t* f = (uint64_t*)(k ? d : c);
            if (!f) continue;
            FileLog("PROBE %s cb%d @%p: %016llX %016llX %016llX %016llX %016llX %016llX %016llX %016llX (vt0=+0x%llX)", tag, k, f,
                    f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], rva(f[0]));
        }
        if (a) { uint64_t* s = (uint64_t*)a; FileLog("PROBE %s a1[0..3]: %016llX %016llX %016llX %016llX (vt?=+0x%llX)", tag, s[0], s[1], s[2], s[3], rva(s[0])); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("PROBE %s: fault while dumping", tag); }
    InterlockedIncrement(&g_ProbeHits);
}
static void ProbeA(void* a, void* b, void* c, void* d) { ProbeDump("a461c0", a, b, c, d, _ReturnAddress()); g_TrampA(a, b, c, d); }
static void ProbeB(void* a, void* b, void* c, void* d) { ProbeDump("b39290", a, b, c, d, _ReturnAddress()); g_TrampB(a, b, c, d); }
static bool HookSite(uint64_t rva, const uint8_t* expect, size_t n, void* hook, StartFn* tramp) {
    uint8_t* p = (uint8_t*)GetModuleHandleA(nullptr) + rva;
    if (memcmp(p, expect, n) != 0) return false;
    uint8_t* t = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return false;
    memcpy(t, p, n); EmitAbsJmp(t + n, (uint64_t)(p + n));
    DWORD old; if (!VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old)) return false;
    *tramp = (StartFn)t;
    uint8_t buf[32]; memset(buf, 0x90, n); EmitAbsJmp(buf, (uint64_t)hook); memcpy(p, buf, n);
    VirtualProtect(p, n, old, &old); FlushInstructionCache(GetCurrentProcess(), p, n);
    return true;
}
bool HookPrologue(unsigned rva, const unsigned char* expect, size_t n, void* hook, void** original) { return n >= 14 && n <= 32 && HookSite(rva, expect, n, hook, (StartFn*)original); }
using AiMayRunFn = uint64_t(*)();
static AiMayRunFn g_AiMayRunOrig = nullptr;
static volatile LONG g_AiHoldArmed = 0, g_AiLoadSeen = 0; static volatile LONG64 g_AiHoldSince = 0, g_AiPlaySince = 0;
static const uint32_t kEngineLoadState = 0x30da4a8_rva;
static const LONG64 kAiSettleMs = 250, kAiHoldMaxMs = 15000;
static uint64_t AiMayRunHook() {
    const uint64_t r = g_AiMayRunOrig();
    if (!g_AiHoldArmed) return r;
    const int state = *(volatile int*)((uint8_t*)GetModuleHandleA(nullptr) + kEngineLoadState);
    if (state != 10) InterlockedExchange(&g_AiLoadSeen, 1);
    if (!g_AiLoadSeen) return r;
    if (state < 8) { InterlockedExchange64(&g_AiHoldSince, 0); InterlockedExchange64(&g_AiPlaySince, 0); }
    if (!(r & 0xff)) return r;
    const LONG64 now = (LONG64)GetTickCount64();
    if (InterlockedCompareExchange64(&g_AiHoldSince, now, 0) == 0) FileLog("[GL-AIH] NPC AI held: engine load state %d, waiting for the scene to play", state);
    if (state == 10) InterlockedCompareExchange64(&g_AiPlaySince, now, 0);
    const LONG64 held = now - g_AiHoldSince; const bool settled = g_AiPlaySince && now - g_AiPlaySince >= kAiSettleMs, capped = held >= kAiHoldMaxMs;
    if (!settled && !capped) return 0;
    if (InterlockedExchange(&g_AiHoldArmed, 0)) FileLog("[GL-AIH] NPC AI released after %lld ms (state %d, scene playing for %lld ms)%s", (long long)held, state,
        (long long)(g_AiPlaySince ? now - g_AiPlaySince : 0), settled ? "" : " - SAFETY CAP, the scene never reached play");
    return r;
}
void ArmAiHold(bool on) {
    if (!g_AiMayRunOrig) return;
    InterlockedExchange(&g_AiHoldArmed, 0); InterlockedExchange(&g_AiLoadSeen, 0); InterlockedExchange64(&g_AiHoldSince, 0); InterlockedExchange64(&g_AiPlaySince, 0);
    if (on) InterlockedExchange(&g_AiHoldArmed, 1);
}
bool InstallAiHold() {
    if (g_AiMayRunOrig) return true;
    static const uint8_t E[] = {0x48,0x89,0x5C,0x24,0x18, 0x55, 0x48,0x83,0xEC,0x30, 0x48,0x8B,0x15,0xAF,0xE1,0xFF,0x02};
    static const uint8_t S[] = {0x8B,0x05,0xF7,0xDB,0xF6,0x02, 0x83,0xC0,0xF8, 0x83,0xF8,0x02};
    uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr); uint8_t* p = base + 0x16c7e0_rva;
    const uint8_t* s = base + 0x16c8ab_rva;
    if (memcmp(p, E, 13) != 0 || memcmp(s, S, 2) != 0 || memcmp(s + 6, S + 6, sizeof S - 6) != 0) { FileLog("[GL-AIH] NPC start hold: byte mismatch, not installed"); return false; }
    uint8_t* t = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return false;
    uint8_t* w = t; memcpy(w, p, 10); w += 10;
    int32_t d; memcpy(&d, p + 13, 4); const uint64_t global = (uint64_t)(p + 17 + d);
    *w++ = 0x48; *w++ = 0xBA; memcpy(w, &global, 8); w += 8;
    *w++ = 0x48; *w++ = 0x8B; *w++ = 0x12;
    EmitAbsJmp(w, (uint64_t)(p + sizeof E));
    DWORD old; if (!VirtualProtect(p, sizeof E, PAGE_EXECUTE_READWRITE, &old)) { VirtualFree(t, 0, MEM_RELEASE); return false; }
    g_AiMayRunOrig = (AiMayRunFn)t;
    uint8_t buf[sizeof E]; memset(buf, 0x90, sizeof buf); EmitAbsJmp(buf, (uint64_t)&AiMayRunHook); memcpy(p, buf, sizeof buf);
    VirtualProtect(p, sizeof E, old, &old); FlushInstructionCache(GetCurrentProcess(), p, sizeof E);
    FileLog("[GL-AIH] NPC start hold installed (exe+0x16C7E0)");
    return true;
}
using BodyBusyFn = uint64_t(*)(void*);
static BodyBusyFn g_BodyBusyOrig = nullptr;
static volatile LONG g_WalkArmed = 0, g_WalkSeenLoad = 0, g_WalkHeld = 0; static volatile LONG64 g_WalkPlaySince = 0, g_WalkFirst = 0;
static const uint64_t kWalkSettleMs = 500, kWalkMaxMs = 20000;
static const uint32_t kActMoveBegin = 0x6ae430_rva, kActMoveEnd = 0x6af490_rva;
static uint64_t BodyBusyHook(void* actor) {
    const uint64_t r = g_BodyBusyOrig(actor);
    if (!g_WalkArmed || (r & 0xff)) return r;
    const uint64_t from = (uint64_t)_ReturnAddress() - (uint64_t)GetModuleHandleA(nullptr);
    if (from < kActMoveBegin || from >= kActMoveEnd) return r;
    const LONG64 now = (LONG64)GetTickCount64(), since = g_WalkPlaySince;
    InterlockedCompareExchange64(&g_WalkFirst, now, 0);
    const bool settled = since && now - since >= (LONG64)kWalkSettleMs, capped = now - g_WalkFirst >= (LONG64)kWalkMaxMs;
    if (!settled && !capped) { InterlockedIncrement(&g_WalkHeld); return 1; }
    if (InterlockedExchange(&g_WalkArmed, 0)) FileLog("[GL-WAIT] activity walks released %lld ms after the first one asked (scene playing for %lld ms, %ld waits)%s",
        (long long)(now - g_WalkFirst), (long long)(since ? now - since : 0), g_WalkHeld, settled ? "" : " - SAFETY CAP");
    return r;
}
void ArmWalkWait(bool on) {
    if (!g_BodyBusyOrig) return;
    InterlockedExchange(&g_WalkArmed, 0); InterlockedExchange(&g_WalkSeenLoad, 0); InterlockedExchange(&g_WalkHeld, 0);
    InterlockedExchange64(&g_WalkPlaySince, 0); InterlockedExchange64(&g_WalkFirst, 0);
    if (on) InterlockedExchange(&g_WalkArmed, 1);
}
void WalkWaitStage(int st, int playing) {
    if (!g_WalkArmed || st < 0) return;
    if (st < playing) { InterlockedExchange(&g_WalkSeenLoad, 1); InterlockedExchange64(&g_WalkPlaySince, 0); }
    else if (g_WalkSeenLoad) InterlockedCompareExchange64(&g_WalkPlaySince, (LONG64)GetTickCount64(), 0);
}
bool InstallWalkWait() {
    static const uint8_t E[14] = {0x40,0x53, 0x48,0x83,0xEC,0x40, 0x48,0x83,0xB9,0x58,0x01,0x00,0x00,0x00};
    const bool ok = HookSite(0x15a3b0_rva, E, sizeof E, (void*)&BodyBusyHook, (StartFn*)&g_BodyBusyOrig);
    FileLog("[GL-WAIT] activity walk wait %s", ok ? "installed" : "byte mismatch, not installed"); return ok;
}
bool InstallContractProbe() {
    static const uint8_t A[] = {0x4C,0x89,0x4C,0x24,0x20, 0x4C,0x89,0x44,0x24,0x18, 0x48,0x89,0x54,0x24,0x10, 0x48,0x89,0x4C,0x24,0x08};
    static const uint8_t B[] = {0x48,0x8B,0xC4, 0x55, 0x56, 0x41,0x55, 0x48,0x8D,0xA8,0x48,0xFF,0xFF,0xFF};
    const bool a = HookSite(0xa2a950_rva, A, sizeof(A), (void*)&ProbeA, &g_TrampA);
    const bool b = HookSite(0xb570b0_rva, B, sizeof(B), (void*)&ProbeB, &g_TrampB);
    sprintf_s(g_ProbeStatus, "a461c0=%s b39290=%s", a ? "hooked" : "byte mismatch", b ? "hooked" : "byte mismatch");
    FileLog("contract probe: %s", g_ProbeStatus);
    return a || b;
}

const char* ContractProbeStatus() { return g_ProbeStatus; }
unsigned ContractProbeHits() { return (unsigned)g_ProbeHits; }
}

#include <functional>
#include <new>
namespace GL {
static const uint32_t kPpCtor = 0xa54f40_rva, kPpCtorCont = 0xa54f4e_rva, kPpBase = 0xacd060_rva, kPpVt = 0x1ebb4a8_rva, kStartB = 0xb570b0_rva;
static void* volatile g_PlanCtrl = nullptr; static char g_PlanStatus[160] = "not installed";
static volatile LONG g_StartOk = 0, g_StartErr = 0;
bool InstallPlanningCapture() {
    uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr); uint8_t* site = base + kPpCtor;
    static const uint8_t ex[9] = {0x40,0x53,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9};
    int32_t rel; memcpy(&rel, site + 10, 4);
    if (memcmp(site, ex, 9) != 0 || site[9] != 0xE8 || site + 14 + rel != base + kPpBase) { strcpy_s(g_PlanStatus, "ctor bytes mismatch -> no capture"); FileLog("plan: %s", g_PlanStatus); return false; }
    uint8_t* stub = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!stub) return false;
    uint8_t* p = stub; memcpy(p, ex, 9); p += 9;
    *p++ = 0x48; *p++ = 0xB8; uint64_t t = (uint64_t)(base + kPpBase); memcpy(p, &t, 8); p += 8; *p++ = 0xFF; *p++ = 0xD0;
    *p++ = 0x48; *p++ = 0xB8; uint64_t g = (uint64_t)&g_PlanCtrl; memcpy(p, &g, 8); p += 8; *p++ = 0x48; *p++ = 0x89; *p++ = 0x18;
    p = EmitAbsJmp(p, (uint64_t)(base + kPpCtorCont));
    FlushInstructionCache(GetCurrentProcess(), stub, p - stub);
    DWORD old; if (!VirtualProtect(site, 14, PAGE_EXECUTE_READWRITE, &old)) return false;
    uint8_t patch[14]; EmitAbsJmp(patch, (uint64_t)stub); memcpy(site, patch, 14);
    VirtualProtect(site, 14, old, &old); FlushInstructionCache(GetCurrentProcess(), site, 14);
    strcpy_s(g_PlanStatus, "capture active, no controller yet"); FileLog("plan: %s", g_PlanStatus);
    return true;
}
static int PlanVtOk(void* o) { __try { return o && *(uint64_t*)o == (uint64_t)GetModuleHandleA(nullptr) + kPpVt; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
void* PlanningController() { void* o = g_PlanCtrl; return PlanVtOk(o) ? o : nullptr; }
const char* PlanningStatus() {
    void* o = g_PlanCtrl;
    if (o && strstr(g_PlanStatus, "capture active")) sprintf_s(g_PlanStatus, "capture active, controller %p %s", o, PlanVtOk(o) ? "valid" : "STALE");
    return g_PlanStatus;
}
int TakeStartResult() { if (InterlockedExchange(&g_StartOk, 0)) return 1; if (InterlockedExchange(&g_StartErr, 0)) return -1; return 0; }
struct RawZStr { uint32_t Len; uint32_t Pad; const char* Chars; };
static int CallStartB(void* fn, void* svc, RawZStr* id, void* f1, void* f2) {
    __try { ((void(*)(void*, void*, void*, void*))fn)(svc, id, f1, f2); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
int StartContractViaPlanning(const char* p_Id) {
    void* svc = PlanningController();
    if (!svc) return -1;
    static char s_Id[80]; strncpy_s(s_Id, p_Id, _TRUNCATE);
    static RawZStr s_Z; s_Z.Len = (uint32_t)strlen(s_Id) | 0x80000000u; s_Z.Pad = 0; s_Z.Chars = s_Id;
    alignas(16) static unsigned char s_F1[sizeof(std::function<void()>)], s_F2[sizeof(std::function<void()>)];
    static_assert(sizeof(std::function<void()>) == 0x40, "std::function ABI mismatch");
    new (s_F1) std::function<void()>([] { InterlockedExchange(&g_StartOk, 1); });
    new (s_F2) std::function<void()>([] { InterlockedExchange(&g_StartErr, 1); });
    FileLog("plan: calling FUN_140b39290(%p, '%s')", svc, s_Id);
    return CallStartB((uint8_t*)GetModuleHandleA(nullptr) + kStartB, svc, &s_Z, s_F1, s_F2);
}
}
