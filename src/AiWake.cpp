#include "AiWake.h"
#include "GameAddress.h"
#include "FileLog.h"
#include "NpcPolicy.h"
#include "NpcSync.h"
#include <Windows.h>
#include <Globals.h>
#include <IModSDK.h>
#include <Glacier/ZActor.h>
#include <Glacier/ZSpatialEntity.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <array>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace GL {
namespace {
constexpr uint8_t kClockSig[] = { 0x48,0x89,0x5C,0x24,0x10,0x57,0x48,0x83,0xEC,0x20,0x48,0x8B,0xD9,0x8B,0xFA,0x48,0x8B,0x89,
                                  0xE8,0x00,0x00,0x00,0x48,0x85,0xC9,0x74,0x2C,0x83,0x79,0x28,0x01,0x48,0x8B,0x05 };
constexpr uint8_t kSchedSig[] = { 0x48,0x8D,0x0D,0,0,0,0,0x48,0x8D,0x14,0x82,0x48,0x89,0x54,0x24,0x38,0x48,0x8D,0x54,0x24,0x30,0xE8 };
constexpr size_t kSchedWildFrom = 3, kSchedWildTo = 7;
constexpr int kSlots = 500;
constexpr size_t kSlotStride = 0xf8, kSlotBase = 8, kSlotCoroutine = 0xe8, kSlotBehavior = 0xe0, kCoWake = 0x20, kCoState = 0x28;
constexpr int64_t kTicksPerSec = 1048576;
constexpr int64_t kFarTicks = 30 * kTicksPerSec;
constexpr uint64_t kScanUs = 1000000, kLongWaitUs = 20000000;

volatile int64_t* g_Clock = nullptr;
uint8_t* g_Sched = nullptr;
char g_Note[200] = "not installed";
int64_t g_LastClock = 0;
uint64_t g_LastScanUs = 0, g_LastSummaryUs = 0;
uint32_t g_Fixed = 0, g_Back = 0, g_Stall = 0;
struct SlotSeen { void* co; uint64_t sinceUs; bool logged; bool havePos; float pos[3]; };
SlotSeen g_Seen[kSlots];
std::unordered_set<void*> g_LeavingActors;
struct ExitWatch { void* act; void* order; void* handler; uint64_t since; bool reported; };
ExitWatch g_Exit[kSlots]{};

constexpr uint64_t kStuckUs = 3000000, kNudgeGapUs = 6000000, kUnstickWindowUs = 240000000;
constexpr float kStillM = 0.3f;
constexpr int kMaxNudgesPerActor = 5;
constexpr size_t kSlotActorEnt = 0x0, kSlotActorIface = 0x8, kSlotFlags = 0x2c;
constexpr size_t kActorBusyByte = 0x117d, kActorSlotIdx = 0x119c;
constexpr uint8_t kActorBusyBit = 0x40;
int g_DiagLogged = 0;
constexpr float kNearSpawnM = 30.f;
float g_SpawnPos[3] = {}; bool g_HaveSpawn = false;
float DistM(const float a[3], const float b[3]) { const float x = a[0]-b[0], y = a[1]-b[1], z = a[2]-b[2]; return std::sqrt(x*x + y*y + z*z); }
bool LocalHeroPos(float out[3]) {
    __try {
        auto h = SDK()->GetLocalPlayer(); if (!h || !h.m_entityRef) return false;
        auto* hs = h.m_entityRef.QueryInterface<ZSpatialEntity>(); if (!hs) return false;
        const SMatrix m = hs->GetObjectToWorldMatrix(); out[0] = m.Trans.x; out[1] = m.Trans.y; out[2] = m.Trans.z; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint64_t g_MissionStartUs = 0;
uint32_t g_Nudged = 0, g_ActorMatched = 0, g_ActorMissed = 0;
struct ActorNudge { int count; uint64_t lastUs; };
std::unordered_map<void*, ActorNudge> g_Nudges;
std::unordered_map<void*, std::array<float, 3>> g_Origin;
float TravelledM(void* act, const float p[3]) {
    auto it = g_Origin.find(act);
    if (it == g_Origin.end()) { g_Origin[act] = { p[0], p[1], p[2] }; return 0.f; }
    const float dx = p[0] - it->second[0], dy = p[1] - it->second[1], dz = p[2] - it->second[2];
    return std::sqrt(dx * dx + dy * dy + dz * dz);
}

uint8_t* FindSig(const uint8_t* sig, size_t n, size_t wildFrom, size_t wildTo, int* hits) {
    auto* base = (uint8_t*)GetModuleHandleA(nullptr);
    auto* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    uint8_t* found = nullptr; *hits = 0;
    for (unsigned s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint8_t* p = base + sec->VirtualAddress; const size_t len = sec->Misc.VirtualSize;
        for (size_t i = 0; i + n <= len; ++i) {
            if (p[i] != sig[0]) continue;
            size_t k = 1;
            for (; k < n; ++k) if ((k < wildFrom || k >= wildTo) && p[i + k] != sig[k]) break;
            if (k == n) { found = p + i; ++*hits; }
        }
    }
    return found;
}

bool ReadI64(const void* p, int64_t& out) { __try { out = *(const volatile int64_t*)p; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool ReadPtr(const void* p, void*& out) { __try { out = *(void* const volatile*)p; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool ReadI32(const void* p, int32_t& out) { __try { out = *(const volatile int32_t*)p; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool WriteI64(void* p, int64_t v) { __try { *(volatile int64_t*)p = v; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool WriteI32(void* p, int32_t v) { __try { *(volatile int32_t*)p = v; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool ReadU8(const void* p, uint8_t& out) { __try { out = *(const volatile uint8_t*)p; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool WriteU8(void* p, uint8_t v) { __try { *(volatile uint8_t*)p = v; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }

const char* RttiName(void* obj);
static float RdF(const void* p) { int32_t v = 0; ReadI32(p, v); float f; std::memcpy(&f, &v, 4); return f; }
void DumpActStart(void* beh, void* act, const char* who, const float actorPos[3]) {
    uint8_t f[6] = {}; for (int k = 0; k < 6; ++k) ReadU8((uint8_t*)beh + 0x110 + k, f[k]);
    void *ref = nullptr, *actor = nullptr, *ctl = nullptr, *sp = nullptr; int32_t mt = -1, ra = -1; uint8_t precise = 0;
    ReadPtr((uint8_t*)beh + 0x08, ref); ReadPtr((uint8_t*)beh + 0x10, actor); ReadPtr((uint8_t*)beh + 0x60, ctl);
    ReadI32((uint8_t*)act + 0xC8, mt); ReadI32((uint8_t*)act + 0xD0, ra); ReadU8((uint8_t*)act + 0x1B9, precise);
    float ap[3] = {}; int32_t spFlags = 0;
    if (ReadPtr((uint8_t*)act + 0xB0, sp) && sp) { for (int k = 0; k < 3; ++k) ap[k] = RdF((uint8_t*)sp + 0x44 + 4 * k); ReadI32((uint8_t*)sp + 0x6C, spFlags); }
    float tp[3] = { RdF((uint8_t*)beh + 0xC0), RdF((uint8_t*)beh + 0xC4), RdF((uint8_t*)beh + 0xC8) };
    void *owner = nullptr, *ctlId = nullptr, *ctlActor = nullptr; uint8_t cf = 0, cen = 0;
    if (ctl) { ReadPtr((uint8_t*)ctl + 0xA0, owner); ReadPtr((uint8_t*)ctl + 0xA8, ctlActor); ReadPtr((uint8_t*)ctl + 0x38, ctlId); ReadU8((uint8_t*)ctl + 0xBC, cf); ReadU8((uint8_t*)ctl + 0x8C, cen); }
    void *loco = nullptr, *mv = nullptr, *mvId = nullptr; int32_t mvKind = -1;
    if (actor && ReadPtr((uint8_t*)actor + 0x10B8, loco) && loco && ReadPtr((uint8_t*)loco + 0x88, mv) && mv) { ReadI32((uint8_t*)mv + 0x08, mvKind); ReadPtr((uint8_t*)mv + 0x98, mvId); }
    const float dx = ap[0] - actorPos[0], dy = ap[1] - actorPos[1];
    FileLog("[GL-ACT0] GUEST '%s' act start: needMove=%u needTurn=%u ownsCtl=%u b113=%u hasAlign=%u b115=%u | moveType=%d align=%d precise=%u | "
            "actPos (%.1f,%.1f,%.1f) spFlags=%08x target (%.1f,%.1f,%.1f) actor (%.1f,%.1f,%.1f) dist2D=%.2f | "
            "ctl=%p enabled=%u owner=%p (beh ref %p, %s) ctlActor=%p (actor %p) flags=%02x | move kind=%d id=%p ctlId=%p",
            who, f[0], f[1], f[2], f[3], f[4], f[5], mt, ra, precise, ap[0], ap[1], ap[2], (unsigned)spFlags, tp[0], tp[1], tp[2],
            actorPos[0], actorPos[1], actorPos[2], std::sqrt(dx * dx + dy * dy), ctl, cen, owner, ref, owner && owner == ref ? "SAME" : "differs",
            ctlActor, actor, cf, mvKind, mv ? mvId : nullptr, ctlId);
}

void DumpActState(int slotIdx, void* beh, void* actor, const char* who) {
    __try {
        void* act = nullptr; if (!ReadPtr((uint8_t*)beh + 0x50, act) || !act) return;
        int32_t st = -1; ReadI32((uint8_t*)act + 0x170, st);
        uint8_t f1c0 = 0, f1c1 = 0, f1be = 0, f1bc = 0, a0 = 0; ReadU8((uint8_t*)act + 0x1c0, f1c0); ReadU8((uint8_t*)act + 0x1c1, f1c1);
        ReadU8((uint8_t*)act + 0x1be, f1be); ReadU8((uint8_t*)act + 0x1bc, f1bc);
        int32_t actKind = -1; ReadI32((uint8_t*)act + 0xc8, actKind);
        void* speech = nullptr; void* dlg = nullptr; int32_t dst = -1;
        if (ReadPtr((uint8_t*)actor + 0x10b8, speech) && speech && ReadPtr((uint8_t*)speech + 0x88, dlg) && dlg) ReadI32((uint8_t*)dlg + 8, dst);
        FileLog("[GL-AIW] slot %d '%s' act %p (%s) state %d kind %d flags 1c0=%02X 1c1=%02X 1be=%02X 1bc=%02X; dialogue %p state %d (4 = speaking)",
                slotIdx, who, act, RttiName(act), st, actKind, f1c0, f1c1, f1be, f1bc, dlg, dst);
        {
            uint8_t noEnd = 0; ReadU8((uint8_t*)act + 0x1a0, noEnd); void* ec = nullptr; ReadPtr((uint8_t*)act + 0x1b0, ec);
            int32_t durBits = 0; ReadI32((uint8_t*)act + 0xfc, durBits); float dur; std::memcpy(&dur, &durBits, 4);
            int64_t start = 0; ReadI64((uint8_t*)act + 0x1d0, start); uint8_t looping = 0; ReadU8((uint8_t*)act + 0x1d8, looping);
            int ecv = -1; if (ec) { __try { void** vt = *(void***)ec; ecv = ((char(*)(void*))vt[5])(ec) ? 1 : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { ecv = -2; } }
            FileLog("[GL-AIW]   end rule: act+1a0=%02X end-condition %p %s -> %d, duration %.2f s, start time %lld (1/2^20 s), act+1d8=%02X",
                    noEnd, ec, ec ? RttiName(ec) : "-", ecv, dur, (long long)start, looping);
        }
        const size_t listOff[2] = { 0x100, 0x118 }, flagOff[2] = { 0x110, 0x128 };
        for (int L = 0; L < 2; ++L) {
            uint8_t* lb = (uint8_t*)act + listOff[L]; uint64_t fl = 0; ReadI64((uint8_t*)act + flagOff[L], (int64_t&)fl);
            uint8_t* b; uint8_t* e;
            if ((fl >> 62 & 1) == 0) { void* pb = nullptr; void* pe = nullptr; ReadPtr(lb, pb); ReadPtr(lb + 8, pe); b = (uint8_t*)pb; e = (uint8_t*)pe; }
            else { b = lb; e = lb + (fl & 0xff) * 16; }
            if (!b || e < b || e - b > 16 * 32) { FileLog("[GL-AIW]   list %d: unreadable/empty", L); continue; }
            int idx = 0;
            for (uint8_t* q = b; q < e; q += 16, ++idx) {
                void* cond = nullptr; if (!ReadPtr(q + 8, cond) || !cond) continue;
                int res = -1;
                __try { void** vt = *(void***)cond; res = ((char(*)(void*))vt[5])(cond) ? 1 : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { res = -2; }
                FileLog("[GL-AIW]   list %d cond %d %s -> %d", L, idx, RttiName(cond), res);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
constexpr bool kGuestDumps = false;
void DumpOrder(int slotIdx, void* beh, void* actor, const char* who) {
    __try {
        void* ctl = nullptr; if (!ReadPtr((uint8_t*)actor + 0x10b8, ctl) || !ctl) { FileLog("[GL-AIW]   order dump slot %d '%s': no controller", slotIdx, who); return; }
        void* ord = nullptr; ReadPtr((uint8_t*)ctl + 0x88, ord);
        void* handler = nullptr; ReadPtr((uint8_t*)ctl + 0x68, handler);
        int32_t os = -1; if (ord) ReadI32((uint8_t*)ord + 8, os);
        void* brain = nullptr; int32_t bflags = -1; if (ReadPtr((uint8_t*)actor + 0x508, brain) && brain) ReadI32((uint8_t*)brain + 0xe4, bflags);
        uint8_t b113 = 0, b115 = 0; int32_t s1cc = -1; ReadU8((uint8_t*)beh + 0x113, b113); ReadU8((uint8_t*)beh + 0x115, b115); ReadI32((uint8_t*)beh + 0x1cc, s1cc);
        FileLog("[GL-AIW]   order dump slot %d '%s': order %p %s state %d, handler %p %s, brain %p flags e4=%08X (bit17=%d), beh+113=%02X +115=%02X +1cc=%d",
                slotIdx, who, ord, ord ? RttiName(ord) : "-", os, handler, handler ? RttiName(handler) : "-", brain, (unsigned)bflags, (bflags >> 17) & 1, b113, b115, s1cc);
        for (int pass = 0; pass < 2; ++pass) {
            uint8_t* o = (uint8_t*)(pass == 0 ? ord : handler); if (!o) continue;
            for (int i = 0; i < 24; ++i) {
                void* v = nullptr; if (!ReadPtr(o + i * 8, v)) break;
                const uintptr_t u = (uintptr_t)v;
                if (u > 0x10000 && u < 0x00007FFFFFFFFFFFull) {
                    const char* r = RttiName(v);
                    if (r[0] == '.') FileLog("[GL-AIW]     %s+%02X = %p -> %s", pass == 0 ? "order" : "handler", i * 8, v, r);
                    else if (i < 12) FileLog("[GL-AIW]     %s+%02X = %p", pass == 0 ? "order" : "handler", i * 8, v);
                } else if (i < 12) FileLog("[GL-AIW]     %s+%02X = 0x%llX", pass == 0 ? "order" : "handler", i * 8, (unsigned long long)u);
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-AIW]   order dump slot %d: SEH fault", slotIdx); }
}
const uint32_t kActWaitFnRva = 0x3e73d0_rva;
constexpr size_t kHandlerFn = 0x20, kHandlerOrder = 0x40, kHandlerEnd = 0x50, kHandlerFlags = 0x68, kOrderDuration = 0xb8;
uint32_t g_StampFixed = 0, g_UnstartedFixed = 0;
const uint32_t kActFinishFnRva = 0x3e76d0_rva;
constexpr uint64_t kUnstartedUs = 8000000;
std::unordered_map<void*, uint64_t> g_Unstarted;
uint32_t g_UnstartedGen = 0; std::unordered_map<void*, uint32_t> g_UnstartedSeen;
bool FixActStamp(void* actor, int64_t clk, int slotIdx, const char* who, uint64_t nowUs) {
    __try {
        void* ctl = nullptr; if (!ReadPtr((uint8_t*)actor + 0x10b8, ctl) || !ctl) return false;
        void* h = nullptr; if (!ReadPtr((uint8_t*)ctl + 0x68, h) || !h) return false;
        void* fn = nullptr; if (!ReadPtr((uint8_t*)h + kHandlerFn, fn)) return false;
        if (fn != (void*)((uint8_t*)GetModuleHandleA(nullptr) + kActWaitFnRva)) return false;
        uint8_t fl = 0; if (!ReadU8((uint8_t*)h + kHandlerFlags, fl)) return false;
        if (!(fl & 0x20)) {
            const auto f = g_Unstarted.emplace(h, nowUs);
            g_UnstartedSeen[h] = g_UnstartedGen;
            if (nowUs - f.first->second >= kUnstartedUs && clk > 2 * kTicksPerSec) {
                if (WriteI64((uint8_t*)h + kHandlerFn, (int64_t)((uint8_t*)GetModuleHandleA(nullptr) + kActFinishFnRva))) {
                    if (++g_UnstartedFixed <= 40) FileLog("[GL-AIW] act animation never started on slot %d '%s' (waited %.1f s, AI clock %.1f s) -> order finished", slotIdx, who,
                                                          (nowUs - f.first->second) / 1e6, clk / (double)kTicksPerSec);
                    g_Unstarted.erase(h); g_UnstartedSeen.erase(h);
                    return true;
                }
            }
            return false;
        }
        void* ord = nullptr; if (!ReadPtr((uint8_t*)h + kHandlerOrder, ord) || !ord) return false;
        int32_t db = 0; if (!ReadI32((uint8_t*)ord + kOrderDuration, db)) return false;
        float dur; std::memcpy(&dur, &db, 4); if (!(dur >= 0.f && dur < 36000.f)) return false;
        int64_t end = 0; if (!ReadI64((uint8_t*)h + kHandlerEnd, end) || end <= 0) return false;
        const int64_t maxLegit = clk + (int64_t)((double)dur * kTicksPerSec) + 2 * kTicksPerSec;
        if (end <= maxLegit) return false;
        const int64_t fixedEnd = clk + (int64_t)((double)dur * kTicksPerSec);
        if (!WriteI64((uint8_t*)h + kHandlerEnd, fixedEnd)) return false;
        if (++g_StampFixed <= 40) FileLog("[GL-AIW] STALE act end time fixed on slot %d '%s': was %.1f s on the AI clock (clock %.1f s, duration %.1f s) -> now %.1f s",
                                          slotIdx, who, end / (double)kTicksPerSec, clk / (double)kTicksPerSec, dur, fixedEnd / (double)kTicksPerSec);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
struct GuestWatch { int n = 0; int lastState = -1; uint64_t lastUs = 0; };
std::unordered_map<void*, GuestWatch> g_GuestWatch;
bool IsGuestName(const char* nm) { return strstr(nm, "Laz") || strstr(nm, "Lindholm") || strstr(nm, "Christiansen") || strstr(nm, "DeLey"); }
bool g_StopOrdersOn = false;
constexpr uint8_t kStopOrdersSig[] = { 0x48,0x89,0x5C,0x24,0x08,0x57,0x48,0x83,0xEC,0x30,0x48,0x8B,0xF9,0xE8,0,0,0,0,0x48,0x8B,0xCF,0xE8,0,0,0,0,
                                       0x48,0x8B,0x5F,0x50,0x48,0x8B,0xCB,0xC6,0x87,0x90,0x00,0x00,0x00,0x00,0xE8 };
constexpr bool kStopOrdersWild[sizeof(kStopOrdersSig)] = { false,false,false,false,false,false,false,false,false,false,false,false,false,false,true,true,true,true,false,false,false,false,true,true,true,true };
typedef void (*StopOrdersFn)(void*);
StopOrdersFn g_StopOrders = nullptr;
constexpr size_t kActorOrders = 0x10b8, kOrdersCurrent = 0x88, kOrderState = 8;
constexpr int kActLeaving = 7, kOrderRunning = 4;
uint8_t* FindMasked(int* hits) {
    auto* base = (uint8_t*)GetModuleHandleA(nullptr);
    auto* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt); uint8_t* found = nullptr; *hits = 0;
    constexpr size_t n = sizeof(kStopOrdersSig);
    for (unsigned s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        uint8_t* p = base + sec->VirtualAddress; const size_t len = sec->Misc.VirtualSize;
        for (size_t i = 0; i + n <= len; ++i) {
            if (p[i] != kStopOrdersSig[0]) continue;
            size_t k = 1; for (; k < n; ++k) if (!kStopOrdersWild[k] && p[i + k] != kStopOrdersSig[k]) break;
            if (k == n) { found = p + i; ++*hits; }
        }
    }
    return found;
}
std::unordered_map<void*, uint64_t> g_LeavingSince;
constexpr uint64_t kLeavingStuckUs = 3000000;
struct StopRec { void* ent; char nm[48]; float pos[3]; uint64_t atUs; };
std::vector<StopRec> g_StopRecs;
bool TryStopOrders(int slotIdx, void* beh, void* actor, const char* who, double ageS, uint64_t now) {
    if (!g_StopOrders || !g_StopOrdersOn) return false;
    __try {
        void* act = nullptr; if (!ReadPtr((uint8_t*)beh + 0x50, act) || !act) return false;
        int32_t st = -1; ReadI32((uint8_t*)act + 0x170, st);
        if (st != kActLeaving) { g_LeavingSince.erase(act); return false; }
        auto ls = g_LeavingSince.emplace(act, now).first;
        if (now - ls->second < kLeavingStuckUs) return false;
        void* ctl = nullptr; if (!ReadPtr((uint8_t*)actor + kActorOrders, ctl) || !ctl) return false;
        void* ord = nullptr; if (!ReadPtr((uint8_t*)ctl + kOrdersCurrent, ord) || !ord) return false;
        int32_t os = -1; ReadI32((uint8_t*)ord + kOrderState, os); if (os != kOrderRunning) return false;
        char ordName[160]; std::snprintf(ordName, sizeof ordName, "%s", RttiName(ord));
        g_StopOrders(ctl);
        void* after = nullptr; ReadPtr((uint8_t*)ctl + kOrdersCurrent, after);
        FileLog("[GL-AIW] STOP-ORDERS slot %d '%s': act leaving for %.0f s with its %s order still running (behaviour age %.0f s) -> orders stopped (order now %p)",
                slotIdx, who, (now - ls->second) / 1e6, ordName, ageS, after);
        g_LeavingSince.erase(act);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-AIW] STOP-ORDERS slot %d '%s': SEH fault", slotIdx, who); return false; }
}
bool TryEndCondition(int slotIdx, void* beh, const char* who) {
    __try {
        void* act = nullptr; if (!ReadPtr((uint8_t*)beh + 0x50, act) || !act) return false;
        int32_t st = -1; ReadI32((uint8_t*)act + 0x170, st); if (st != 6) return false;
        void* ec = nullptr; if (!ReadPtr((uint8_t*)act + 0x1b0, ec) || !ec) return false;
        if (std::strncmp(RttiName(ec), ".?AVZValueBoolBasic@", 20) != 0) return false;
        void** vt = *(void***)ec; if (((char(*)(void*))vt[5])(ec)) return false;
        *((volatile uint8_t*)ec + 0xc) = 1;
        FileLog("[GL-AIW] END-COND slot %d '%s': act waited on a false ZValueBoolBasic end condition -> set true", slotIdx, who);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void DumpCoroutineStack(int slotIdx, void* co, const char* who) {
    __try {
        auto* base = (uint8_t*)GetModuleHandleA(nullptr);
        auto* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
        const uint64_t imgEnd = nt->OptionalHeader.SizeOfImage;
        void* ctx = nullptr; void* stackBase = nullptr;
        if (!ReadPtr((uint8_t*)co + 0x38, ctx) || !ReadPtr((uint8_t*)co + 0x30, stackBase) || !ctx || !stackBase) return;
        const auto lo = (uint8_t*)stackBase, hi = lo + 0x10000;
        if ((uint8_t*)ctx < lo || (uint8_t*)ctx >= hi) return;
        char buf[400]; int n = 0, w = 0;
        for (auto* q = (const uint64_t*)ctx; (const uint8_t*)q < hi && (const uint8_t*)q < (uint8_t*)ctx + 0x600 && n < 14; ++q) {
            const uint64_t v = *q; if (v < (uint64_t)base + 0x1000 || v >= (uint64_t)base + imgEnd) continue;
            w += snprintf(buf + w, sizeof(buf) - w, " %llX", (unsigned long long)(v - (uint64_t)base)); ++n;
            if (w > (int)sizeof(buf) - 12) break;
        }
        FileLog("[GL-AIW] slot %d '%s' parked coroutine stack (exe offsets):%s", slotIdx, who, buf);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

bool ActorPos(void* entityTypePP, float out[3]) {
    __try {
        if (!entityTypePP) return false;
        ZEntityRef r((ZEntityType**)entityTypePP);
        auto* sp = r.QueryInterface<ZSpatialEntity>(); if (!sp) return false;
        const SMatrix m = sp->GetObjectToWorldMatrix(); out[0] = m.Trans.x; out[1] = m.Trans.y; out[2] = m.Trans.z; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void ActorName(ZActor* a, char* out, size_t cap) {
    out[0] = 0;
    __try { const ZString& s = a->m_sActorName; snprintf(out, cap, "%.*s", (int)std::min<size_t>(s.size(), 60), s.c_str()); }
    __except (EXCEPTION_EXECUTE_HANDLER) { snprintf(out, cap, "?"); }
}
void CollectActors(std::unordered_set<void*>& out) {
    __try {
        if (!Globals::ActorManager) return;
        auto& list = Globals::ActorManager->m_activatedActors;
        const size_t n = list.size(); if (n > 4000) return;
        for (size_t i = 0; i < n; ++i) if (list[i].m_pInterfaceRef) out.insert(list[i].m_pInterfaceRef);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
const char* RttiName(void* obj);
bool IsActBehavior(void* beh) { return std::strncmp(RttiName(beh), ".?AVZActBehavior@", 17) == 0; }

const char* RttiName(void* obj) {
    static char out[96];
    __try {
        if (!obj) return "-";
        auto* base = (uint8_t*)GetModuleHandleA(nullptr);
        void** vt = *(void***)obj; auto* col = (const uint32_t*)vt[-1];
        if (col[0] != 1) return "?";
        const char* nm = (const char*)(base + col[3] + 0x10);
        strncpy_s(out, nm, _TRUNCATE); return out;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return "?"; }
}
}

bool InstallAiWake() {
    int h1 = 0, h2 = 0;
    uint8_t* c = FindSig(kClockSig, sizeof(kClockSig), sizeof(kClockSig), sizeof(kClockSig), &h1);
    uint8_t* s = FindSig(kSchedSig, sizeof(kSchedSig), kSchedWildFrom, kSchedWildTo, &h2);
    if (h1 == 1) { int32_t d; std::memcpy(&d, c + sizeof(kClockSig), 4); g_Clock = (volatile int64_t*)(c + sizeof(kClockSig) + 4 + d); }
    if (h2 == 1) { int32_t d; std::memcpy(&d, s + 3, 4); g_Sched = s + 7 + d; }
    int h3 = 0; uint8_t* so = FindMasked(&h3); if (h3 == 1) g_StopOrders = (StopOrdersFn)so;
    FileLog("[GL-AIW] stop-orders routine %s (hits %d)", g_StopOrders ? "found" : "MISSING", h3);
    auto* base = (uint8_t*)GetModuleHandleA(nullptr);
    snprintf(g_Note, sizeof(g_Note), "AI clock %s (hits %d), behaviour scheduler %s (hits %d)",
             g_Clock ? "found" : "MISSING", h1, g_Sched ? "found" : "MISSING", h2);
    FileLog("[GL-AIW] %s: clock exe+0x%llX scheduler exe+0x%llX", g_Note,
            g_Clock ? (unsigned long long)((uint8_t*)g_Clock - base) : 0ull, g_Sched ? (unsigned long long)(g_Sched - base) : 0ull);
    return g_Clock && g_Sched;
}

void AiWakeSetStopOrders(bool on) { g_StopOrdersOn = on; }

bool AiWakeLeaving(void* actor) { return g_LeavingActors.count(actor) != 0; }
bool AiWakeIsAct(void* beh) { return beh && IsActBehavior(beh); }
void AiWakeVisit(const std::function<void(void*, void*)>& fn) {
    if (!g_Sched) return;
    for (int i = 0; i < kSlots; ++i) {
        uint8_t* slot = g_Sched + kSlotBase + i * kSlotStride; void *co = nullptr, *actor = nullptr, *beh = nullptr;
        if (!ReadPtr(slot + kSlotCoroutine, co)) return;
        if (co && ReadPtr(slot + kSlotActorIface, actor) && actor && ReadPtr(slot + kSlotBehavior, beh) && beh) fn(actor, beh);
    }
}
void AiWakeOnClearScene() {
    g_LeavingActors.clear();
    std::memset(g_Exit, 0, sizeof g_Exit);
    g_GuestWatch.clear(); g_Unstarted.clear(); g_UnstartedSeen.clear();
    if (g_Nudged || g_ActorMatched || g_ActorMissed) FileLog("[GL-AIW] unstick stats: nudged %u, slot actors matched %u / not in actor list %u", g_Nudged, g_ActorMatched, g_ActorMissed);
    g_HaveSpawn = false; g_LeavingSince.clear(); g_StopRecs.clear(); g_Nudges.clear(); g_Origin.clear(); g_Nudged = g_ActorMatched = g_ActorMissed = 0; g_MissionStartUs = 0; g_DiagLogged = 0;
    std::memset(g_Seen, 0, sizeof(g_Seen)); g_LastClock = 0; g_LastScanUs = g_LastSummaryUs = 0;
    if (g_Fixed || g_Back || g_Stall) FileLog("[GL-AIW] scene stats: woke %u far-future sleeps, clock went back %u times, stalled %u s", g_Fixed, g_Back, g_Stall);
    g_Fixed = g_Back = g_Stall = 0;
}

void AiWakeTick(bool inMission, bool fix, uint64_t now) {
    if (!g_Clock || !g_Sched || !inMission) return;
    if (now - g_LastScanUs < kScanUs) return;
    g_LastScanUs = now;
    int64_t clk = 0; if (!ReadI64((const void*)g_Clock, clk)) return;
    if (g_LastClock) {
        if (clk < g_LastClock) { ++g_Back; FileLog("[GL-AIW] AI clock went BACK %.2f s -> %.2f s", g_LastClock / (double)kTicksPerSec, clk / (double)kTicksPerSec); }
        else if (clk == g_LastClock) { if (++g_Stall <= 10 || g_Stall % 60 == 0) FileLog("[GL-AIW] AI clock stalled at %.2f s (n=%u)", clk / (double)kTicksPerSec, g_Stall); }
    } else FileLog("[GL-AIW] AI clock at mission start: %.2f s", clk / (double)kTicksPerSec);
    g_LastClock = clk;

    if (!g_MissionStartUs) g_MissionStartUs = now;
    std::unordered_set<void*> actors;
    const bool unstick = fix && now - g_MissionStartUs < kUnstickWindowUs;
    if (unstick) { CollectActors(actors); if (!g_HaveSpawn) g_HaveSpawn = LocalHeroPos(g_SpawnPos); }
    int sleeping = 0, farN = 0, longWait = 0, frozenN = 0; double maxAhead = 0;
    for (auto it = g_Unstarted.begin(); it != g_Unstarted.end();) {
        const auto s = g_UnstartedSeen.find(it->first);
        if (s == g_UnstartedSeen.end() || s->second != g_UnstartedGen) { g_UnstartedSeen.erase(it->first); it = g_Unstarted.erase(it); } else ++it;
    }
    ++g_UnstartedGen;
    g_LeavingActors.clear();
    for (int i = 0; i < kSlots; ++i) {
        uint8_t* slot = g_Sched + kSlotBase + i * kSlotStride;
        void* co = nullptr; if (!ReadPtr(slot + kSlotCoroutine, co)) break;
        SlotSeen& seen = g_Seen[i];
        if (!co) { seen = {}; g_Exit[i] = {}; continue; }
        int32_t st = 0; int64_t wake = 0;
        if (!ReadI32((uint8_t*)co + kCoState, st) || !ReadI64((uint8_t*)co + kCoWake, wake)) continue;
        if (seen.co != co) {
            seen = {}; seen.co = co; seen.sinceUs = now;
            void* ent = nullptr; if (ReadPtr(slot + kSlotActorEnt, ent)) seen.havePos = ActorPos(ent, seen.pos);
            void* a0 = nullptr; if (seen.havePos && ReadPtr(slot + kSlotActorIface, a0) && a0) TravelledM(a0, seen.pos);
        }
        { uint8_t sf = 0; if (ReadU8(slot + kSlotFlags, sf) && (sf & 1)) ++frozenN; }
        {
            void* beh2 = nullptr; void* act2 = nullptr; ReadPtr(slot + kSlotBehavior, beh2); ReadPtr(slot + kSlotActorIface, act2);
            void* sceneAct = nullptr; int32_t state = -1;
            const bool acting = beh2 && act2 && IsActBehavior(beh2);
            if (acting && ReadPtr((uint8_t*)beh2 + 0x50,sceneAct) && sceneAct) ReadI32((uint8_t*)sceneAct+0x170,state);
            auto& exit = g_Exit[i];
            if (state != kActLeaving) exit = {};
            else {
                g_LeavingActors.insert(act2);
                void *ctl=nullptr,*ord=nullptr,*handler=nullptr,*fn=nullptr;
                int32_t os=-1;
                if (ReadPtr((uint8_t*)act2+kActorOrders,ctl) && ctl) {
                    ReadPtr((uint8_t*)ctl+kOrdersCurrent,ord);
                    ReadPtr((uint8_t*)ctl+0x68,handler);
                }
                if (ord) ReadI32((uint8_t*)ord+kOrderState,os);
                if (handler) ReadPtr((uint8_t*)handler+kHandlerFn,fn);
                if (exit.act!=sceneAct || exit.order!=ord || exit.handler!=handler || os!=kOrderRunning)
                    exit={sceneAct,ord,handler,now,false};
                if (fix && !exit.reported && now-exit.since >= kUnstartedUs && handler && ord) {
                    exit.reported=true;
                    auto* base=(uint8_t*)GetModuleHandleA(nullptr);
                    int64_t end=0; uint8_t flags=0; void* bound=nullptr;
                    char actorName[64]={}; ActorName((ZActor*)act2,actorName,sizeof actorName);
                    const bool guest=IsGuestName(actorName) && clk>0 && clk<120*kTicksPerSec;
                    const bool stalled=fn==base+kActWaitFnRva &&
                        ReadPtr((uint8_t*)handler+kHandlerOrder,bound) && bound==ord &&
                        ReadI64((uint8_t*)handler+kHandlerEnd,end) &&
                        ReadU8((uint8_t*)handler+kHandlerFlags,flags) &&
                        NpcPolicy::exitStalled(guest,flags,end,clk,2*kTicksPerSec);
                    const bool advanced=stalled && WriteI64((uint8_t*)handler+kHandlerFn,(int64_t)(base+kActFinishFnRva));
                    FileLog("[GL-AIW] exit slot=%d actor=%s bound=%d fn=%llx flags=%02x end=%lld clock=%lld advanced=%d",i,actorName,(int)(bound==ord),
                        (unsigned long long)((uintptr_t)fn-(uintptr_t)base),flags,end,clk,(int)advanced);
                }
            }
            if (acting) {
                char nm2[64]; ActorName((ZActor*)act2, nm2, sizeof(nm2));
                if (IsGuestName(nm2)) {
                    void* actObj = nullptr; int32_t s2 = -1; if (ReadPtr((uint8_t*)beh2 + 0x50, actObj) && actObj) ReadI32((uint8_t*)actObj + 0x170, s2);
                    GuestWatch& w = g_GuestWatch[act2];
                    float gp[3] = { 0, 0, 0 }; void* gent = nullptr; if (ReadPtr(slot + kSlotActorEnt, gent)) ActorPos(gent, gp);
                    if (s2 != w.lastState) {
                        if (w.lastState == -1 && actObj) DumpActStart(beh2, actObj, nm2, gp);
                        FileLog("[GL-AIW] GUEST '%s' slot %d act %p state %d -> %d at AI clock %.1f s, pos (%.1f,%.1f,%.1f)", nm2, i, actObj, w.lastState, s2, clk / (double)kTicksPerSec, gp[0], gp[1], gp[2]);
                        w.lastState = s2;
                        if (s2 == 7) { w.n = 0; w.lastUs = 0; }
                    }
                    if (kGuestDumps && s2 == 7 && w.n < 3 && now - w.lastUs >= 3000000) {
                        ++w.n; w.lastUs = now;
                        FileLog("[GL-AIW] GUEST '%s' leaving dump %d (AI clock %.1f s)", nm2, w.n, clk / (double)kTicksPerSec);
                        DumpActState(i, beh2, act2, nm2); DumpOrder(i, beh2, act2, nm2);
                    }
                }
            }
        }
        if (fix) {
            void* actI = nullptr; ReadPtr(slot + kSlotActorIface, actI);
            if (actI) { char nmf[64]; nmf[0] = 0; ActorName((ZActor*)actI, nmf, sizeof(nmf)); FixActStamp(actI, clk, i, nmf, now); }
        }
        if (st != 1) continue;
        ++sleeping;
        const int64_t ahead = wake - clk;
        if (ahead / (double)kTicksPerSec > maxAhead) maxAhead = ahead / (double)kTicksPerSec;
        if (ahead > kFarTicks) {
            ++farN;
            void* beh = nullptr; ReadPtr(slot + kSlotBehavior, beh);
            if (fix && WriteI64((uint8_t*)co + kCoWake, clk)) {
                if (++g_Fixed <= 40) FileLog("[GL-AIW] slot %d %s: sleep was %.1f s ahead of the AI clock -> woken", i, RttiName(beh), ahead / (double)kTicksPerSec);
            } else if (farN <= 10) FileLog("[GL-AIW] slot %d %s: sleeping %.1f s ahead of the AI clock (not changed)", i, RttiName(beh), ahead / (double)kTicksPerSec);
        }
        if (unstick && seen.havePos && now - seen.sinceUs >= kStuckUs) {
            void* beh = nullptr; ReadPtr(slot + kSlotBehavior, beh);
            void* ent = nullptr; void* act = nullptr; ReadPtr(slot + kSlotActorEnt, ent); ReadPtr(slot + kSlotActorIface, act);
            if (IsActBehavior(beh)) {
                if (act && NpcSyncShown(act)) { seen.sinceUs = now; }
                else if (!act || !actors.count(act)) ++g_ActorMissed;
                else {
                    ++g_ActorMatched;
                    float p[3];
                    const bool still = ActorPos(ent, p) &&
                        std::sqrt((p[0] - seen.pos[0]) * (p[0] - seen.pos[0]) + (p[1] - seen.pos[1]) * (p[1] - seen.pos[1]) + (p[2] - seen.pos[2]) * (p[2] - seen.pos[2])) < kStillM;
                    uint8_t slotFlag = 0, actFlag = 0; int32_t slotIdx = -1;
                    ReadU8(slot + kSlotFlags, slotFlag); ReadU8((uint8_t*)act + kActorBusyByte, actFlag); ReadI32((uint8_t*)act + kActorSlotIdx, slotIdx);
                    const bool frozen = (slotFlag & 1) != 0;
                    auto& n = g_Nudges[act];
                    if (still && n.count < kMaxNudgesPerActor && now - n.lastUs >= kNudgeGapUs) {
                        char nm[64]; ActorName((ZActor*)act, nm, sizeof(nm));
                        if (TryStopOrders(i, beh, act, nm, (now - seen.sinceUs) / 1e6, now)) {
                            ++n.count; n.lastUs = now; ++g_Nudged; seen.sinceUs = now;
                            if (g_StopRecs.size() < 400) { StopRec r{}; r.ent = ent; std::snprintf(r.nm, sizeof r.nm, "%s", nm); std::memcpy(r.pos, p, sizeof p); r.atUs = now; g_StopRecs.push_back(r); }
                        } else if (frozen && slotIdx == i) {
                            const bool ok = WriteU8((uint8_t*)act + kActorBusyByte, (uint8_t)(actFlag & ~kActorBusyBit)) && WriteU8(slot + kSlotFlags, (uint8_t)(slotFlag & ~1));
                            ++n.count; n.lastUs = now; ++g_Nudged;
                            FileLog("[GL-AIW] RELEASE slot %d actor '%s' at (%.1f,%.1f,%.1f): frozen %.0f s (slot flags %02X, actor flags %02X) -> cleared %s (%d/%d)",
                                    i, nm, p[0], p[1], p[2], (now - seen.sinceUs) / 1e6, slotFlag, actFlag, ok ? "ok" : "FAILED", n.count, kMaxNudgesPerActor);
                            seen.sinceUs = now;
                        } else if (g_DiagLogged < 40 && g_HaveSpawn && DistM(p, g_SpawnPos) <= kNearSpawnM) {
                            ++g_DiagLogged; n.lastUs = now;
                            FileLog("[GL-AIW] still actor slot %d '%s' at (%.1f,%.1f,%.1f) %.0f s: slot flags %02X actor flags %02X actor slot idx %d (%s)",
                                    i, nm, p[0], p[1], p[2], (now - seen.sinceUs) / 1e6, slotFlag, actFlag, slotIdx, frozen ? "frozen but slot index mismatch" : "not frozen by the flag");
                            DumpCoroutineStack(i, co, nm);
                            DumpActState(i, beh, act, nm);
                            if (TryEndCondition(i, beh, nm)) ++g_Nudged;
                        }
                    }
                }
            }
        }
        if (!seen.logged && now - seen.sinceUs > kLongWaitUs) {
            seen.logged = true; ++longWait;
            void* beh = nullptr; ReadPtr(slot + kSlotBehavior, beh);
            FileLog("[GL-AIW] slot %d %s: same behaviour running %.0f s (wake %.1f s from now)", i, RttiName(beh), (now - seen.sinceUs) / 1e6, ahead / (double)kTicksPerSec);
        }
    }
    {
        int moved = 0, stayed = 0, shown = 0;
        for (size_t k = 0; k < g_StopRecs.size();) {
            StopRec& r = g_StopRecs[k];
            if (now - r.atUs < 8000000) { ++k; continue; }
            float q[3]; double d = -1;
            if (ActorPos(r.ent, q)) d = std::sqrt((q[0]-r.pos[0])*(q[0]-r.pos[0]) + (q[1]-r.pos[1])*(q[1]-r.pos[1]) + (q[2]-r.pos[2])*(q[2]-r.pos[2]));
            if (d > 1.0) ++moved; else ++stayed;
            if (shown < 6 && (strstr(r.nm, "Laz") || strstr(r.nm, "Lind") || strstr(r.nm, "Malou") || strstr(r.nm, "DeLey") || shown < 2)) { ++shown; FileLog("[GL-AIW] stop result '%s': moved %.1f m in 8 s after STOP-ORDERS", r.nm, d); }
            g_StopRecs.erase(g_StopRecs.begin() + k);
        }
        if (moved || stayed) FileLog("[GL-AIW] stop results: %d actors moved >1 m within 8 s, %d did not", moved, stayed);
    }
    if (now - g_LastSummaryUs > 10000000) {
        g_LastSummaryUs = now;
        FileLog("[GL-AIW] clock %.1f s, %d sleeping behaviours, %d slots frozen by the scheduler flag, max %.1f s ahead, %d far-future, released total %u",
                clk / (double)kTicksPerSec, sleeping, frozenN, maxAhead, farN, g_Nudged);
    }
}
}
