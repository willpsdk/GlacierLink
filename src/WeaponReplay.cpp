#include "WeaponReplay.h"
#include "BurstLogic.h"
#include "HudLogic.h"
#include "GameAddress.h"
#include "ItemSync.h"
#include "NpcSync.h"
#include "GhostSync.h"
#include "EntityKey.h"
#include "Perf.h"
#include "NearPages.h"
#include "FileLog.h"
#include <Windows.h>
#include <IModSDK.h>
#include <Globals.h>
#include <Hooks.h>
#include <Glacier/ZItem.h>
#include "ProtectedFloat.h"
#include "NpcPose.h"
#include "Breakables.h"
#include <Glacier/ZBitArray.h>
#include <Glacier/ZWorldInventory.h>
#include <Glacier/ZSpatialEntity.h>
#include <atomic>
#include <mutex>
#include <unordered_map>
#include <intrin.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include <string>

namespace GL {
namespace {
const uint32_t kAimFrame = 0x708740_rva, kHeroHit = 0x2f08b0_rva;
constexpr uint8_t kAimFramePrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x18, 0x56, 0x48, 0x81, 0xec, 0xf0, 0x00, 0x00, 0x00 };
constexpr uint8_t kHeroHitPrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x30 };
constexpr uint64_t kReplayBlockUs = 400000;
constexpr float kMaxMuzzleOffset = 6.f;

uint8_t* Base() { return (uint8_t*)GetModuleHandleA(nullptr); }
uint64_t NowUs() { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (uint64_t)(c.QuadPart * 1000000.0 / f.QuadPart); }

uint8_t* AbsJmp(uint8_t* p, uint64_t t) { p[0] = 0xFF; p[1] = 0x25; std::memset(p + 2, 0, 4); std::memcpy(p + 6, &t, 8); return p + 14; }
uint8_t* AllocNear(uint8_t* t) { return NearPages::Take(t); }
void* HookNear(uint32_t rva, const uint8_t* ex, int n, void* hook) {
    uint8_t* site = Base() + rva;
    if (std::memcmp(site, ex, n) != 0) {
        uint64_t other = 0; DWORD old2 = 0;
        if (site[0] == 0xE9) { int32_t r; std::memcpy(&r, site + 1, 4); other = (uint64_t)(site + 5 + r); }
        else if (site[0] == 0xFF && site[1] == 0x25) { int32_t r; std::memcpy(&r, site + 2, 4); std::memcpy(&other, site + 6 + r, 8); }
        else { FileLog("[GL-HOOK] exe+0x%X prologue differs and is no jump: %02X %02X %02X %02X %02X %02X %02X %02X", rva, site[0], site[1], site[2], site[3], site[4], site[5], site[6], site[7]); return nullptr; }
        uint8_t* st2 = AllocNear(site); if (!st2) return nullptr;
        AbsJmp(st2, (uint64_t)hook); AbsJmp(st2 + 64, other); FlushInstructionCache(GetCurrentProcess(), st2, 256);
        if (site[0] == 0xE9) {
            if (!VirtualProtect(site, 5, PAGE_EXECUTE_READWRITE, &old2)) return nullptr;
            const int32_t rel = (int32_t)(st2 - (site + 5)); std::memcpy(site + 1, &rel, 4);
            VirtualProtect(site, 5, old2, &old2); FlushInstructionCache(GetCurrentProcess(), site, 5);
        } else {
            int32_t r; std::memcpy(&r, site + 2, 4); uint8_t* slot = site + 6 + r; const uint64_t me = (uint64_t)st2;
            if (!VirtualProtect(slot, 8, PAGE_EXECUTE_READWRITE, &old2)) return nullptr;
            std::memcpy(slot, &me, 8); VirtualProtect(slot, 8, old2, &old2); FlushInstructionCache(GetCurrentProcess(), slot, 8);
        }
        FileLog("[GL-HOOK] exe+0x%X was already detoured by another mod (%s, target %p): chained in front of it", rva, site[0] == 0xE9 ? "jmp rel32" : "jmp [rip]", (void*)other);
        return st2 + 64;
    }
    uint8_t* st = AllocNear(site); if (!st) return nullptr;
    AbsJmp(st, (uint64_t)hook);
    uint8_t* tr = st + 64; std::memcpy(tr, site, n); AbsJmp(tr + n, (uint64_t)(site + n));
    FlushInstructionCache(GetCurrentProcess(), st, 256);
    DWORD old; if (!VirtualProtect(site, n, PAGE_EXECUTE_READWRITE, &old)) return nullptr;
    uint8_t patch[32]; std::memset(patch, 0x90, sizeof(patch));
    const int32_t rel = (int32_t)(st - (site + 5)); patch[0] = 0xE9; std::memcpy(patch + 1, &rel, 4);
    std::memcpy(site, patch, n);
    VirtualProtect(site, n, old, &old); FlushInstructionCache(GetCurrentProcess(), site, n);
    return tr;
}

std::atomic<bool> g_Active{false};
const uint32_t kThrowImpact = 0x6fe640_rva;
constexpr uint8_t kThrowImpactPrologue[] = { 0x4c, 0x89, 0x44, 0x24, 0x18 };
using ThrowImpactFn = void(*)(void*, void*, void*);
ThrowImpactFn o_ThrowImpact = nullptr;
void H_ThrowImpact(void* item, void* data, void* thrower) {
    o_ThrowImpact(item, data, thrower);
    ItemSyncQueueImpact(item);
}

const uint32_t kStick = 0x7492f0_rva, kUnstick = 0x749820_rva;
constexpr uint8_t kStickPrologue[] = { 0x4c, 0x89, 0x44, 0x24, 0x18 }, kUnstickPrologue[] = { 0x40, 0x56, 0x48, 0x81, 0xec, 0x80, 0x00, 0x00, 0x00 };
using StickFn = uint64_t(*)(void*, uint64_t*, float*, float*, void*, int, uint64_t*); using UnstickFn = void(*)(void*, uint64_t*);
StickFn o_Stick = nullptr; UnstickFn o_Unstick = nullptr;
uint64_t H_Stick(void* sub, uint64_t* actor, float* p3, float* p4, void* p5, int bone, uint64_t* item) {
    uint64_t a = 0, i = 0; __try { a = actor[1]; i = item[1]; } __except (EXCEPTION_EXECUTE_HANDLER) { a = i = 0; }
    const uint64_t r = o_Stick(sub, actor, p3, p4, p5, bone, item);
    if (g_Active && (r & 0xff) && a && i) ItemSyncQueueStick((void*)(i - 0x20), (void*)a, bone);
    return r;
}
void H_Unstick(void* p1, uint64_t* entry) {
    uint64_t i = 0; __try { i = entry[1]; } __except (EXCEPTION_EXECUTE_HANDLER) { i = 0; }
    o_Unstick(p1, entry);
    if (i) ItemSyncQueueUnstick((void*)(i - 0x20));
}

const uint32_t kImpL1 = 0x2b2950_rva, kImpL2 = 0x2b2750_rva, kImpL3 = 0x2b25c0_rva;
constexpr uint8_t kImpLPrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x08 };
using Imp1Fn = void(*)(void*, int, int64_t); using Imp2Fn = void(*)(void*, int, const float*, void*, void*); using Imp3Fn = void(*)(void*, int, void*, void*);
Imp1Fn o_Imp1 = nullptr; Imp2Fn o_Imp2 = nullptr; Imp3Fn o_Imp3 = nullptr;
bool OthersHit(int kind, const void* shooter) {
    if (!g_Active) return false;
    bool mine = false; __try { auto h = SDK()->GetLocalPlayer(); mine = h && h.m_entityRef && shooter && *(const uint64_t*)shooter == *(const uint64_t*)&h.m_entityRef; } __except (EXCEPTION_EXECUTE_HANDLER) { mine = false; }
    if (Hud::ShowsHit(kind, mine)) return false;
    static std::atomic<uint32_t> n{ 0 }; if (n++ < 30) FileLog("[GL-SHOT] a hit that is not this player's (kind %d): no mark on the crosshair, no hit sound", kind);
    return true;
}
void H_Imp1(void* th, int kind, int64_t st) { if (!OthersHit(kind, (const uint8_t*)st + 0x10)) o_Imp1(th, kind, st); }
void H_Imp2(void* th, int kind, const float* pos, void* shooter, void* who) { if (!OthersHit(kind, shooter)) o_Imp2(th, kind, pos, shooter, who); }
void H_Imp3(void* th, int kind, void* shooter, void* who) { if (!OthersHit(kind, shooter)) o_Imp3(th, kind, shooter, who); }

const uint32_t kContEnter = 0x675330_rva, kContEnd = 0x675790_rva;
constexpr uint8_t kContEnterPrologue[] = { 0x40, 0x57, 0x48, 0x83, 0xec, 0x70 }, kContEndPrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x10 };
using ContFn = void(*)(void*);
ContFn o_ContEnter = nullptr, o_ContEnd = nullptr;
void H_ContEnter(void* mv) { o_ContEnter(mv); NpcSyncQueueContainer(1, mv); }
void H_ContEnd(void* mv) { NpcSyncQueueContainer(2, mv); o_ContEnd(mv); }
const uint32_t kDumpPlace = 0x675640_rva;
constexpr uint8_t kDumpPlacePrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x08 };
using DumpPlaceFn = void(*)(void*, void*, void*);
DumpPlaceFn o_DumpPlace = nullptr;
void H_DumpPlace(void* mv, void* a, void* b) {
    if (o_DumpPlace) o_DumpPlace(mv, a, b);
    if (!g_Active || !mv) return;
    void* actor = nullptr; float root[16]; bool ok = false;
    __try {
        if (*(void**)mv != (void*)(Base() + 0x1e3bc98_rva)) return;
        actor = *(void**)((uint8_t*)mv + 0x50);
        uint8_t* seq = *(uint8_t**)((uint8_t*)mv + 0x68);
        if (actor && seq) { std::memcpy(root, seq + 0x60, 64); ok = true; }
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (ok) NpcSyncNoteDumpRoot(actor, root);
}

const uint32_t kHeroBump = 0x2eebb0_rva, kHeroBumpEnd = 0x2ef9c0_rva;
const uint32_t kBump = 0x162550_rva;
constexpr uint8_t kBumpPrologue[] = { 0x44, 0x88, 0x44, 0x24, 0x18 };
using BumpFn = void(*)(void*, uint8_t, uint8_t, const float*, char);
BumpFn o_Bump = nullptr;
void H_Bump(void* actor, uint8_t a, uint8_t b, const float* dir, char force) {
    const uintptr_t from = (uintptr_t)_ReturnAddress() - (uintptr_t)Base();
    if (g_Active && from >= kHeroBump && from < kHeroBumpEnd) NpcSyncTouched(actor, false, "this player bumped into it");
    o_Bump(actor, a, b, dir, force);
}

const uint32_t kEmitEv = 0x68aa40_rva;
constexpr uint8_t kEmitEvPrologue[] = { 0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10 };
using EmitEvFn = void*(*)(void*, void*, void*);
EmitEvFn o_EmitEv = nullptr;
void* H_EmitEv(void* producer, void* out, void* ev) {
    void* r = o_EmitEv(producer, out, ev);
    if (g_Active) NpcSyncQueueSound((uintptr_t)_ReturnAddress(), producer, ev);
    return r;
}

const uint32_t kQNearest = 0x73d0a0_rva, kQList = 0x73d120_rva;
constexpr uint8_t kQNearestPrologue[] = { 0x48, 0x8b, 0x42, 0x10, 0x4c, 0x8b, 0xd0 }, kQListPrologue[] = { 0x48, 0x89, 0x6c, 0x24, 0x18 };
using QNearestFn = bool(*)(void*, long long*, long long*); using QListFn = void(*)(long long, long long*, void*);
QNearestFn o_QNearest = nullptr; QListFn o_QList = nullptr; uint32_t g_QMarked = 0;
void MarkPeerDragged(long long* arr) {
    __try {
        if (!arr) return;
        const uint64_t cap = (uint64_t)arr[2]; uint8_t* b; uint32_t n;
        if (((cap >> 62) & 1) == 0) { b = (uint8_t*)arr[0]; n = (uint32_t)(((uint8_t*)arr[1] - b) >> 5); } else { b = (uint8_t*)arr; n = (uint32_t)(cap & 0xff); }
        if (!b || n == 0 || n > 64) return;
        for (uint32_t i = 0; i < n; ++i) { uint8_t* e = b + (size_t)i * 32; if ((NpcSyncIsPeerDragged(*(void**)(e + 8)) || NpcSyncIsPeerDraggedRef(*(uint64_t*)e)) && *(int*)(e + 0x18) != 2) { *(int*)(e + 0x18) = 2; if (++g_QMarked <= 5) FileLog("[GL-NPC] hero query: a body the peer is dragging was removed from the local candidates (n=%u)", g_QMarked); } }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
bool H_QNearest(void* q, long long* arr, long long* out) { if (g_Active) MarkPeerDragged(arr); return o_QNearest(q, arr, out); }
void H_QList(long long q, long long* arr, void* out) { if (g_Active) MarkPeerDragged(arr); o_QList(q, arr, out); }

const uint32_t kBodyPick = 0x52a400_rva, kSnapPrompt = 0x66d540_rva;
constexpr uint8_t kBodyPickPrologue[] = { 0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x10, 0x48, 0x89, 0x70, 0x18, 0x55, 0x57, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56 };
constexpr uint8_t kSnapPromptPrologue[] = { 0x40, 0x55, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec, 0xb0, 0x00, 0x00, 0x00 };
using BodyPickFn = void*(*)(void*, void*, int, float*); using SnapPromptFn = void(*)(void*, void*);
BodyPickFn o_BodyPick = nullptr; SnapPromptFn o_SnapPrompt = nullptr; uint32_t g_DragPromptHidden = 0, g_SnapPromptHidden = 0;
void* H_BodyPick(void* self, void* out, int kind, float* dist) {
    void* r = o_BodyPick(self, out, kind, dist);
    if (g_Active && out) {
        __try {
            void** o = (void**)out;
            if (NpcSyncIsPeerDragged(o[1])) { o[0] = nullptr; o[1] = nullptr; if (++g_DragPromptHidden <= 5) FileLog("[GL-NPC] drag prompt suppressed: the peer is dragging this body"); }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return r;
}
void H_SnapPrompt(void* self, void* prompts) {
    struct Saved { uint64_t* slot; uint64_t old; }; Saved saved[8] = {}; int n = 0;
    if (g_Active && self) {
        __try {
            uint8_t* s = (uint8_t*)self; const uint64_t cap = *(uint64_t*)(s + 0x58); uint8_t* b; uint8_t* end;
            if (((cap >> 62) & 1) == 0) { b = *(uint8_t**)(s + 0x48); end = *(uint8_t**)(s + 0x50); }
            else { b = s + 0x48; end = b + (cap & 0xff) * 24; }
            for (uint8_t* e = b; e && e + 16 <= end && n < 8; e += 24) {
                void* actor = *(void**)(e + 8); if (!NpcSyncIsPeerDragged(actor)) continue;
                uint8_t* comp = *(uint8_t**)((uint8_t*)actor + 0x508); if (!comp) continue;
                uint64_t* slot = (uint64_t*)(comp + 0xc0); if (*slot != 0) continue;
                saved[n].slot = slot; saved[n].old = 0; *slot = 1; ++n;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    o_SnapPrompt(self, prompts);
    for (int i = 0; i < n; ++i) if (saved[i].slot) *saved[i].slot = saved[i].old;
    if (n && g_SnapPromptHidden++ < 5) FileLog("[GL-NPC] snap-neck prompt suppressed on %d bod%s the peer is dragging", n, n == 1 ? "y" : "ies");
}

const uint32_t kVictimAct = 0x14ffe0_rva;
constexpr uint8_t kVictimActPrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x08 };
using VictimActFn = void(*)(void*, uint32_t, uint32_t, uint64_t*, uint64_t*, uint32_t, uint8_t, uint32_t, uint32_t);
VictimActFn o_VictimAct = nullptr; std::atomic<bool> g_InActReplay{false};
void H_VictimAct(void* victim, uint32_t p2, uint32_t p3, uint64_t* p4, uint64_t* p5, uint32_t p6, uint8_t p7, uint32_t p8, uint32_t p9) {
    if (g_Active && !g_InActReplay) NpcSyncQueueAct((uintptr_t)_ReturnAddress(), victim, p2, p3, p6, p7, p8, p9);
    o_VictimAct(victim, p2, p3, p4, p5, p6, p7, p8, p9);
}

const uint32_t kCCReg = 0x171320_rva, kCCPoolRva = 0x30da960_rva, kCCStartMarker = 0xCC000001u;
constexpr uint8_t kCCRegPrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x20, 0x57 };
using CCRegFn = uint64_t(*)(void*, uint64_t*, char, char, uint64_t, char);
CCRegFn o_CCReg = nullptr; std::atomic<bool> g_InCCReplay{false};
uint64_t H_CCReg(void* pool, uint64_t* p2, char p3, char p4, uint64_t p5, char p6) {
    if (g_Active && !g_InCCReplay && (uint8_t*)pool == Base() + kCCPoolRva) {
        void* victim = nullptr; __try { victim = (void*)p2[1]; } __except (EXCEPTION_EXECUTE_HANDLER) { victim = nullptr; }
        if (victim) NpcSyncQueueAct((uintptr_t)_ReturnAddress(), victim, kCCStartMarker, (uint32_t)(uint8_t)p3, (uint32_t)(uint8_t)p4, (uint8_t)p6, 0, 0);
    }
    return o_CCReg(pool, p2, p3, p4, p5, p6);
}

const uint32_t kMayStrike = 0x6b8db0_rva, kVtCloseCombat = 0x1e436f0_rva, kFightOver = 0x6b4b40_rva;
constexpr uint8_t kMayStrikePrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x6c, 0x24, 0x10, 0x48, 0x89, 0x74, 0x24, 0x18 }, kFightOverPrologue[] = { 0x40, 0x53, 0x48, 0x83, 0xec, 0x40, 0xf3, 0x0f, 0x10, 0x05 };
using MayStrikeFn = uint64_t(*)(void*, int, void*, void**); MayStrikeFn o_MayStrike = nullptr;
uint64_t H_MayStrike(void* movement, int kind, void* item, void** who) {
    if (g_Active && who) {
        void* actor = nullptr; __try { actor = who[1]; } __except (EXCEPTION_EXECUTE_HANDLER) { actor = nullptr; }
        if (actor && NpcSyncIsPeerDragged(actor)) { static uint32_t n = 0; if (n++ < 10) FileLog("[GL-NPC] fist fight not offered: the other player has hold of this person"); return 0; }
    }
    return o_MayStrike(movement, kind, item, who);
}

const uint32_t kFlinchA = 0x6a8010_rva, kFlinchB = 0x6a78c0_rva, kCCFlinchA = 0xCC000002u, kCCFlinchB = 0xCC000003u;
constexpr uint8_t kFlinchPrologue[] = { 0x40, 0x53, 0x56, 0x57, 0x41, 0x54, 0x41, 0x57, 0x48, 0x81, 0xec, 0xd0, 0x00, 0x00, 0x00 };
using FlinchEvtFn = uint64_t(*)(void*, void*);
FlinchEvtFn o_FlinchA = nullptr, o_FlinchB = nullptr;
void* ResolveFlinchActor(void* event, void* context) {
    using BeFn = void*(*)(void*, void**, uint64_t); using CastFn = void*(*)(void*, void*);
    __try {
        if (!event || !context) return nullptr;
        void* node = nullptr;
        ((BeFn)(Base() + 0x37e960_rva))(context, &node, *(uint64_t*)((uint8_t*)event + 4));
        if (!node) return nullptr;
        void* root = *(void**)context ? **(void***)context : ((void**)context)[1];
        if (!root) return nullptr;
        void* mid = *(void**)((uint8_t*)root + 8); if (!mid) return nullptr;
        void* ent = *(void**)((uint8_t*)mid + 0x12f8); if (!ent) return nullptr;
        if (!((CastFn)(Base() + 0xf19a30_rva))(ent, Base() + 0x464ab70_rva)) return nullptr;
        void* raw = *(void**)(Base() + 0x3c1ec98_rva);
        void* slot = ((void**)node)[2];
        if (slot) { void* p = *(void**)((uint8_t*)slot + 8); if (p) raw = *(void**)p; }
        if (!raw) return nullptr;
        return ((CastFn)(Base() + 0xf19a30_rva))(raw, Base() + 0x4634020_rva);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void* g_FlEchoA[8] = {}; uint64_t g_FlEchoT[8] = {}; int g_FlEchoN = 0;
void FlinchJustApplied(void* actor) {
    if (!actor) return; const uint64_t ms = GetTickCount64(); g_FlEchoA[g_FlEchoN] = actor; g_FlEchoT[g_FlEchoN] = ms; g_FlEchoN = (g_FlEchoN + 1) & 7;
}
void NoteFlinch(void* event, void* context, uint32_t rva, uint32_t marker) {
    if (!g_Active || g_InActReplay.load()) return;
    void* actor = ResolveFlinchActor(event, context); if (!actor) return;
    const uint64_t ms = GetTickCount64();
    for (int i = 0; i < 8; ++i) if (g_FlEchoA[i] == actor && ms - g_FlEchoT[i] < 700) return;
    static void* sA[8] = {}; static uint64_t sT[8] = {}; static int sSlot = 0;
    for (int i = 0; i < 8; ++i) if (sA[i] == actor && ms - sT[i] < 220) return;
    sA[sSlot] = actor; sT[sSlot] = ms; sSlot = (sSlot + 1) & 7;
    NpcSyncQueueAct((uintptr_t)Base() + rva, actor, marker, 0, 0, 0, 0, 0);
}
uint64_t H_FlinchA(void* event, void* context) { NoteFlinch(event, context, kFlinchA, kCCFlinchA); return o_FlinchA(event, context); }
uint64_t H_FlinchB(void* event, void* context) { NoteFlinch(event, context, kFlinchB, kCCFlinchB); return o_FlinchB(event, context); }

const uint32_t kSetOrder = 0x143130_rva;
constexpr uint8_t kSetOrderPrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x10 };
using SetOrderFn = void(*)(void*, void*, uint32_t, int64_t);
SetOrderFn o_SetOrder = nullptr;
void H_SetOrder(void* member, void* order, uint32_t flag, int64_t r9) {
    if (g_Active) {
        Perf::Scope perf_(Perf::SetOrder);
        if (NpcSyncYieldOrder(member, order)) return;
        NpcSyncQueueOrder(member, order, flag);
    }
    o_SetOrder(member, order, flag, r9);
}

const uint32_t kTension = 0x6aabc0_rva;
constexpr uint8_t kTensionPrologue[] = { 0x40, 0x53, 0x48, 0x83, 0xEC, 0x20 };
using TensionFn = int64_t(*)(void*, void*);
TensionFn o_Tension = nullptr;
void* TensionActorSeh(void* ref) {
    if (!ref) return nullptr;
    __try {
        void* p = *(void**)ref;
        void* ent = p ? *(void**)p : *(void**)((uint8_t*)ref + 8);
        if (!ent) return nullptr;
        return *(void**)((uint8_t*)ent + 8);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
int TensionValueSeh(void* behavior) {
    if (!behavior) return -1;
    __try { return *(int*)((uint8_t*)behavior + 4); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
int64_t H_Tension(void* behavior, void* ref) {
    if (g_Active && behavior && ref) {
        void* actor = TensionActorSeh(ref);
        const int tension = TensionValueSeh(behavior);
        if (actor && tension >= 0 && tension <= 8 && !NpcSyncNoteTension(actor, tension)) return 0;
    }
    return o_Tension ? o_Tension(behavior, ref) : 0;
}

const uint32_t kMemberCtor = 0x142ec0_rva;
constexpr uint8_t kMemberCtorPrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x08 };
using MemberCtorFn = void*(*)(void*, void*, void*, int, void*);
MemberCtorFn o_MemberCtor = nullptr;
void* H_MemberCtor(void* m, void* p2, void* p3, int p4, void* p5) {
    void* r = o_MemberCtor(m, p2, p3, p4, p5);
    if (g_Active) NpcSyncOnMember(m);
    return r;
}

const uint32_t kSeqStart = 0x155220_rva, kSeqEnd = 0x153350_rva;
constexpr uint8_t kSeqStartPrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x10 }, kSeqEndPrologue[] = { 0x40, 0x53, 0x48, 0x83, 0xec, 0x30 };
using SeqStartFn = void**(*)(void*, void**, const void*, const void*, uint64_t, uint8_t, float, uint8_t); using SeqEndFn = void(*)(void*, char);
SeqStartFn o_SeqStart = nullptr; SeqEndFn o_SeqEnd = nullptr;
void** H_SeqStart(void* actor, void** out, const void* a, const void* b, uint64_t p5, uint8_t p6, float p7, uint8_t p8) {
    if (g_Active) NpcSyncSeqStarting((uintptr_t)_ReturnAddress(), actor);
    void** r = o_SeqStart(actor, out, a, b, p5, p6, p7, p8);
    if (g_Active) NpcSyncQueueSeqStart((uintptr_t)_ReturnAddress(), actor, out, a, b, p6, p7, p8);
    return r;
}
void H_SeqEnd(void* actor, char flag) { if (g_Active && flag) NpcSyncQueueSeqEnd((uintptr_t)_ReturnAddress(), actor); o_SeqEnd(actor, flag); }
const uint32_t kTdFinish = 0x663bc0_rva;
constexpr uint8_t kTdFinishPrologue[] = { 0x48, 0x8b, 0xc4, 0x48, 0x89, 0x58, 0x20, 0x55, 0x56, 0x57, 0x41, 0x56, 0x41, 0x57, 0x48, 0x81, 0xec, 0xf0, 0x0, 0x0, 0x0 };
using TdFinishFn = void(*)(void*, uint8_t);
TdFinishFn o_TdFinish = nullptr;
const char* TdEndName(uint32_t dir) {
    switch (dir) {
    case 0x16: return "EndLeft90";
    case 0x17: return "EndLeft45";
    case 0x18: return "EndFront";
    case 0x19: return "EndRight45";
    case 0x1a: return "EndRight90";
    default: return nullptr;
    }
}
void H_TdFinish(void* mv, uint8_t pacify) {
    if (o_TdFinish) o_TdFinish(mv, pacify);
    if (!g_Active || !mv) return;
    __try {
        void* victim = *(void**)((uint8_t*)mv + 0x688);
        const uint32_t dir = *(uint32_t*)((uint8_t*)mv + 0x8f98);
        if (victim) NpcSyncQueueSeqBeat(victim, pacify ? "TakeDownPacify" : "TakeDownKill", TdEndName(dir));
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
const uint32_t kHeroHide = 0x300c50_rva; constexpr uint8_t kHeroHidePrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x08 };
using HeroHideFn = void(*)(void*, char, uint8_t); HeroHideFn o_HeroHide = nullptr;
void H_HeroHide(void* hero, char on, uint8_t mask) { if (g_Active && on && mask == 4 && NpcSyncBlockHeroHide(hero, (uintptr_t)_ReturnAddress())) return; o_HeroHide(hero, on, mask); }
const uint32_t kSetMove = 0x2f9370_rva, kVtDragBody = 0x1e3c038_rva, kVtSnapNeck = 0x1e42710_rva, kVtSilentTakedown = 0x1e429f0_rva, kHeroMoveArr = 0xAA8, kHeroCurMv = 0xAA0, kHeroMoveCnt = 0x25;
constexpr uint8_t kSetMovePrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x10 };
using SetMoveFn = void(*)(void*, int, void*, uint8_t);
SetMoveFn o_SetMove = nullptr; uint32_t g_MoveBlocked = 0;
bool MoveRefused(void* hero, int type) {
    __try {
        if (!hero || type < 0 || type >= (int)kHeroMoveCnt) return false;
        uint8_t* h = (uint8_t*)hero; uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr);
        void* cur = *(void**)(h + kHeroCurMv); void* tgt = *(void**)(h + kHeroMoveArr + (size_t)type * 8);
        if (!cur || !tgt) return false;
        void* cv = *(void**)cur; void* tv = *(void**)tgt;
        if (cv == base + kVtDragBody && (tv == base + kVtSnapNeck || tv == base + kVtSilentTakedown)) return true;

        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void H_SetMove(void* hero, int type, void* p3, uint8_t flag) {
    if (g_Active && MoveRefused(hero, type)) { if (++g_MoveBlocked <= 10 || g_MoveBlocked % 200 == 0) FileLog("[GL-NPC] hero is dragging a body: neck snap / takedown / second drag refused (movement type %d, n=%u)", type, g_MoveBlocked); return; }
    if (g_Active) {
        static uint32_t n = 0;
        if (n < 120) { __try { uint8_t* h = (uint8_t*)hero; uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr);
            void* tgt = (type >= 0 && type < (int)kHeroMoveCnt) ? *(void**)(h + kHeroMoveArr + (size_t)type * 8) : nullptr; void* cur = *(void**)(h + kHeroCurMv);
            ++n; FileLog("[GL-MOVE] hero movement switch type %d -> vtable exe+0x%llX (from exe+0x%llX) flag %u", type, tgt ? (unsigned long long)(*(uint8_t**)tgt - b) : 0ull, cur ? (unsigned long long)(*(uint8_t**)cur - b) : 0ull, (unsigned)flag); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    }
    o_SetMove(hero, type, p3, flag);
}

using AimFn = void*(*)(void*, void*);
using HeroHitFn = bool(*)(void*, void*);
AimFn o_Aim = nullptr; HeroHitFn o_HeroHit = nullptr;
void* volatile g_AimWeapon = nullptr; float g_Aim[12];
std::atomic<bool> g_InReplay{false};
std::atomic<uint64_t> g_BlockUntilUs{0}, g_LastLocalFireUs{0};
uint32_t g_AimLog = 0, g_AimHits = 0;
uint32_t g_Seq = 0, g_Tx = 0, g_Rx = 0, g_Replayed = 0, g_NoWeapon = 0, g_HeroBlocked = 0, g_NpcBlocked = 0, g_Faults = 0;
char g_Status[400] = "not installed";

void* H_Aim(void* w, void* out) {
    void* r = o_Aim(w, out);
    if (w && w == g_AimWeapon && out) {
        __try {
            if (g_AimLog < 12) { ++g_AimLog; float* o = (float*)out; FileLog("[GL-SHOT] aim override: game aim pos (%.2f,%.2f,%.2f) y-axis (%.2f,%.2f,%.2f) -> shooter's pos (%.2f,%.2f,%.2f) y-axis (%.2f,%.2f,%.2f)",
                                                    o[9], o[10], o[11], o[3], o[4], o[5], g_Aim[9], g_Aim[10], g_Aim[11], g_Aim[3], g_Aim[4], g_Aim[5]); }
            std::memcpy(out, g_Aim, 0x30); ++g_AimHits;
        } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; }
    }
    return r;
}
const uint32_t kGunHit = 0x70ac90_rva;
constexpr uint8_t kGunHitIs[14] = { 0x40,0x53,0x57,0x48,0x83,0xec,0x38,0x80,0xb9,0xc8,0x05,0,0,0 };
using GunHitFn = void (*)(uint8_t*, void**); GunHitFn o_GunHit = nullptr;
struct TheirGun { std::atomic<void*> w{ nullptr }; std::atomic<uint64_t> us{ 0 }; }; TheirGun g_TheirGun[16]; std::atomic<uint64_t> g_PeerShotMs{ 0 };
void NoteTheirGun(void* w) {
    TheirGun* use = &g_TheirGun[0]; for (TheirGun& g : g_TheirGun) { if (g.w == w) { use = &g; break; } if (g.us < use->us) use = &g; }
    use->w = w; use->us = NowUs(); g_PeerShotMs = GetTickCount64();
}
bool IsTheirGun(const void* w) { const uint64_t now = NowUs(); for (const TheirGun& g : g_TheirGun) if (g.w == w && now - g.us < 3000000) return true; return false; }
void H_GunHit(uint8_t* w, void** actor) {
    if (!g_Active || !IsTheirGun(w)) { o_GunHit(w, actor); return; }
    __try { if (actor) *actor = nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    static uint32_t n = 0; if (n++ < 20) FileLog("[GL-SHOT] a hit by a gun of the other game gives no hit mark here");
}
bool ReplayDamageWindow() {
    const uint64_t now = NowUs();
    if (!(g_InReplay || now < g_BlockUntilUs)) return false;
    return now - g_LastLocalFireUs >= kReplayBlockUs;
}
struct FiredAt { float p[3]; uint64_t us; bool mine; };
FiredAt g_FiredAt[48]; uint32_t g_FiredN = 0; std::mutex g_FiredMu; uint32_t g_HitLog = 0;
constexpr uint64_t kFiredUs = 1500000; constexpr float kFiredM = 1.5f;
void NoteFired(const float p[3], bool mine) { std::lock_guard<std::mutex> l(g_FiredMu); FiredAt& f = g_FiredAt[g_FiredN++ % 48]; std::memcpy(f.p, p, 12); f.us = NowUs(); f.mine = mine; }
int ShotOrigin(const void* hitInfo, float* nearest) {
    *nearest = -1.f; float o[3]; bool bullet = false;
    __try { const uint8_t* h = (const uint8_t*)hitInfo; if (!h) return -1; bullet = h[0x160] & 1; std::memcpy(o, h + 0x1e0, 12); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    if (!bullet || !std::isfinite(o[0] + o[1] + o[2]) || std::fabs(o[0]) > 1e5f || std::fabs(o[1]) > 1e5f || (o[0] == 0.f && o[1] == 0.f && o[2] == 0.f)) return -1;
    const uint64_t now = NowUs(); float best = 1e30f; bool mine = true;
    std::lock_guard<std::mutex> l(g_FiredMu);
    for (const FiredAt& f : g_FiredAt) {
        if (!f.us || now - f.us > kFiredUs) continue;
        const float x = f.p[0] - o[0], y = f.p[1] - o[1], z = f.p[2] - o[2], d = std::sqrt(x * x + y * y + z * z);
        if (d < best) { best = d; mine = f.mine; }
    }
    if (best < 1e29f) *nearest = best;
    return best <= kFiredM && !mine ? 1 : 0;
}
bool ReplayedHit(const void* hitInfo) {
    float d; const int o = ShotOrigin(hitInfo, &d); const bool r = g_InReplay || (o < 0 ? ReplayDamageWindow() : o == 1);
    if (g_HitLog < 40 && (o == 1 || d >= 0.f || r)) { ++g_HitLog; FileLog("[GL-SHOT] hit: %s, nearest known shot origin %.2f m -> %s", o < 0 ? "not a bullet" : "bullet", d, r ? "blocked (replayed shot)" : "counts"); }
    return r;
}
std::atomic<int> g_HitWatch{0};
void HeroHp(void* ch, float* hp) { __try { uint8_t* h = *(uint8_t**)((uint8_t*)ch + 0xe58); *hp = -1.f; if (h) ProtectedGet(h + 0x228, *hp); } __except (EXCEPTION_EXECUTE_HANDLER) { *hp = -1.f; } }
bool H_HeroHit(void* ch, void* hitInfo) {
    if (g_HitWatch > 0) {
        --g_HitWatch; float a = 0.f, b = 0.f; HeroHp(ch, &a); const bool blocked = ReplayedHit(hitInfo); const bool r = blocked ? false : o_HeroHit(ch, hitInfo); HeroHp(ch, &b);
        FileLog("[GL-DN] hit after a revive: health %.1f -> %.1f%s", a, b, blocked ? " (replayed shot, blocked)" : ""); return r;
    }
    if (ReplayedHit(hitInfo)) { if (++g_HeroBlocked <= 20) FileLog("[GL-SHOT] hero hit from a replayed shot blocked (n=%u)", g_HeroBlocked); return false; }
    return o_HeroHit(ch, hitInfo);
}

bool AimFrame(ZHM5ItemWeapon* w, float out[12]) {
    if (!o_Aim || !w) return false;
    __try { alignas(16) float tmp[16] = {}; o_Aim(w, tmp); std::memcpy(out, tmp, 48); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return false; }
}
bool Muzzle(ZHM5ItemWeapon* w, float pos[3], float dir[3]) {
    __try {
        auto* sp = w->m_MuzzleExit ? w->m_MuzzleExit.QueryInterface<ZSpatialEntity>() : nullptr; if (!sp) return false;
        const SMatrix m = sp->GetObjectToWorldMatrix();
        pos[0] = m.Trans.x; pos[1] = m.Trans.y; pos[2] = m.Trans.z;
        if (dir) { dir[0] = m.YAxis.x; dir[1] = m.YAxis.y; dir[2] = m.YAxis.z; }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool RepoOf(ZHM5Item* it, uint8_t out[16]) {
    __try { if (!it->m_pItemConfigDescriptor) return false; std::memcpy(out, &it->m_pItemConfigDescriptor->m_ItemID, 16); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
constexpr size_t kAimTargetOff = 0x920;
bool ReadAimTarget(void* w, float t[3]) {
    __try { std::memcpy(t, (uint8_t*)w + kAimTargetOff, 12); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return std::isfinite(t[0]) && std::isfinite(t[1]) && std::isfinite(t[2]) && (t[0] != 0 || t[1] != 0 || t[2] != 0) && std::fabs(t[0]) < 1e6f && std::fabs(t[1]) < 1e6f && std::fabs(t[2]) < 1e6f;
}
bool WriteAimTarget(void* w, const float t[3]) {
    __try { std::memcpy((uint8_t*)w + kAimTargetOff, t, 12); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool OwnerAimInfo(void* w, bool* hasOwner, bool* hasIface, uint8_t* flag, float v[4]) {
    __try {
        void* owner = *(void**)((uint8_t*)w + 0x358); *hasOwner = owner != nullptr; *hasIface = false; *flag = 0; v[0] = v[1] = v[2] = v[3] = 0;
        if (!owner) return true;
        using IfaceFn = void*(*)(void*, const void*);
        uint8_t* c = (uint8_t*)((IfaceFn)(Base() + 0xf19a30_rva))(owner, Base() + 0x4634020_rva); if (!c) return true;
        *hasIface = true; *flag = c[0x1411]; std::memcpy(v, c + 0x1420, 16); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}bool IsLocalHeroWeapon(ZHM5ItemWeapon* w) {
    __try { auto h = SDK()->GetLocalPlayer(); return h && h.m_entityRef && w->m_pOwner == h.m_entityRef; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
ZHM5ItemWeapon* FindGhostWeapon(const uint8_t repo[16], const float muzzle[3], float* bestD, int* nCand) {
    ZHM5ItemWeapon* best = nullptr; float bd = 1e30f; *nCand = 0;
    auto* list = WorldItems(); if (!list) return nullptr;
    auto& items = *list;
    for (size_t i = 0; i < items.size() && i < 4000; ++i) {
        __try {
            ZEntityRef r = items[i].m_entityRef; if (!r) continue;
            auto* w = r.QueryInterface<ZHM5ItemWeapon>(); if (!w) continue;
            uint8_t rp[16]; if (!RepoOf(w, rp) || std::memcmp(rp, repo, 16)) continue;
            if (IsLocalHeroWeapon(w)) continue;
            { bool ho = false, hi = false; uint8_t fl = 0; float v[4]; if (OwnerAimInfo(w, &ho, &hi, &fl, v) && hi) continue; }
            float m[3]; if (!Muzzle(w, m, nullptr)) continue;
            ++*nCand;
            const float d = (m[0] - muzzle[0]) * (m[0] - muzzle[0]) + (m[1] - muzzle[1]) * (m[1] - muzzle[1]) + (m[2] - muzzle[2]) * (m[2] - muzzle[2]);
            if (d < bd) { bd = d; best = w; }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    *bestD = best ? std::sqrt(bd) : -1.f;
    return best;
}
uint64_t OwnerKey(ZHM5ItemWeapon* w) { __try { return w->m_pOwner ? EntityKey(w->m_pOwner) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
void QueueNpcShot(ZHM5ItemWeapon* w, bool may) {
    NpcShotPayload p{}; p.Actor = OwnerKey(w); if (!p.Actor || !RepoOf(w, p.Repo) || !Muzzle(w, p.Muzzle, nullptr)) return;
    p.HaveAim = AimFrame(w, p.Aim) ? 1 : 0; p.MayStartSound = may ? 1 : 0;
    bool ho = false, hi = false; uint8_t fl = 0; float v[4];
    if (OwnerAimInfo(w, &ho, &hi, &fl, v) && hi && !fl && std::isfinite(v[0] + v[1] + v[2]) && (v[0] != 0.f || v[1] != 0.f || v[2] != 0.f)) { std::memcpy(p.Target, v, 12); p.HaveTarget = 1; }
    else p.HaveTarget = ReadAimTarget(w, p.Target) ? 1 : 0;
    NpcSyncQueueShot(p);
}
constexpr size_t kFirearm = 0x508, kEndSlot = 0x198 / 8; const uint32_t kEndBurst = 0x706b60_rva;
Bursts g_Firing; std::atomic<uint32_t> g_HeroOver{ 0 }; ZHM5ItemWeapon* g_PartnerGun = nullptr;
int StopSoundSeh(ZHM5ItemWeapon* w) {
    __try {
        uint8_t* part = (uint8_t*)w + kFirearm; void** vt = *(void***)part; if (!vt || vt[kEndSlot] != (void*)(Base() + kEndBurst)) return 0;
        ((void (*)(void*))vt[kEndSlot])(part); return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
int EndBurst(ZHM5ItemWeapon* w, const char* why) {
    const bool was = g_InReplay; g_InReplay = true; const int r = StopSoundSeh(w); g_InReplay = was;
    static uint32_t n = 0; if (++n <= 60 || r <= 0) FileLog("[GL-SHOT] burst of gun %p over (%s) -> sound %s", (void*)w, why, r > 0 ? "ended" : r ? "FAULT" : "left (unexpected weapon table)");
    return r;
}
void StopAllSounds(const char* why) {
    const auto all = g_Firing.All(); g_Firing.Clear(); g_PartnerGun = nullptr; if (all.empty()) return;
    int ok = 0; for (void* w : all) ok += EndBurst((ZHM5ItemWeapon*)w, why) > 0;
    FileLog("[GL-SHOT] %s: %d of %zu shooting sounds stopped", why, ok, all.size());
}
int CallFire(ZHM5ItemWeapon* w, bool may) {
    __try { return Hooks::ZHM5ItemWeapon_FireProjectiles->CallOriginal(w, may) ? 1 : 2; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

const uint32_t kMoveSubmit = 0x3b8f10_rva;
constexpr uint8_t kMoveSubmitPrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x10, 0x48, 0x89, 0x6c, 0x24, 0x18, 0x48, 0x89, 0x74, 0x24, 0x20 };
using MoveSubmitFn = void(*)(void*, void*);
MoveSubmitFn o_MoveSubmit = nullptr;
thread_local bool t_LocoReplay = false;
void H_MoveSubmit(void* anim, void* req) {
    if (!t_LocoReplay && g_Active && anim && req) {
        NpcSyncNoteLocomotion(anim, req);
        if (!NpcSyncOwnsLocomotion(anim, req, (uintptr_t)_ReturnAddress())) return;
    }
    if (o_MoveSubmit) o_MoveSubmit(anim, req);
}
}

void HeroForceMovement(void* hero, int type) {
    if (!hero || type < 0) return;
    if (o_SetMove) { o_SetMove(hero, type, nullptr, 0); return; }
    if (std::memcmp(Base() + kSetMove, kSetMovePrologue, sizeof kSetMovePrologue) == 0)
        ((SetMoveFn)(Base() + kSetMove))(hero, type, nullptr, 0);
}

void* InstallNearHook(uint32_t rva, const uint8_t* expected, int n, void* hook) { return HookNear(rva, expected, n, hook); }
bool InstallWeaponReplay() {
    NpcPoseInstall(); NpcSyncInstallNoise();
    o_Aim = (AimFn)HookNear(kAimFrame, kAimFramePrologue, sizeof(kAimFramePrologue), (void*)&H_Aim);
    o_HeroHit = (HeroHitFn)HookNear(kHeroHit, kHeroHitPrologue, sizeof(kHeroHitPrologue), (void*)&H_HeroHit);
    o_ThrowImpact = (ThrowImpactFn)HookNear(kThrowImpact, kThrowImpactPrologue, sizeof(kThrowImpactPrologue), (void*)&H_ThrowImpact);
    FileLog("[GL-ITEM] item impact handler exe+0x%X %s", kThrowImpact, o_ThrowImpact ? "hooked" : "prologue MISMATCH (no impact sound sync)");
    o_Stick = (StickFn)HookNear(kStick, kStickPrologue, sizeof(kStickPrologue), (void*)&H_Stick);
    o_Unstick = (UnstickFn)HookNear(kUnstick, kUnstickPrologue, sizeof(kUnstickPrologue), (void*)&H_Unstick);
    FileLog("[GL-ITEM] item sticks in a body exe+0x%X %s, comes loose exe+0x%X %s", kStick, o_Stick ? "hooked" : "prologue MISMATCH", kUnstick, o_Unstick ? "hooked" : "prologue MISMATCH");
    o_ContEnter = (ContFn)HookNear(kContEnter, kContEnterPrologue, sizeof(kContEnterPrologue), (void*)&H_ContEnter);
    o_ContEnd = (ContFn)HookNear(kContEnd, kContEndPrologue, sizeof(kContEndPrologue), (void*)&H_ContEnd);
    FileLog("[GL-NPC] container movement hooks: enter exe+0x%X %s, end exe+0x%X %s", kContEnter, o_ContEnter ? "hooked" : "prologue MISMATCH", kContEnd, o_ContEnd ? "hooked" : "prologue MISMATCH");
    o_DumpPlace = (DumpPlaceFn)HookNear(kDumpPlace, kDumpPlacePrologue, sizeof(kDumpPlacePrologue), (void*)&H_DumpPlace);
    FileLog("[GL-NPC] dump clip root exe+0x%X %s", kDumpPlace, o_DumpPlace ? "hooked (the body follows the hero's hands)" : "prologue MISMATCH");
    o_EmitEv = (EmitEvFn)HookNear(kEmitEv, kEmitEvPrologue, sizeof(kEmitEvPrologue), (void*)&H_EmitEv);
    FileLog("[GL-NPC] AI sound emitter exe+0x%X %s", kEmitEv, o_EmitEv ? "hooked (hero-movement events are forwarded)" : "prologue MISMATCH (no alert sync)");
    o_QNearest = (QNearestFn)HookNear(kQNearest, kQNearestPrologue, sizeof(kQNearestPrologue), (void*)&H_QNearest);
    o_QList = (QListFn)HookNear(kQList, kQListPrologue, sizeof(kQListPrologue), (void*)&H_QList);
    FileLog("[GL-NPC] hero candidate queries exe+0x%X %s, exe+0x%X %s", kQNearest, o_QNearest ? "hooked" : "prologue MISMATCH", kQList, o_QList ? "hooked" : "prologue MISMATCH");
    o_BodyPick = (BodyPickFn)HookNear(kBodyPick, kBodyPickPrologue, sizeof(kBodyPickPrologue), (void*)&H_BodyPick);
    o_SnapPrompt = (SnapPromptFn)HookNear(kSnapPrompt, kSnapPromptPrologue, sizeof(kSnapPromptPrologue), (void*)&H_SnapPrompt);
    FileLog("[GL-NPC] drag prompt picker exe+0x%X %s, snap-neck prompt exe+0x%X %s", kBodyPick, o_BodyPick ? "hooked" : "prologue MISMATCH", kSnapPrompt, o_SnapPrompt ? "hooked" : "prologue MISMATCH");
    o_CCReg = (CCRegFn)HookNear(kCCReg, kCCRegPrologue, sizeof(kCCRegPrologue), (void*)&H_CCReg);
    o_MayStrike = (MayStrikeFn)HookNear(kMayStrike, kMayStrikePrologue, sizeof(kMayStrikePrologue), (void*)&H_MayStrike);
    FileLog("[GL-NPC] fist fight check exe+0x%X %s", kMayStrike, o_MayStrike ? "hooked (nobody is fought by both players at once)" : "prologue MISMATCH");
    FileLog("[GL-NPC] close-combat victim registration exe+0x%X %s", kCCReg, o_CCReg ? "hooked (fist fights are forwarded)" : "prologue MISMATCH (no fist-fight sync)");
    o_FlinchA = (FlinchEvtFn)HookNear(kFlinchA, kFlinchPrologue, sizeof(kFlinchPrologue), (void*)&H_FlinchA);
    o_FlinchB = (FlinchEvtFn)HookNear(kFlinchB, kFlinchPrologue, sizeof(kFlinchPrologue), (void*)&H_FlinchB);
    FileLog("[GL-NPC] punch flinch events exe+0x%X %s, exe+0x%X %s", kFlinchA, o_FlinchA ? "hooked" : "prologue MISMATCH", kFlinchB, o_FlinchB ? "hooked" : "prologue MISMATCH");
    o_VictimAct = (VictimActFn)HookNear(kVictimAct, kVictimActPrologue, sizeof(kVictimActPrologue), (void*)&H_VictimAct);
    FileLog("[GL-NPC] victim reaction entry exe+0x%X %s", kVictimAct, o_VictimAct ? "hooked (hero-movement reactions are forwarded)" : "prologue MISMATCH (no reaction sync)");
    o_SetOrder = (SetOrderFn)HookNear(kSetOrder, kSetOrderPrologue, sizeof(kSetOrderPrologue), (void*)&H_SetOrder);
    FileLog("[GL-NPC] AI order sink (ZSituationMember::SetOrder) exe+0x%X %s", kSetOrder, o_SetOrder ? "hooked (move orders are replayed on the peer)" : "prologue MISMATCH (no AI order sync)");
    o_Tension = (TensionFn)HookNear(kTension, kTensionPrologue, sizeof(kTensionPrologue), (void*)&H_Tension);
    FileLog("[GL-NPC] knowledge tension exe+0x%X %s", kTension, o_Tension ? "hooked (alert state is forwarded)" : "prologue MISMATCH (no tension sync)");
    o_MemberCtor = (MemberCtorFn)HookNear(kMemberCtor, kMemberCtorPrologue, sizeof(kMemberCtorPrologue), (void*)&H_MemberCtor);
    FileLog("[GL-NPC] situation member constructor exe+0x%X %s", kMemberCtor, o_MemberCtor ? "hooked (newest member per NPC is tracked for alert replay)" : "prologue MISMATCH");
    o_SeqStart = (SeqStartFn)HookNear(kSeqStart, kSeqStartPrologue, sizeof(kSeqStartPrologue), (void*)&H_SeqStart);
    o_SeqEnd = (SeqEndFn)HookNear(kSeqEnd, kSeqEndPrologue, sizeof(kSeqEndPrologue), (void*)&H_SeqEnd);
    o_TdFinish = (TdFinishFn)HookNear(kTdFinish, kTdFinishPrologue, sizeof(kTdFinishPrologue), (void*)&H_TdFinish);
    FileLog("[GL-NPC] victim animation start exe+0x%X %s, end exe+0x%X %s", kSeqStart, o_SeqStart ? "hooked" : "prologue MISMATCH (no struggle sync)", kSeqEnd, o_SeqEnd ? "hooked" : "prologue MISMATCH");
    FileLog("[GL-NPC] takedown finish exe+0x%X %s", kTdFinish, o_TdFinish ? "hooked (struggle finish is forwarded)" : "prologue MISMATCH (no struggle-finish sync)");
    o_HeroHide = (HeroHideFn)HookNear(kHeroHide, kHeroHidePrologue, sizeof(kHeroHidePrologue), (void*)&H_HeroHide);
    FileLog("[GL-NPC] hero hidden-flag setter exe+0x%X %s", kHeroHide, o_HeroHide ? "hooked (closet replay cannot hide the watching hero)" : "prologue MISMATCH");
    o_Imp1 = (Imp1Fn)HookNear(kImpL1, kImpLPrologue, sizeof(kImpLPrologue), (void*)&H_Imp1);
    o_Imp2 = (Imp2Fn)HookNear(kImpL2, kImpLPrologue, sizeof(kImpLPrologue), (void*)&H_Imp2);
    o_Imp3 = (Imp3Fn)HookNear(kImpL3, kImpLPrologue, sizeof(kImpLPrologue), (void*)&H_Imp3);
    FileLog("[GL-ITEM] bullet impact listener handlers exe+0x%X/0x%X/0x%X %s/%s/%s", kImpL1, kImpL2, kImpL3, o_Imp1 ? "hooked" : "MISMATCH", o_Imp2 ? "hooked" : "MISMATCH", o_Imp3 ? "hooked" : "MISMATCH");
    InstallBreakables();
    o_Bump = (BumpFn)HookNear(kBump, kBumpPrologue, sizeof(kBumpPrologue), (void*)&H_Bump);
    FileLog("[GL-NPC] bump handler exe+0x%X %s", kBump, o_Bump ? "hooked (whoever bumps into an NPC gets its reaction)" : "prologue MISMATCH (no bump sync)");
    o_SetMove = (SetMoveFn)HookNear(kSetMove, kSetMovePrologue, sizeof(kSetMovePrologue), (void*)&H_SetMove);
    FileLog("[GL-NPC] hero movement switch exe+0x%X %s", kSetMove, o_SetMove ? "hooked (no neck snap / takedown while dragging a body)" : "prologue MISMATCH (drag restriction unavailable)");
    o_MoveSubmit = (MoveSubmitFn)HookNear(kMoveSubmit, kMoveSubmitPrologue, sizeof(kMoveSubmitPrologue), (void*)&H_MoveSubmit);
    FileLog("[GL-WALK] locomotion submit exe+0x%X %s", kMoveSubmit, o_MoveSubmit ? "hooked (a patrol waypoint is replayed on the peer)" : "prologue MISMATCH (walk stays on MoveTo)");
    NpcSyncInstallContainerRegistry();
    sprintf_s(g_Status, "aim frame +0x%X %s, hero hit +0x%X %s, marks of the other game's hits %s", kAimFrame, o_Aim ? "hooked" : "MISMATCH (replays use the ghost's own aim)",
              kHeroHit, o_HeroHit ? "hooked" : "MISMATCH (replayed shots can hurt the local hero)",
              o_Imp1 && o_Imp2 && o_Imp3 ? "off" : "MISMATCH, they stay");
    o_GunHit = (GunHitFn)InstallNearHook(kGunHit, kGunHitIs, sizeof kGunHitIs, (void*)&H_GunHit);
    FileLog("[GL-SHOT] weapon replay: %s, hit marks of the other game's guns: %s", g_Status, o_GunHit ? "off" : "MISMATCH, they stay");
    return o_Aim || o_HeroHit;
}
const char* WeaponReplayStatus() { return g_Status; }
void WeaponReplaySetActive(bool a) { g_Active = a; }
bool WeaponReplayInProgress() { return g_InReplay; }
uint64_t WeaponReplayPeerShotMs() { return g_PeerShotMs; }

void WeaponReplayOnLocalFire(ZHM5ItemWeapon* w, bool may, const ShotSendFn& send) {
    if (!g_Active || g_InReplay || !w) return;
    if (!IsLocalHeroWeapon(w)) { QueueNpcShot(w, may); return; }
    GhostShotPayload p{};
    if (!RepoOf(w, p.Repo) || !Muzzle(w, p.Muzzle, p.Dir)) return;
    p.HaveAim = AimFrame(w, p.Aim) ? 1 : 0; p.HaveTarget = ReadAimTarget(w, p.Target) ? 1 : 0;
    p.MayStartSound = may ? 1 : 0;
    p.Seq = ++g_Seq;
    g_LastLocalFireUs = NowUs(); NpcSyncLocalCrime(); NoteFired(p.Muzzle, true); if (p.HaveAim) NoteFired(p.Aim + 9, true);
    send(PacketType::GhostShot, &p, sizeof(p), true);
    if (++g_Tx <= 20 || g_Tx % 100 == 0)
        { bool ho, hi; uint8_t fl; float ov[4]; if (OwnerAimInfo(w, &ho, &hi, &fl, ov)) FileLog("[GL-SHOT] tx #%u owner: %s, actor iface %s, flag +0x1411=%u, owner target +0x1420=(%.2f,%.2f,%.2f,%.2f), weapon +0x920 target above", g_Tx + 1, ho ? "set" : "NULL", hi ? "yes" : "no", (unsigned)fl, ov[0], ov[1], ov[2], ov[3]); }
        FileLog("[GL-SHOT] tx #%u repo=%02x%02x%02x%02x muzzle=(%.1f,%.1f,%.1f) aim=%u target=%u (%.2f,%.2f,%.2f)", g_Tx, p.Repo[0], p.Repo[1], p.Repo[2], p.Repo[3], p.Muzzle[0], p.Muzzle[1], p.Muzzle[2], p.HaveAim, p.HaveTarget, p.Target[0], p.Target[1], p.Target[2]);
}

void WeaponReplayWatchHits(int n) { g_HitWatch = n; }
void WeaponReplayTick(const ShotSendFn& send) {
    const uint32_t over = g_HeroOver.exchange(0);
    if (!g_Active) { StopAllSounds("the other game is gone"); return; }
    if (over) { GhostShotPayload p{}; p.Over = 1; p.Seq = over; send(PacketType::GhostShot, &p, sizeof p, true); }
    for (void* w : g_Firing.Late(NowUs())) EndBurst((ZHM5ItemWeapon*)w, "no more shots");
}
void WeaponReplayOnEndFire(const ZEntityRef& weapon) {
    if (!g_Active || g_InReplay) return;
    ZHM5ItemWeapon* w = nullptr; __try { w = weapon ? weapon.QueryInterface<ZHM5ItemWeapon>() : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { w = nullptr; }
    if (!w) return;
    if (IsLocalHeroWeapon(w)) { g_HeroOver = g_Seq; return; }
    NpcShotPayload p{}; p.Actor = OwnerKey(w); p.Over = 1; if (p.Actor) NpcSyncQueueShot(p);
}
bool WeaponReplayBlockNpcHit(const void* hitInfo) {
    if (!ReplayedHit(hitInfo)) return false;
    if (++g_NpcBlocked <= 20 || g_NpcBlocked % 100 == 0) FileLog("[GL-SHOT] NPC hit from a replayed shot blocked (n=%u, shooter's copy decides hits)", g_NpcBlocked);
    return true;
}

void WeaponReplayOnPacket(const uint8_t* b, size_t n) {
    if (n < sizeof(GhostShotPayload) || !g_Active) return;
    GhostShotPayload p; std::memcpy(&p, b, sizeof(p));
    if (p.Over) { if (g_Firing.Over(g_PartnerGun, 0, p.Seq)) EndBurst(g_PartnerGun, "the other player let go"); return; }
    ++g_Rx;
    const bool log = g_Rx <= 30 || g_Rx % 100 == 0;
    float dist = -1.f; int nc = 0;
    ZHM5ItemWeapon* w = FindGhostWeapon(p.Repo, p.Muzzle, &dist, &nc);
    if (!w || dist > kMaxMuzzleOffset) {
        ++g_NoWeapon;
        if (log) FileLog("[GL-SHOT] rx #%u repo=%02x%02x%02x%02x: no ghost weapon (candidates %d, nearest %.1f m) -> not replayed", g_Rx, p.Repo[0], p.Repo[1], p.Repo[2], p.Repo[3], nc, dist);
        return;
    }
    g_InReplay = true; NoteTheirGun(w); g_BlockUntilUs = NowUs() + kReplayBlockUs; NoteFired(p.Muzzle, false); if (p.HaveAim) NoteFired(p.Aim + 9, false);
    { float gm[3]; if (Muzzle(w, gm, nullptr)) NoteFired(gm, false); }
    const bool aim = p.HaveAim && o_Aim;
    if (aim) { std::memcpy(g_Aim, p.Aim, sizeof(g_Aim)); g_AimWeapon = w; }
    float oldT[3] = {}; uint8_t rawOld[12] = {}; bool rawOk = false; __try { std::memcpy(rawOld, (uint8_t*)w + kAimTargetOff, 12); rawOk = true; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    const bool hadOld = ReadAimTarget(w, oldT); bool wroteT = false;
    if (p.HaveTarget) wroteT = WriteAimTarget(w, p.Target);
    if (log) FileLog("[GL-SHOT] rx #%u aim target: ghost weapon had %s(%.2f,%.2f,%.2f), shooter sent %s(%.2f,%.2f,%.2f)%s", g_Rx, hadOld ? "" : "none ", oldT[0], oldT[1], oldT[2], p.HaveTarget ? "" : "none ", p.Target[0], p.Target[1], p.Target[2], wroteT ? " -> written" : "");
    if (log) { bool ho, hi; uint8_t fl; float ov[4]; if (OwnerAimInfo(w, &ho, &hi, &fl, ov)) FileLog("[GL-SHOT] rx #%u ghost weapon owner: %s, actor iface %s, flag +0x1411=%u, owner target +0x1420=(%.2f,%.2f,%.2f,%.2f)", g_Rx, ho ? "set" : "NULL", hi ? "yes" : "no", (unsigned)fl, ov[0], ov[1], ov[2], ov[3]); }
    const int r = CallFire(w, p.MayStartSound || !g_Firing.Sounds(w)); g_PartnerGun = w; if (!g_Firing.Fired(w, 0, p.Seq, NowUs())) EndBurst(w, "late shot");
    if (wroteT && rawOk) { __try { std::memcpy((uint8_t*)w + kAimTargetOff, rawOld, 12); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
    g_AimWeapon = nullptr; g_InReplay = false;
    if (r) ++g_Replayed; else ++g_Faults;
    if (log) FileLog("[GL-SHOT] rx #%u replayed on ghost weapon %p (muzzle off %.2f m, candidates %d, exact aim %d): %s", g_Rx, (void*)w, dist, nc, (int)aim,
                     r == 0 ? "SEH (skipped)" : r == 1 ? "fired" : "fire returned false");
}

struct NpcGun { ZHM5ItemWeapon* w; uint64_t us; };
static std::unordered_map<uint64_t, NpcGun> g_NpcGun;
static bool GunIs(ZHM5ItemWeapon* w, uint64_t actor, const uint8_t repo[16]) { uint8_t r[16]; return RepoOf(w, r) && !std::memcmp(r, repo, 16) && OwnerKey(w) == actor; }
static ZHM5ItemWeapon* ListedWeapon(size_t i, size_t* n) {
    __try { auto* l = WorldItems(); *n = l ? l->size() : 0; if (i >= *n) return nullptr; ZEntityRef r = (*l)[i].m_entityRef; return r ? r.QueryInterface<ZHM5ItemWeapon>() : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
static ZHM5ItemWeapon* FindNpcGun(uint64_t actor, const uint8_t repo[16]) {
    const uint64_t now = NowUs(); auto g = g_NpcGun.find(actor);
    if (g != g_NpcGun.end() && now - g->second.us < 2000000) { if (!g->second.w) return nullptr; if (GunIs(g->second.w, actor, repo)) return g->second.w; }
    ZHM5ItemWeapon* found = nullptr; size_t n = 1;
    for (size_t i = 0; i < n && i < 4000 && !found; ++i) if (ZHM5ItemWeapon* w = ListedWeapon(i, &n)) if (GunIs(w, actor, repo)) found = w;
    g_NpcGun[actor] = { found, now }; return found;
}
int WeaponReplayNpcShot(const NpcShotPayload& p) {
    if (!g_Active) return 0;
    if (p.Over) { const auto g = g_NpcGun.find(p.Actor); ZHM5ItemWeapon* w = g == g_NpcGun.end() ? nullptr : g->second.w; if (g_Firing.Over(w, p.Actor, p.Seq)) EndBurst(w, "the guard let go"); return 0; }
    ZHM5ItemWeapon* w = FindNpcGun(p.Actor, p.Repo); static uint32_t n = 0, none = 0;
    if (!w) { if (none++ < 20) FileLog("[GL-GRD] shot of NPC %016llx: it holds no such gun here", (unsigned long long)p.Actor); return 0; }
    float gm[3] = {}; const bool hm = Muzzle(w, gm, nullptr);
    NoteTheirGun(w); NoteFired(p.Muzzle, false); if (hm) NoteFired(gm, false); if (p.HaveAim) NoteFired(p.Aim + 9, false);
    uint8_t* ot = nullptr; uint8_t oldW[12] = {}, oldO[12] = {}; int r = 0;
    __try {
        void* owner = *(void**)((uint8_t*)w + 0x358); using IfaceFn = void*(*)(void*, const void*);
        uint8_t* c = owner ? (uint8_t*)((IfaceFn)(Base() + 0xf19a30_rva))(owner, Base() + 0x4634020_rva) : nullptr;
        std::memcpy(oldW, (uint8_t*)w + kAimTargetOff, 12);
        if (p.HaveTarget) { std::memcpy((uint8_t*)w + kAimTargetOff, p.Target, 12); if (c && !c[0x1411]) { ot = c + 0x1420; std::memcpy(oldO, ot, 12); std::memcpy(ot, p.Target, 12); } }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    g_InReplay = true; if (p.HaveAim && o_Aim) { std::memcpy(g_Aim, p.Aim, sizeof g_Aim); g_AimWeapon = w; }
    r = CallFire(w, p.MayStartSound || !g_Firing.Sounds(w)); const bool late = !g_Firing.Fired(w, p.Actor, p.Seq, NowUs());
    g_AimWeapon = nullptr; g_InReplay = false; if (late) EndBurst(w, "late shot");
    __try { std::memcpy((uint8_t*)w + kAimTargetOff, oldW, 12); if (ot) std::memcpy(ot, oldO, 12); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (++n <= 40 || n % 100 == 0) FileLog("[GL-GRD] shot #%u of NPC %016llx -> %s, muzzle %.2f m from the real one, target (%.1f %.1f %.1f)%s", n, (unsigned long long)p.Actor, r == 1 ? "fired" : r == 2 ? "fire returned false" : "FAULT",
        hm ? std::sqrt((gm[0] - p.Muzzle[0]) * (gm[0] - p.Muzzle[0]) + (gm[1] - p.Muzzle[1]) * (gm[1] - p.Muzzle[1]) + (gm[2] - p.Muzzle[2]) * (gm[2] - p.Muzzle[2])) : -1.f, p.Target[0], p.Target[1], p.Target[2], ot ? " (owner's)" : "");
    return r == 1 ? 1 : r == 2 ? 0 : -1;
}
bool HeroAiStateEnd(int id) {
    __try {
        uint8_t* p = *(uint8_t**)(Base() + 0x30eb070_rva); uint8_t* k = p ? *(uint8_t**)p : nullptr; uint8_t* table = *(uint8_t**)(Base() + 0x3068eb8_rva); if (!k || !table) return false;
        const uint32_t n = *(uint32_t*)(k + 0x19c); if (n > 64) return false;
        const int64_t now = *(int64_t*)(Base() + 0x3c28d08_rva);
        for (uint32_t i = 0; i < n; ++i) if (*(int*)(k + 0x9c + i * 4) == id) {
            uint32_t* e = (uint32_t*)(table + (size_t)*(uint16_t*)(k + 0x18 + i * 2) * 8); if (e[1] != 0xffffffffu && ((int64_t)e[1] << 12) <= now) return false;
            e[1] = (uint32_t)((now - 0x147a) >> 12); return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
bool HeroAiStateActive(int id) {
    __try {
        const uint8_t* p = *(const uint8_t* const*)(Base() + 0x30eb070_rva); const uint8_t* k = p ? *(const uint8_t* const*)p : nullptr;
        const uint8_t* table = *(const uint8_t* const*)(Base() + 0x3068eb8_rva); if (!k || !table) return false;
        const uint32_t n = *(const uint32_t*)(k + 0x19c); if (n > 64) return false;
        const int64_t now = *(const int64_t*)(Base() + 0x3c28d08_rva);
        for (uint32_t i = 0; i < n; ++i) if (*(const int*)(k + 0x9c + i * 4) == id) {
            const uint32_t* e = (const uint32_t*)(table + (size_t)*(const uint16_t*)(k + 0x18 + i * 2) * 8);
            return e[1] == 0xffffffffu || ((int64_t)e[1] << 12) > now;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
void WeaponReplayOnClearScene() {
    StopAllSounds("the level ends"); g_NpcGun.clear(); g_HitWatch = 0;
    g_AimWeapon = nullptr; g_InReplay = false; g_BlockUntilUs = 0;
    if (g_Tx || g_Rx) FileLog("[GL-SHOT] scene stats: tx %u rx %u replayed %u no-weapon %u hero-blocked %u npc-blocked %u faults %u aim-overrides-applied %u", g_Tx, g_Rx, g_Replayed, g_NoWeapon, g_HeroBlocked, g_NpcBlocked, g_Faults, g_AimHits);
}
bool NpcCallSetOrder(void* member, void* order, uint32_t flag) {
    if (!o_SetOrder) return false;
    __try { o_SetOrder(member, order, flag, 0); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool NpcCallLocomotion(void* anim, const float pos[3], uint32_t speed, uint32_t mode, const float face[4]) {
    if (!o_MoveSubmit || !anim || !pos) return false;
    uint8_t* B = Base();
    alignas(16) uint8_t out[0x20];
    alignas(16) uint8_t req[0x150];
    std::memset(out, 0, sizeof out);
    std::memset(req, 0, sizeof req);
    float radius = 2.f;
    __try { const float r = *(const float*)(B + 0x1fc2928_rva); if (r > 0.05f && r < 50.f) radius = r; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    using SnapFn = bool(*)(const float*, void*, float);
    using BuildFn = void*(*)(void*, void*, uint32_t);
    using ReleaseFn = void(*)(void*, void*);
    using DtorFn = void(*)(void*);
    bool built = false, ok = false;
    t_LocoReplay = true;
    __try {
        alignas(16) const float point[4] = {pos[0], pos[1], pos[2], 1.f};
        const bool snapped = ((SnapFn)(B + 0x102cf00_rva))(point, out, radius);
        const float sx = *(const float*)out, sy = *(const float*)(out + 4), sz = *(const float*)(out + 8);
        const float dx = sx - pos[0], dy = sy - pos[1], dz = sz - pos[2];
        const bool onNav = snapped && std::isfinite(sx) && std::isfinite(sy) && std::isfinite(sz)
            && std::fabs(sx) < 1.0e5f && std::fabs(sy) < 1.0e5f && std::fabs(sz) < 1.0e5f
            && (dx * dx + dy * dy + dz * dz) < 64.f;
        if (onNav) {
            uint32_t sp = speed; float sf = 0.f; std::memcpy(&sf, &speed, 4);
            const bool speedCode = speed >= 1 && speed <= 16;
            const bool asFloat = std::isfinite(sf) && sf > 0.05f && sf < 30.f;
            if (!speedCode && !asFloat) sp = 1;
            ((BuildFn)(B + 0x3c0560_rva))(req, out, sp);
            built = true;
            if (mode >= 1 && mode <= 8) *(uint32_t*)(req + 0xbc) = mode;
            if (face && std::isfinite(face[0]) && std::isfinite(face[1]) && std::isfinite(face[2]) && (std::fabs(face[0]) + std::fabs(face[1]) + std::fabs(face[2])) > 0.01f) std::memcpy(req + 0x110, face, 16);
            o_MoveSubmit(anim, req);
            ok = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    __try {
        ((ReleaseFn)(B + 0x19c170_rva))(out, out + 0x20);
        if (built) ((DtorFn)(B + 0x178d90_rva))(req);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    t_LocoReplay = false;
    return ok;
}
bool NpcHookInstalled(uint32_t rva) { return (rva == kBump && o_Bump) || (rva == kEmitEv && o_EmitEv) || (rva == kVictimAct && o_VictimAct) || (rva == kCCReg && o_CCReg); }
namespace {
struct ZStrLit { uint32_t len; uint32_t pad; const char* p; };
const char* PermStr(const char* s) { static std::mutex mx; static std::unordered_map<std::string, const char*> m; std::lock_guard<std::mutex> l(mx); auto it = m.find(s); if (it != m.end()) return it->second; const char* d = _strdup(s); m[s] = d; return d; }
}
bool NpcCallDumpBodyPrep(void* actor, void* container, uint64_t containerRef) {
    if (!actor) return false;
    uint8_t* B = Base();
    static const uint8_t kNode[] = { 0x40, 0x53, 0x48, 0x83, 0xEC, 0x40 };
    static const uint8_t kMode[] = { 0x48, 0x89, 0x5C, 0x24, 0x08 };
    if (std::memcmp(B + 0x3d9660_rva, kNode, sizeof kNode) != 0) return false;
    if (std::memcmp(B + 0x3bb7c0_rva, kMode, sizeof kMode) != 0) return false;
    bool ok = false;
    __try {
        uint8_t* anim = *(uint8_t**)((uint8_t*)actor + 0x10b8);
        uint8_t* node = anim ? *(uint8_t**)(anim + 0x50) : nullptr;
        if (anim && node) {
            *(int*)(node + 0x188) = 3;
            ((void(*)(void*))(B + 0x3d9660_rva))(node);
            ((uint32_t(*)(void*, int))(B + 0x3bb7c0_rva))(anim, 1);
            uint8_t* death = *(uint8_t**)((uint8_t*)actor + 0x4f8);
            if (death && container && containerRef) {
                *(int*)death = 3;
                *(uint64_t*)(death + 8) = containerRef;
                *(uint64_t*)(death + 0x10) = (uint64_t)container;
                *(int*)(death + 0x18) = *(int*)((uint8_t*)container + 0x110) != 0 ? 1 : 0;
            }
            ok = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    return ok;
}
void* NpcCallSeqStart(void* victim, const char* a, const char* b, uint8_t p6, float p7, uint8_t p8) {
    if (!o_SeqStart || !victim || !a[0] || !b[0]) return nullptr;
    ZStrLit za{ 0x80000000u | (uint32_t)strlen(a), 0, PermStr(a) }, zb{ 0x80000000u | (uint32_t)strlen(b), 0, PermStr(b) };
    void* h = nullptr;
    __try { o_SeqStart(victim, &h, &za, &zb, 0, p6, p7, p8); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    return h;
}
bool NpcCallSeqEnd(void* victim) {
    if (!o_SeqEnd || !victim) return false;
    __try { o_SeqEnd(victim, 1); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool NpcCallSeqPost(void* actor) {
    if (!actor) return false;
    using NetMsgFn = uint64_t(*)(void*, int, float); using EvFn = void(*)(void*, void*, uint32_t); using StateFn = void(*)(void*, int, int, char); using ZsFn = void(*)(void*, void*); using ActFn = void(*)(void*);
    uint8_t* B = (uint8_t*)GetModuleHandleA(nullptr); uint8_t* a = (uint8_t*)actor; int step = 0; uint8_t* ctrl = nullptr;
    __try {
        ctrl = *(uint8_t**)(a + 0x10b8); if (ctrl) ctrl[0x130] &= 0xfe; step = 1;
        void* obj = a + 0x2e8; uint8_t* r = (uint8_t*)(*(void*(**)(void*))(*(uint8_t**)obj + 0xa0))(obj);
        if (r) { uint8_t* n1 = *(uint8_t**)(r + 0x10); uint8_t* net = n1 ? *(uint8_t**)(n1 + 0x10) : nullptr; if (net) ((NetMsgFn)(B + 0x3b01a0_rva))(net, 0xcf, *(float*)(B + 0x1fc2f20_rva)); } step = 2;
        const uint32_t old = *(uint32_t*)(a + 0x1188);
        if (old - 2u > 2u) {
            for (uint32_t off : { 0x3c1ec88_rva, 0x3c1ec84_rva, 0x3c1ec8c_rva }) ((EvFn)(B + 0xc62270_rva))(B + 0x31677e0_rva, a + 0x10a8, *(uint32_t*)(B + off));
            *(uint32_t*)(a + 0x1188) = 2; ((StateFn)(B + 0x14e570_rva))(a, 2, (int)old, 0);
        } step = 3;
        ZStrLit z{ 0x80000000u, 0, "" }; ((ZsFn)(B + 0xd5ac0_rva))(*(void**)(a + 0x11b8), &z); ((ActFn)(B + 0x155560_rva))(a); step = 4;
        if (ctrl) ((void(*)(void*, float, float))(B + 0x3bcd60_rva))(ctrl, 1.0f, 0.0f); step = 5;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-NPC] victim animation post-start steps faulted at step %d", step); return false; }
}
bool NpcCallSeqFinish(void* actor) {
    if (!actor) return false;
    __try {
        uint8_t* o = (uint8_t*)actor + 0x2e8; uint8_t** vt = *(uint8_t***)o; ((void(*)(void*))vt[0xb8 / 8])(o);
        uint8_t* r = ((uint8_t*(*)(void*))vt[0xa0 / 8])(o); uint8_t* n = r ? *(uint8_t**)(r + 0x10) : nullptr; void* k = n ? *(void**)(n + 0x10) : nullptr;
        if (k) ((uint64_t(*)(void*, int, float))(Base() + 0x3b01a0_rva))(k, 0xcf, *(float*)(Base() + 0x1fc2a48_rva)); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-NPC] strangle finish steps faulted"); return false; }
}
bool NpcCallSeqEvent(void* seq, const char* name) {
    if (!seq || !name || !name[0]) return false;
    bool ok = false;
    __try {
        uint8_t* node = *(uint8_t**)((uint8_t*)seq + 0x28);
        uint8_t* inner = node ? *(uint8_t**)(node + 0x10) : nullptr;
        void* table = inner ? *(void**)(inner + 0x80) : nullptr;
        if (!node || !table) return false;
        const int id = ((int(*)(void*, const char*))(Base() + 0x1622e40_rva))(table, name);
        if (id < 0) return false;
        ((void(*)(void*, int, int))(Base() + 0xfa9910_rva))(node, id, 1);
        ok = true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    return ok;
}
bool NpcCallStruggleBlend(void* actor, float blend) {
    if (!actor) return false;
    if (blend < 0.f) blend = 0.f; if (blend > 1.f) blend = 1.f;
    bool ok = false;
    __try {
        uint8_t* a = (uint8_t*)actor;
        uint8_t* comp = *(uint8_t**)(a + 0x508);
        uint8_t* ctl = comp ? *(uint8_t**)(comp + 0xd8) : nullptr;
        if (ctl) { *(float*)(ctl + 0x180) = blend; ok = true; }
        else {
            uint8_t* link = *(uint8_t**)(a + 0xd0);
            if (link) { (*(void(**)(void*, float))(*(uint8_t**)link + 0x460))(link, blend); ok = true; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    return ok;
}
void NpcSeqRelease(void* seq) {
    if (!seq) return;
    __try { uint8_t* o = (uint8_t*)seq + 8; (*(void(**)(void*))(*(uint8_t**)o + 0x10))(o); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static uint32_t FightStates(uint8_t* k, bool expire, uint32_t mask) {
    static const int ids[3] = { 0xB3, 0xD3, 0xD5 }; uint32_t out = 0;
    __try {
        uint8_t* table = *(uint8_t**)(Base() + 0x3068eb8_rva);
        if (!k || !table) return 0;
        const uint32_t n = *(uint32_t*)(k + 0x19c); if (n > 64) return 0;
        const int64_t now = *(int64_t*)(Base() + 0x3c28d08_rva);
        for (uint32_t i = 0; i < n; ++i) for (int j = 0; j < 3; ++j) {
            if (*(int*)(k + 0x9c + i * 4) != ids[j]) continue;
            uint32_t* e = (uint32_t*)(table + (size_t)*(uint16_t*)(k + 0x18 + i * 2) * 8);
            if (e[1] != 0xffffffffu && ((int64_t)e[1] << 12) <= now) continue;
            if (!expire) out |= 1u << j; else if (mask & (1u << j)) { e[1] = (uint32_t)((now - 0x147a) >> 12); out |= 1u << j; }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return out;
}
static uint32_t HeroFightStates(bool expire, uint32_t mask) {
    uint8_t* k = nullptr; __try { uint8_t** holder = *(uint8_t***)(Base() + 0x30eb070_rva); k = holder ? *holder : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return FightStates(k, expire, mask);
}
bool NpcCallHeroFighting() { return HeroFightStates(false, 0) != 0; }
int NpcCallExpireFight(void* actor) {
    uint8_t* k = nullptr;
    __try { uint8_t* i = (uint8_t*)actor + 0x2e8; uint8_t* r = (*(uint8_t*(**)(void*))(*(uint8_t**)i + 0xa0))(i); uint8_t* n = r ? *(uint8_t**)(r + 0x10) : nullptr; k = n ? *(uint8_t**)(n + 0x10) : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return (int)FightStates(k, true, 7);
}
static uint8_t* FightWith(const void* victim) {
    __try {
        uint8_t* hero = (uint8_t*)LocalHeroObj(); uint8_t* mv = hero ? *(uint8_t**)(hero + 0xAA0) : nullptr;
        if (mv && *(uint8_t**)mv == Base() + kVtCloseCombat) if (uint8_t* t = *(uint8_t**)(mv + 0x58)) for (int i = 0; i < 4; ++i) if (*(void**)(t + 0x38 + i * 0x60) == victim) return mv;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return nullptr;
}
bool NpcCallFighting(const void* victim) { return victim && FightWith(victim); }
bool NpcCallEndFight(const void* victim) {
    static const bool ok = !std::memcmp(Base() + kFightOver, kFightOverPrologue, sizeof kFightOverPrologue); uint8_t* mv = ok && victim ? FightWith(victim) : nullptr; if (!mv) return false;
    bool done = false; g_InActReplay = true;
    __try { ((void(*)(void*))(Base() + kFightOver))(mv); done = true; } __except (EXCEPTION_EXECUTE_HANDLER) { done = false; }
    g_InActReplay = false; return done;
}
bool NpcCallVictimAct(void* victim, const NpcActPayload& p) {
    if (!o_VictimAct || !victim) return false;
    g_InActReplay = true; bool ok = false;
    if (p.P2 == kCCStartMarker) {
        if (!o_CCReg) { g_InActReplay = false; return false; }
        g_InCCReplay = true; const uint32_t mine = HeroFightStates(false, 0);
        __try { uint64_t pr[2] = { 0, (uint64_t)victim }; o_CCReg(Base() + kCCPoolRva, pr, (char)p.P3, (char)p.P6, 0, (char)p.P7); ok = true; } __except (EXCEPTION_EXECUTE_HANDLER) {}
        const uint32_t cleared = HeroFightStates(true, ~mine & 7); const int vic = NpcCallExpireFight(victim);
        static uint32_t s_Cc = 0; if (s_Cc++ < 20) FileLog("[GL-NPC] replayed fight start: local hero had fight states %X, removed %X the replay added; victim: removed %X", mine, cleared, vic);
        g_InCCReplay = false; g_InActReplay = false; return ok;
    }
    if (p.P2 == kCCFlinchA || p.P2 == kCCFlinchB) {
        ok = false; FlinchJustApplied(victim);
        __try {
            uint8_t* sub = (uint8_t*)victim + 0x2e8;
            void* anim = (*(void*(**)(void*))(*(uint8_t**)sub + 0xa0))(sub);
            void* buf = anim ? *(void**)((uint8_t*)anim + 0x48) : nullptr;
            uint32_t n = 0; if (buf) n = *(uint32_t*)((uint8_t*)buf + 0x40);
            if (buf && n <= 16) {
                const uint32_t id = p.P2 == kCCFlinchA ? 0xA9u : 0xAAu;
                uint8_t* table = Base() + 0x30e9660_rva; bool refreshed = false;
                for (uint32_t i = 0; i < n; ++i) {
                    const uint16_t idx = *(uint16_t*)((uint8_t*)buf + 0x20 + i * 2);
                    if (idx > 0x4000) continue;
                    uint8_t* e = table + (size_t)idx * 0xc;
                    if ((*(uint32_t*)e & 0x7fffffffu) == id) { *(uint32_t*)(e + 8) = 0xffffffffu; *(uint32_t*)e = id; refreshed = true; break; }
                }
                if (!refreshed) ((void(*)(void*, uint64_t, float))(Base() + 0x17dac0_rva))(buf, id, *(float*)(Base() + 0x1fc2f20_rva));
                ok = true;
            }
        } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
        g_InActReplay = false; return ok;
    }
    __try { uint64_t att[2] = { 0, 0 }; uint64_t ref = 0; o_VictimAct(victim, p.P2, p.P3, att, &ref, p.P6, p.P7, p.P8, p.P9); ok = true; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    g_InActReplay = false; return ok;
}
}
