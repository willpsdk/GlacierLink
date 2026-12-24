#include "ItemSync.h"
#include "ContractEvents.h"
#include "GameAddress.h"
#include "ImpactAudio.h"
#include "EntityKey.h"
#include "FuseLogic.h"
#include "ItemKeyLogic.h"
#include "WeaponReplay.h"
#include "NpcSync.h"
#include "SceneShare.h"
#include "FileLog.h"
#include <Windows.h>
#include <IModSDK.h>
#include <Globals.h>
#include <Functions.h>
#include <Glacier/ZItem.h>
#include <Glacier/ZBitArray.h>
#include <Glacier/ZWorldInventory.h>
#include <Glacier/ZSpatialEntity.h>
#include <Glacier/ZDelegate.h>
#include <Glacier/ZEntityManager.h>
#include <Glacier/ZHitman5.h>
#include <Glacier/ZAction.h>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <unordered_map>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace GL {
namespace {
constexpr uint8_t kDestroyItemSig[] = { 0x48, 0x8b, 0xc4, 0x41, 0x54, 0x48, 0x83, 0xec, 0x60, 0x48, 0x89, 0x58, 0x18, 0x4c, 0x8b, 0xe2, 0x4c, 0x89, 0x68, 0xd8, 0x4c, 0x8b, 0xe9, 0x48, 0x8b, 0x4a };
constexpr uint8_t kItemsLeaSig[] = { 0x49, 0x8d, 0x55, 0x70, 0x4c, 0x8b, 0x42, 0x10, 0x4c, 0x8b, 0x6c, 0x24, 0x40, 0x4d, 0x8b, 0xd0 };
constexpr size_t kDestroyItemSigWild = sizeof(kDestroyItemSig), kItemsLeaSigWild = 3, kItemsLeaWindow = 0x600;
int g_ItemsOff = -1;
char g_OffNote[128] = "not resolved";

bool Match(const uint8_t* p, const uint8_t* sig, size_t n, size_t wild) {
    for (size_t i = 0; i < n; ++i) if (i != wild && p[i] != sig[i]) return false;
    return true;
}
void ResolveItemsOffset() {
    auto* base = (uint8_t*)GetModuleHandleA(nullptr);
    auto* nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto* sec = IMAGE_FIRST_SECTION(nt);
    const uint8_t* fn = nullptr; int hits = 0;
    for (unsigned s = 0; s < nt->FileHeader.NumberOfSections; ++s, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_EXECUTE)) continue;
        const uint8_t* p = base + sec->VirtualAddress; const size_t n = sec->Misc.VirtualSize;
        for (size_t i = 0; i + sizeof(kDestroyItemSig) <= n; ++i)
            if (p[i] == 0x48 && Match(p + i, kDestroyItemSig, sizeof(kDestroyItemSig), kDestroyItemSigWild)) { fn = p + i; ++hits; }
    }
    if (hits != 1 && Functions::ZWorldInventory_DestroyItem) { if (auto sdkFn = *(const uint8_t* const*)Functions::ZWorldInventory_DestroyItem) { fn = sdkFn; hits = 1; } }
    if (hits != 1) { snprintf(g_OffNote, sizeof(g_OffNote), "DestroyItem signature hits=%d (need 1)", hits); return; }
    for (size_t i = 0; i < kItemsLeaWindow; ++i)
        if (Match(fn + i, kItemsLeaSig, sizeof(kItemsLeaSig), kItemsLeaSigWild)) {
            g_ItemsOff = fn[i + 3];
            snprintf(g_OffNote, sizeof(g_OffNote), "m_aItems at +0x%X (DestroyItem exe+0x%llX, lea at +0x%zX)", g_ItemsOff, (unsigned long long)(fn - base), i);
            return;
        }
    snprintf(g_OffNote, sizeof(g_OffNote), "items lea not found in DestroyItem exe+0x%llX", (unsigned long long)(fn - base));
}
}

TArray<TEntityRef<IItemBase>>* WorldItems() {
    static bool s_Resolved = false;
    if (!s_Resolved) { s_Resolved = true; ResolveItemsOffset(); FileLog("[GL-ITEM] world inventory: %s", g_OffNote); }
    if (g_ItemsOff < 0 || !Globals::WorldInventory) return nullptr;
    return (TArray<TEntityRef<IItemBase>>*)((uint8_t*)Globals::WorldInventory + g_ItemsOff);
}

namespace {
constexpr uint64_t kScanUs = 100000, kStreamUs = 16000, kRestUs = 600000, kMaxTrackUs = 8000000;
constexpr float kSmoothTauS = 0.045f, kSnapM = 3.0f;
constexpr uint64_t kDropMatchUs = 1500000, kHidePinUs = 500000;
constexpr float kNearM = 4.0f, kHideDepthM = 500.0f, kWatchM = 40.0f;
constexpr size_t kMaxItems = 6000;
constexpr uint64_t kAnnGraceUs = 800000; constexpr float kMoveEpsM = 0.03f;

struct Pose { float p[3]; float r[9]; };
struct Pose3 { float p[3]; };
struct Entry { ZEntityRef ref, owner; void* it; bool mine; bool attached; bool waiting; uint8_t repo[16]; float pos[3]; bool Loose() const { return !mine && !attached && !waiting; } };
struct Owned { ZEntityRef ref; uint8_t repo[16]; };
struct Near { ZEntityRef ref; uint64_t key; float pos[3]; uint8_t repo[16]; };
struct Track { ZEntityRef ref; void* it; uint64_t key; uint8_t repo[16]; Pose last; uint64_t startUs, stillUs, txUs; uint32_t sent; Pose drop; bool haveDrop; bool ann; };
struct DropWait { uint8_t repo[16]; uint64_t atUs; };
struct Local { ZEntityRef ref; void* it; };
struct Gone { uint8_t repo[16]; float pos[3]; uint64_t key, us; };
std::vector<Gone> g_Gone; constexpr uint64_t kGoneUs = 30000000; constexpr float kGoneM = 6.0f, kKinM = 6.0f;
struct Hidden { ZEntityRef ref; void* it; Pose pose; uint8_t repo[16]; uint64_t atUs; };
struct Pending { uint64_t key; Pose pose; bool haveRepo; uint8_t repo[16]; bool hide; uint64_t sinceUs; };

struct Ann { ZEntityRef ref; uint8_t repo[16]; uint64_t firstUs; };
struct Spawned { uint64_t key; uint64_t us; uint8_t repo[16]; ZEntityRef ref; };
std::unordered_map<void*, Ann> g_Ann;
std::unordered_map<void*, Spawned> g_SpawnedAt;
std::unordered_set<void*> g_Dyn;
std::unordered_map<void*, Pose3> g_PosPrev;
std::unordered_map<void*, uint64_t> g_Suppress;
std::unordered_map<void*, Owned> g_Owned;
std::unordered_set<void*> g_World, g_Live;
std::unordered_map<void*, Near> g_Near;
std::unordered_map<void*, ZEntityRef> g_Holder;
std::unordered_set<void*> g_Quiet;
std::vector<Track> g_Tracks;
std::vector<DropWait> g_Drops;
std::unordered_map<void*, uint64_t> g_KeyOverride;
std::unordered_map<uint64_t, Local> g_ByKey;
std::unordered_map<uint64_t, Hidden> g_Hidden;
struct Smooth { ZEntityRef ref; void* it; Pose cur, target; uint64_t lastUs; bool fin; };
std::unordered_map<uint64_t, Smooth> g_Smooth;
std::unordered_map<uint64_t, uint32_t> g_RxSeq;
std::unordered_map<uint32_t, Pending> g_Pending;
struct Await { Pose pose; uint8_t repo[16]; uint64_t sinceUs; bool fin; };
std::unordered_map<uint64_t, Await> g_Await;
constexpr uint64_t kAwaitUs = 700000, kFreshHideUs = 2000000, kUsedUpUs = 500000;
std::unordered_map<void*, uint64_t> g_Told;
std::unordered_set<void*> g_Spent;
uint32_t g_TxSeq = 0;
struct Stuck { uint64_t key; bool peer; };
std::unordered_map<void*, Stuck> g_Stuck;
struct StickTx { ZEntityRef ref; void* it; uint64_t key; ItemStickPayload p; Pose pose; uint8_t repo[16]; };
std::vector<StickTx> g_StickTx;
struct StickRx { ItemStickPayload p; uint64_t sinceUs; };
std::unordered_map<uint64_t, StickRx> g_StickRx;
struct ClaimIn { ZEntityRef sub; bool started; };
std::mutex g_ClaimMx; std::vector<ClaimIn> g_ClaimIn; std::vector<ZEntityRef> g_OthersIn;
struct MyClaim { uint64_t key; uint64_t atUs; };
std::unordered_map<void*, MyClaim> g_MyClaims;
struct PeerClaim { ZEntityRef ref; void* it; uint64_t untilUs; };
std::unordered_map<uint64_t, PeerClaim> g_PeerClaims;
const unsigned kPickupVt = 0x1e64e18_rva, kPickupTake = 0x85b630_rva;
using PickupTakeFn = void (*)(uint8_t*); PickupTakeFn g_PickupTake = nullptr;
std::mutex g_DenyMx; std::unordered_set<void*> g_Deny;
std::unordered_map<void*, uint64_t> g_Lost;
bool g_Host = false; uint32_t g_Denied = 0;
void* PickupItemSeh(uint8_t* st) {
    __try { if (st[0xa0]) return nullptr; const ZEntityRef r(*(ZEntityType***)(st + 0xe0)); return r ? (void*)r.QueryInterface<ZHM5Item>() : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void EmptyPickupSeh(uint8_t* st) { __try { std::memset(st + 0xe0, 0, 0x20); st[0x100] = 0; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
void PickupTakeHook(uint8_t* st) {
    if (void* it = PickupItemSeh(st)) {
        bool deny; { std::lock_guard<std::mutex> l(g_DenyMx); deny = g_Deny.count(it) != 0; }
        if (deny) { EmptyPickupSeh(st); ++g_Denied; FileLog("[GL-ITEM] the other player has item %p: our pickup ends with an empty hand (%u so far)", it, g_Denied); }
        else ContractEvents::Hand();
    }
    g_PickupTake(st);
}
void Deny(void* it, uint64_t untilUs) { g_Lost[it] = untilUs; std::lock_guard<std::mutex> l(g_DenyMx); g_Deny.insert(it); }
void DenyStep(uint64_t now) {
    std::erase_if(g_Lost, [&](const auto& e) { return now > e.second; });
    std::unordered_set<void*> d; for (const auto& [it, t] : g_Lost) d.insert(it); for (const auto& [k, h] : g_Hidden) d.insert(h.it);
    std::lock_guard<std::mutex> l(g_DenyMx); g_Deny.swap(d);
}
uint32_t g_ClaimTx = 0, g_ClaimRx = 0, g_ClaimConflicts = 0, g_ClaimUnres = 0;
constexpr uint64_t kClaimUs = 4000000;
uint64_t g_LastScanUs = 0, g_LastPinUs = 0;
bool g_Active = false, g_Primed = false;
uint32_t g_TakenTx, g_TakenRx, g_PlacedTx, g_PlacedRx, g_Spawned, g_SpawnFail, g_HiddenN, g_Restored, g_Faults;
char g_Status[400] = "idle";

uint64_t NowUsLocal() {
    LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
    return uint64_t(c.QuadPart / f.QuadPart) * 1000000ull + uint64_t(c.QuadPart % f.QuadPart) * 1000000ull / uint64_t(f.QuadPart);
}
const char* RepoStr(const uint8_t r[16]) {
    static char s[4][40]; static int n = 0; char* o = s[n++ & 3];
    snprintf(o, 40, "%02x%02x%02x%02x-%02x%02x", r[0], r[1], r[2], r[3], r[4], r[5]); return o;
}
float Dist(const float a[3], const float b[3]) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2]; return std::sqrt(x * x + y * y + z * z);
}

bool GetPose(const ZEntityRef& r, Pose& o) {
    __try {
        auto* sp = r.QueryInterface<ZSpatialEntity>(); if (!sp) return false;
        const SMatrix m = sp->GetObjectToWorldMatrix();
        o.p[0] = m.Trans.x; o.p[1] = m.Trans.y; o.p[2] = m.Trans.z;
        o.r[0] = m.XAxis.x; o.r[1] = m.XAxis.y; o.r[2] = m.XAxis.z;
        o.r[3] = m.YAxis.x; o.r[4] = m.YAxis.y; o.r[5] = m.YAxis.z;
        o.r[6] = m.ZAxis.x; o.r[7] = m.ZAxis.y; o.r[8] = m.ZAxis.z;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool SetPose(const ZEntityRef& r, const Pose& o);
ZEntityRef ModelOf(void* it) {
    __try { if (it) return ((ZHM5Item*)it)->m_rGeomentity.m_entityRef; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return ZEntityRef{};
}
using BodyGetFn = void(*)(void*, SMatrix*); using BodySetFn = void(*)(void*, const SMatrix*); using BodyVelFn = void(*)(void*, const float*);
struct Body { void* obj; BodyGetFn g; BodySetFn s; BodyVelFn v; };
uint32_t g_BodyLog = 0, g_BodyFail = 0;
bool ItemBody(void* it, Body& b) {
    __try {
        uint8_t* acc = *(uint8_t**)((uint8_t*)it + 0x130); if (!acc || (uintptr_t)acc < 0x10000) return false;
        void** vt = *(void***)acc; if (!vt) return false;
        const uint64_t base = (uint64_t)GetModuleHandleA(nullptr), lim = base + 0x2000000, f = (uint64_t)vt[7];
        if (f < base || f > lim) return false;
        void* o = ((void*(*)(void*))f)(acc); if (!o || (uintptr_t)o < 0x10000) return false;
        void** bv = *(void***)o; if (!bv) return false;
        const uint64_t a = (uint64_t)bv[2], c = (uint64_t)bv[7], d = (uint64_t)bv[0x300 / 8];
        if (a < base || a > lim || c < base || c > lim || d < base || d > lim) return false;
        b.obj = o; b.g = (BodyGetFn)a; b.s = (BodySetFn)c; b.v = (BodyVelFn)d;
        if (g_BodyLog < 6) { ++g_BodyLog; FileLog("[GL-ITEM] item %p physics body %p vtable exe+0x%llX (ragdoll body class is exe+0x1F4AF70)", it, o, (unsigned long long)((uint64_t)bv - base)); }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_BodyFail; return false; }
}
bool MatOk(const SMatrix& m) {
    const float v[12] = { m.XAxis.x, m.XAxis.y, m.XAxis.z, m.YAxis.x, m.YAxis.y, m.YAxis.z, m.ZAxis.x, m.ZAxis.y, m.ZAxis.z, m.Trans.x, m.Trans.y, m.Trans.z };
    for (float x : v) if (!(std::fabs(x) < 5000.0f)) return false;
    const float l = v[0] * v[0] + v[1] * v[1] + v[2] * v[2]; if (l < 0.7f || l > 1.3f) return false;
    return std::fabs(v[9]) + std::fabs(v[10]) + std::fabs(v[11]) > 0.05f;
}
bool GetItemPose(const ZEntityRef& r, void* it, Pose& o) {
    Body b;
    if (it && ItemBody(it, b)) {
        bool ok = false; SMatrix m{};
        __try { b.g(b.obj, &m); ok = MatOk(m); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
        if (ok) {
            o.p[0] = m.Trans.x; o.p[1] = m.Trans.y; o.p[2] = m.Trans.z;
            o.r[0] = m.XAxis.x; o.r[1] = m.XAxis.y; o.r[2] = m.XAxis.z; o.r[3] = m.YAxis.x; o.r[4] = m.YAxis.y; o.r[5] = m.YAxis.z;
            o.r[6] = m.ZAxis.x; o.r[7] = m.ZAxis.y; o.r[8] = m.ZAxis.z;
            return true;
        }
    }
    const ZEntityRef model = ModelOf(it); Pose mp;
    if (model && GetPose(model, mp) && std::fabs(mp.p[0]) + std::fabs(mp.p[1]) + std::fabs(mp.p[2]) >= 0.05f) { o = mp; return true; }
    return GetPose(r, o);
}
float ModelOff(void* it, const Pose& o) {
    const ZEntityRef model = ModelOf(it); Pose m; if (!model || !GetPose(model, m)) return -1.f;
    const float x = m.p[0] - o.p[0], y = m.p[1] - o.p[1], z = m.p[2] - o.p[2]; return std::sqrt(x * x + y * y + z * z);
}
bool ApplyItemPose(const ZEntityRef& r, void* it, const Pose& o, bool zeroVel) {
    const bool root = SetPose(r, o);
    Body b; bool phys = false;
    if (it && ItemBody(it, b)) {
        __try {
            SMatrix m{};
            m.XAxis = float4(o.r[0], o.r[1], o.r[2], 0.f); m.YAxis = float4(o.r[3], o.r[4], o.r[5], 0.f); m.ZAxis = float4(o.r[6], o.r[7], o.r[8], 0.f);
            m.Trans = float4(o.p[0], o.p[1], o.p[2], 1.f);
            b.s(b.obj, &m);
            if (zeroVel) { const float z[4] = {}; b.v(b.obj, z); }
            phys = true;
        } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; }
    }
    const ZEntityRef model = ModelOf(it); const bool seen = model && !(model == r) && SetPose(model, o);
    return root || phys || seen;
}
bool SetPose(const ZEntityRef& r, const Pose& o) {
    __try {
        auto* sp = r.QueryInterface<ZSpatialEntity>(); if (!sp) return false;
        SMatrix m = sp->GetObjectToWorldMatrix();
        m.XAxis.x = o.r[0]; m.XAxis.y = o.r[1]; m.XAxis.z = o.r[2];
        m.YAxis.x = o.r[3]; m.YAxis.y = o.r[4]; m.YAxis.z = o.r[5];
        m.ZAxis.x = o.r[6]; m.ZAxis.y = o.r[7]; m.ZAxis.z = o.r[8];
        m.Trans.x = o.p[0]; m.Trans.y = o.p[1]; m.Trans.z = o.p[2];
        sp->SetObjectToWorldMatrixFromEditor(m); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint32_t g_PhysResync = 0, g_PhysFail = 0;
void ResyncPhysics(const ZEntityRef& ref, const char* why, int mode = 0) {
    __try {
        auto* it = ref.QueryInterface<ZHM5Item>(); if (!it) return;
        if (mode) {
            ZString v("m_bValue"); ZEntityRef pick = it->m_rItemPickupEnabled.m_entityRef, vis = it->m_rItemVisible.m_entityRef; const bool on = mode == 2;
            const bool a = pick && pick.SetProperty<bool>(v, on), b = vis && vis.SetProperty<bool>(v, on);
            static uint32_t n = 0; if (n++ < 30 || !a) FileLog("[GL-ITEM] %s: can be picked up -> %s (%s), visible -> %s (%s)", why, on ? "yes" : "no", a ? "set" : pick ? "REFUSED" : "no flag", on ? "yes" : "no", b ? "set" : vis ? "REFUSED" : "no flag");
        }
        if (mode) {
            const bool on = mode == 2; ZEntityRef g = it->m_rGeomentity.m_entityRef;
            const bool set = g && g.SetProperty<bool>(ZString("m_bVisible"), on);
            static uint32_t n = 0; if (n++ < 40) FileLog("[GL-ITEM] %s: model switched %s: %s", why, on ? "on" : "off", set ? "set" : g ? "REFUSED" : "no model");
        }
        ZEntityRef flag = it->m_rItemInPhysicsWorld.m_entityRef;
        if (!flag) { if (++g_PhysFail <= 5) FileLog("[GL-ITEM] physics resync (%s): item has no InPhysicsWorld flag entity", why); return; }
        ZString prop("m_bValue");
        bool off = true, on = true;
        if (mode == 0 || mode == 1) off = flag.SetProperty<bool>(prop, false);
        if (mode == 0 || mode == 2) on = flag.SetProperty<bool>(prop, true);
        if (++g_PhysResync <= 24 || !off || !on) FileLog("[GL-ITEM] physics resync (%s): InPhysicsWorld off=%d on=%d", why, (int)off, (int)on);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; }
}
void ParkAgain(const Hidden& h) {
    static uint32_t n = 0; const float off = ModelOff(h.it, h.pose); ApplyItemPose(h.ref, h.it, h.pose, true); ResyncPhysics(h.ref, "parked again", 1);
    if (n++ < 40) FileLog("[GL-ITEM] a parked item had come back into sight %.0f ms after it was put away (model %.1f m from its place): parked again", (NowUsLocal() - h.atUs) / 1000.0, off);
}
void BlendPose(Pose& cur, const Pose& to, float a) {
    for (int i = 0; i < 3; ++i) cur.p[i] += (to.p[i] - cur.p[i]) * a;
    for (int i = 0; i < 9; ++i) cur.r[i] += (to.r[i] - cur.r[i]) * a;
    float* x = cur.r; float* y = cur.r + 3; float* z = cur.r + 6;
    auto norm = [](float* v) { const float l = std::sqrt(v[0]*v[0] + v[1]*v[1] + v[2]*v[2]); if (l > 1e-6f) { v[0] /= l; v[1] /= l; v[2] /= l; } };
    norm(x);
    const float d = x[0]*y[0] + x[1]*y[1] + x[2]*y[2]; y[0] -= d*x[0]; y[1] -= d*x[1]; y[2] -= d*x[2]; norm(y);
    float c[3] = { x[1]*y[2] - x[2]*y[1], x[2]*y[0] - x[0]*y[2], x[0]*y[1] - x[1]*y[0] };
    const float s = (c[0]*z[0] + c[1]*z[1] + c[2]*z[2]) < 0.f ? -1.f : 1.f;
    z[0] = c[0]*s; z[1] = c[1]*s; z[2] = c[2]*s;
}
bool KeySeh(const ZEntityRef& r, uint64_t& out) {
    __try { out = EntityKey(r); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
enum ReadWhy { kRdOk, kRdNull, kRdNoItem, kRdNoConfig, kRdNoPose, kRdFault, kRdN };
bool ReadEntrySeh(const TEntityRef<IItemBase>& e, const ZEntityRef& hero, Entry& o, int& why) {
    __try {
        o.ref = e.m_entityRef; if (!o.ref) { why = kRdNull; return false; }
        auto* it = o.ref.QueryInterface<ZHM5Item>(); if (!it) { why = kRdNoItem; return false; }
        o.it = it;
        o.mine = it->m_pOwner == hero;
        o.attached = !o.mine && (bool)it->m_pOwner; o.owner = it->m_pOwner;
        if (!it->m_pItemConfigDescriptor) { why = kRdNoConfig; return false; }
        std::memcpy(o.repo, &it->m_pItemConfigDescriptor->m_ItemID, 16);
        Pose p; if (!GetItemPose(o.ref, it, p)) { why = kRdNoPose; return false; }
        std::memcpy(o.pos, p.p, 12);
        o.waiting = !it->m_pOwner && std::fabs(p.p[0]) < 0.01f && std::fabs(p.p[1]) < 0.01f && p.p[2] < -100.f;
        why = kRdOk; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { why = kRdFault; return false; }
}
bool ReadEntry(const TEntityRef<IItemBase>& e, const ZEntityRef& hero, Entry& o) { int why = kRdOk; return ReadEntrySeh(e, hero, o, why); }
uint32_t g_Unread[kRdN] = {};
std::unordered_set<uint64_t> g_UnreadLogged;
void NoteUnreadable(const TEntityRef<IItemBase>& e, const Entry& en, int why) {
    static const char* const kWhy[kRdN] = { "ok", "no entity", "not a ZHM5Item", "no item config", "no readable transform", "read fault" };
    uint64_t key = 0; if (!KeySeh(e.m_entityRef, key)) key = (uint64_t)(uintptr_t)e.m_entityRef.m_pObj;
    if (g_UnreadLogged.size() >= 24 || !g_UnreadLogged.insert(key ^ ((uint64_t)why << 60)).second) return;
    FileLog("[GL-ITEM] world item key=%016llx unreadable: %s%s%s", (unsigned long long)key, kWhy[why < kRdN ? why : kRdFault],
            why == kRdNoPose ? ", repo=" : "", why == kRdNoPose ? RepoStr(en.repo) : "");
}
bool HeroRef(ZEntityRef& out) {
    __try { auto h = SDK()->GetLocalPlayer(); if (!h || !h.m_entityRef) return false; out = h.m_entityRef; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
size_t ItemCount() {
    __try { auto* a = WorldItems(); return a ? a->size() : 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
bool ItemAt(size_t i, TEntityRef<IItemBase>& out) {
    __try { auto* a = WorldItems(); if (!a || i >= a->size()) return false; out = (*a)[i]; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}

using ItemKeys::Kin;
uint64_t g_OwnNumbers = 0;
uint64_t OwnNumbersSeh() {
    __try {
        auto h = SDK()->GetLocalPlayer(); auto* man = h ? h.m_pInterfaceRef : nullptr; auto* who = man ? man->m_pCharacter.m_pInterfaceRef : nullptr;
        if (who && who->m_rSubcontrollerContainer.m_entityRef) return who->m_rSubcontrollerContainer.m_entityRef->GetType()->m_nEntityID >> 18;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return 0;
}
bool OwnNumberSeh(const ZEntityRef& ref) {
    __try { const uint64_t id = ref->GetType()->m_nEntityID; return g_OwnNumbers && (id & 15) == 5 && id >> 18 == g_OwnNumbers; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint64_t IdSeh(const ZEntityRef& ref) { __try { return ref->GetType()->m_nEntityID; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
bool ItemKeySeh(const ZEntityRef& ref, const void* it, bool own, uint64_t& out) {
    __try {
        ItemKeys::Maker m(ref->GetType()->m_nEntityID); ZEntityRef up = ref.GetLogicalParent();
        for (int i = 0; i < 7 && up; ++i) { const auto* ty = up->GetType(); if (!ty) break; m.Parent(ty->m_nEntityID); up = up.GetLogicalParent(); }
        if (const auto* conf = it ? ((const ZHM5Item*)it)->m_pItemConfigDescriptor : nullptr) { uint64_t r[2]; std::memcpy(r, &conf->m_ItemID, 16); m.Type(r); }
        if (own) m.Own(g_Host);
        out = m.Key(); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
struct Known { uint64_t id, key; }; std::unordered_map<void*, Known> g_Keys;
uint64_t ItemKey(const ZEntityRef& ref, void* it) {
    const uint64_t id = IdSeh(ref); if (!id) return 0;
    const auto k = g_Keys.find(it); if (k != g_Keys.end() && k->second.id == id) return k->second.key;
    uint64_t key = 0; if (!ItemKeySeh(ref, it, OwnNumberSeh(ref), key)) return 0;
    if (it) g_Keys[it] = Known{ id, key }; return key;
}
uint64_t KeyOf(const ZEntityRef& ref, void* it) {
    const auto o = g_KeyOverride.find(it);
    return o != g_KeyOverride.end() ? o->second : ItemKey(ref, it);
}

bool FlagOff(const void* valueBool) { return valueBool && !((const uint8_t*)valueBool)[0x20]; }
bool UsedUpSeh(void* it) { __try { const auto* i = (const ZHM5Item*)it; return FlagOff(i->m_rItemVisible.m_pInterfaceRef) && FlagOff(i->m_rItemPickupEnabled.m_pInterfaceRef); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool BackInSight(const Hidden& h) {
    __try {
        const auto* pick = (const uint8_t*)((const ZHM5Item*)h.it)->m_rItemPickupEnabled.m_pInterfaceRef; if (pick && pick[0x20]) return true;
        const uint8_t* m = *(const uint8_t* const*)((const uint8_t*)h.it + 0x120); if (!m) return false;
        const uint32_t f = *(const uint32_t*)(m + 0x6c); return (f & 1) && !(f & 0x100) && *(const float*)(m + 0x4c) > h.pose.p[2] + 50.f;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void SendTaken(const ItemSendFn& send, uint64_t key, const uint8_t repo[16], const float* pos, const char* why, bool picked = true) {
    ItemTakenPayload p{}; p.Key = key; p.Seq = ++g_TxSeq; p.Picked = picked;
    if (repo) { std::memcpy(p.Repo, repo, 16); p.HaveRepo = 1; }
    if (pos) std::memcpy(p.Pos, pos, 12);
    send(PacketType::ItemTaken, &p, sizeof(p), true); ++g_TakenTx;
    FileLog("[GL-ITEM] tx taken key=%016llx repo=%s (%s) seq=%u", (unsigned long long)key, repo ? RepoStr(repo) : "?", why, p.Seq);
}
void SendClaim(const ItemSendFn& send, uint64_t key, const uint8_t* repo, const float* pos, uint8_t kind) {
    ItemClaimPayload p{}; p.Key = key; p.Seq = ++g_TxSeq; p.Kind = kind;
    if (repo) { std::memcpy(p.Repo, repo, 16); p.HaveRepo = 1; }
    if (pos) std::memcpy(p.Pos, pos, 12);
    send(PacketType::ItemClaim, &p, sizeof(p), true); ++g_ClaimTx;
}
bool SetPickupEnabled(const ZEntityRef& ref, bool on) {
    __try {
        auto* it = ref.QueryInterface<ZHM5Item>(); if (!it) return false;
        ZEntityRef pick = it->m_rItemPickupEnabled.m_entityRef; if (!pick) return false;
        ZString v("m_bValue"); return pick.SetProperty<bool>(v, on);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool SubactionItemSeh(const ZEntityRef* sub, ZEntityRef* out, void** item, int* how) {
    __try {
        auto* s = sub->QueryInterface<ZSubaction>(); if (!s) { *how = -1; return false; }
        ZEntityRef o = s->m_Object;
        for (int i = 0; o && i < 3; ++i) { if (auto* it = o.QueryInterface<ZHM5Item>()) { *out = o; *item = it; *how = 1 + i; return true; } o = o.GetLogicalParent(); }
        ZEntityRef up = *sub;
        for (int i = 0; i < 4; ++i) { up = up.GetLogicalParent(); if (!up) break; if (auto* it = up.QueryInterface<ZHM5Item>()) { *out = up; *item = it; *how = 10 + i; return true; } }
        *how = 0; return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) { *how = -2; return false; }
}
bool RepoOfSeh(void* it, uint8_t out[16]) {
    __try { auto* i = (ZHM5Item*)it; if (!i->m_pItemConfigDescriptor) return false; std::memcpy(out, &i->m_pItemConfigDescriptor->m_ItemID, 16); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void ItemOwnRef(void* it, ZEntityRef& ref) { __try { ZEntityRef own; if (EntityOf(it, own)) ref = own; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
void ClaimStep(uint64_t now, const ItemSendFn& send) {
    std::vector<ClaimIn> in; { std::lock_guard<std::mutex> l(g_ClaimMx); in.swap(g_ClaimIn); }
    for (const ClaimIn& c : in) {
        ZEntityRef ref; void* it = nullptr; int how = 0;
        if (!SubactionItemSeh(&c.sub, &ref, &it, &how)) { static int s_N = 0; if (s_N++ < 20) FileLog("[GL-ITEM] pickup %s: no item found behind the prompt (%d)", c.started ? "start" : "stop", how); continue; }
        if (!g_World.count(it)) { static int s_W = 0; if (s_W++ < 20) FileLog("[GL-ITEM] pickup %s: the prompt's item is not lying in the world, no claim", c.started ? "start" : "stop"); continue; }
        if (const auto nb = g_Near.find(it); nb != g_Near.end()) ref = nb->second.ref; else ItemOwnRef(it, ref);
        const uint64_t key = KeyOf(ref, it); if (!key) continue;
        if (c.started) {
            const auto mc = g_MyClaims.find(it); if (mc != g_MyClaims.end() && now - mc->second.atUs < 1500000) continue;
            if (const auto pc = g_PeerClaims.find(key); pc != g_PeerClaims.end() && now < pc->second.untilUs) {
                ++g_ClaimConflicts; Deny(it, pc->second.untilUs);
                FileLog("[GL-ITEM] this player reached for key=%016llx after the other player had: theirs", (unsigned long long)key); continue;
            }
            g_MyClaims[it] = MyClaim{ key, now };
            uint8_t repo[16]; const bool haveRepo = RepoOfSeh(it, repo); Pose pose{}; GetItemPose(ref, it, pose);
            SendClaim(send, key, haveRepo ? repo : nullptr, pose.p, 1);
            FileLog("[GL-ITEM] this player started picking up key=%016llx repo=%s (item found %s) -> claim sent", (unsigned long long)key, haveRepo ? RepoStr(repo) : "?",
                    how < 10 ? "as the prompt's object" : "as the prompt's parent");
        } else {
            const auto mc = g_MyClaims.find(it); if (mc == g_MyClaims.end()) continue;
            const uint64_t claimed = mc->second.key; g_MyClaims.erase(mc); SendClaim(send, claimed, nullptr, nullptr, 0);
            FileLog("[GL-ITEM] this player stopped picking up key=%016llx -> claim released", (unsigned long long)key);
        }
    }
    for (auto m = g_MyClaims.begin(); m != g_MyClaims.end();) if (now - m->second.atUs > kClaimUs || g_Owned.count(m->first)) m = g_MyClaims.erase(m); else ++m;
    for (auto pc = g_PeerClaims.begin(); pc != g_PeerClaims.end();) {
        if (now < pc->second.untilUs) { ++pc; continue; }
        if (!g_Hidden.count(pc->first) && g_Live.count(pc->second.it) && !g_Owned.count(pc->second.it)) {
            const bool ok = SetPickupEnabled(pc->second.ref, true);
            FileLog("[GL-ITEM] the other player's pickup of key=%016llx did not finish in %.0f s: pickup prompt back on here (%s)", (unsigned long long)pc->first, kClaimUs / 1e6, ok ? "set" : "FAILED");
        }
        pc = g_PeerClaims.erase(pc);
    }
}
void SendPlaced(const ItemSendFn& send, Track& t, const Pose& pose, bool fin) {
    ItemPlacedPayload p{};
    p.Key = t.key; std::memcpy(p.Repo, t.repo, 16); std::memcpy(p.Pos, pose.p, 12); std::memcpy(p.Rot, pose.r, 36);
    p.Final = fin ? 1 : 0; p.Pad[0] = t.ann ? 1 : 0; p.Seq = ++g_TxSeq;
    send(PacketType::ItemPlaced, &p, sizeof(p), fin || t.sent == 0); ++g_PlacedTx; ++t.sent; if (fin) g_Told.try_emplace(t.it, 0);
    if (fin || t.sent == 1)
        FileLog("[GL-ITEM] tx placed key=%016llx repo=%s pos=(%.2f,%.2f,%.2f) %s after %u updates", (unsigned long long)t.key, RepoStr(t.repo),
                pose.p[0], pose.p[1], pose.p[2], fin ? "FINAL" : "first", t.sent);
}

void StartTrack(const ZEntityRef& ref, void* it, const uint8_t repo[16], uint64_t now, const char* why, bool ann = false) {
    if (g_Stuck.count(it) || g_Spent.count(it)) return;
    for (const auto& t : g_Tracks) if (t.it == it) return;
    Track t{}; t.ref = ref; t.it = it; t.key = KeyOf(ref, it); t.ann = ann; std::memcpy(t.repo, repo, 16);
    if (!GetItemPose(ref, it, t.last)) return;
    {
        ZEntityRef hero; Pose hp;
        if (HeroRef(hero) && GetPose(hero, hp)) {
            t.drop = hp; t.drop.p[0] += hp.r[3] * 0.6f; t.drop.p[1] += hp.r[4] * 0.6f; t.drop.p[2] += 0.2f; t.haveDrop = true;
        }
    }
    t.startUs = t.stillUs = now; t.txUs = 0;
    g_Tracks.push_back(t);
    FileLog("[GL-ITEM] local %s: tracking key=%016llx repo=%s at (%.2f,%.2f,%.2f)", why, (unsigned long long)t.key, RepoStr(repo), t.last.p[0], t.last.p[1], t.last.p[2]);
}

void StreamTracks(uint64_t now, const ItemSendFn& send) {
    for (size_t i = 0; i < g_Tracks.size();) {
        Track& t = g_Tracks[i];
        if (t.sent && g_Spent.count(t.it)) { g_Told.try_emplace(t.it, 0); g_Tracks.erase(g_Tracks.begin() + i); continue; }
        if (t.txUs && now - t.txUs < kStreamUs) { ++i; continue; }
        Pose p;
        if (!GetItemPose(t.ref, t.it, p)) { FileLog("[GL-ITEM] track key=%016llx lost (entity unreadable)", (unsigned long long)t.key); g_Tracks.erase(g_Tracks.begin() + i); continue; }
        if (std::fabs(p.p[0]) + std::fabs(p.p[1]) + std::fabs(p.p[2]) < 0.05f) {
            if (now - t.startUs >= 1500000 && t.haveDrop) {
                t.last = t.drop; SendPlaced(send, t, t.drop, true);
                FileLog("[GL-ITEM] key=%016llx repo=%s never left the origin: sent the hero's drop spot (%.2f,%.2f,%.2f) as the final pose", (unsigned long long)t.key, RepoStr(t.repo), t.drop.p[0], t.drop.p[1], t.drop.p[2]);
                g_Tracks.erase(g_Tracks.begin() + i); continue;
            }
            if (now - t.startUs >= kMaxTrackUs) g_Tracks.erase(g_Tracks.begin() + i); else ++i;
            continue;
        }
        if (Dist(p.p, t.last.p) > 0.01f) t.stillUs = now;
        t.last = p;
        const bool fin = now - t.stillUs >= kRestUs || now - t.startUs >= kMaxTrackUs;
        SendPlaced(send, t, p, fin); t.txUs = now;
        if (fin) g_Tracks.erase(g_Tracks.begin() + i); else ++i;
    }
}

void Hide(uint64_t key, const Local& l);
void NameIt(uint64_t key, uint64_t own, const Local& l) {
    g_ByKey[key] = l; g_Quiet.erase(l.it); if (key != own && !g_Host) g_KeyOverride[l.it] = key;
}
bool TakeAwaited(const Entry& en, uint64_t own, uint64_t now) {
    auto best = g_Await.find(own); float bd = kKinM;
    if (best == g_Await.end()) for (auto w = g_Await.begin(); w != g_Await.end(); ++w) if (Kin(w->first) == Kin(own)) if (const float d = Dist(w->second.pose.p, en.pos); d < bd) { bd = d; best = w; }
    if (best == g_Await.end()) return false;
    const uint64_t key = best->first; const Await a = best->second; g_Await.erase(best); NameIt(key, own, Local{ en.ref, en.it }); g_Told.try_emplace(en.it, 0);
    Pose at; if (!GetItemPose(en.ref, en.it, at) || Dist(at.p, a.pose.p) > kSnapM) at = a.pose;
    g_Smooth[key] = Smooth{ en.ref, en.it, at, a.pose, now, a.fin }; g_Suppress[en.it] = now + 1500000;
    FileLog("[GL-ITEM] our own repo=%s is the other game's key=%016llx (%s), %.0f ms later: no copy needed", RepoStr(en.repo), (unsigned long long)key, key == own ? "same number" : "same owner and type", (now - a.sinceUs) / 1000.0);
    return true;
}
bool MergeCopy(const Entry& en, uint64_t own, uint64_t now, const std::unordered_set<void*>& live) {
    for (auto& [ticket, pd] : g_Pending) {
        if (pd.hide || !(pd.key == own || (Kin(pd.key) == Kin(own) && Dist(pd.pose.p, en.pos) <= kKinM))) continue;
        const uint64_t key = pd.key; pd.key = key ^ 0x5bd1e995ull; pd.hide = true; NameIt(key, own, Local{ en.ref, en.it });
        g_Smooth[key] = Smooth{ en.ref, en.it, pd.pose, pd.pose, now, true }; ApplyItemPose(en.ref, en.it, pd.pose, true); g_Suppress[en.it] = now + 1500000;
        FileLog("[GL-ITEM] our own repo=%s is the other game's key=%016llx (%s), no copy needed", RepoStr(en.repo), (unsigned long long)key, key == own ? "same number" : "same owner and type"); return true;
    }
    auto best = g_SpawnedAt.end(); float bd = kKinM;
    for (auto sp = g_SpawnedAt.begin(); sp != g_SpawnedAt.end(); ++sp) {
        if (!live.count(sp->first) || sp->first == en.it) continue;
        if (sp->second.key == own) { best = sp; break; }
        Pose at; if (Kin(sp->second.key) != Kin(own) || now - sp->second.us > 25000000 || !GetItemPose(sp->second.ref, sp->first, at)) continue;
        if (const float d = Dist(at.p, en.pos); d < bd) { bd = d; best = sp; }
    }
    if (best == g_SpawnedAt.end()) return false;
    const uint64_t key = best->second.key, pk = key ^ 0x5bd1e995ull; void* copy = best->first; const ZEntityRef cref = best->second.ref; Pose at; if (!GetItemPose(cref, copy, at)) return false;
    const auto sm = g_Smooth.find(key); if (sm != g_Smooth.end()) at = sm->second.target;
    Pose down = at; down.p[2] -= kHideDepthM; ApplyItemPose(cref, copy, down, true); ResyncPhysics(cref, "parked duplicate", 1);
    g_Hidden[pk] = Hidden{ cref, copy, down, {}, now }; g_KeyOverride[copy] = pk; g_SpawnedAt.erase(best);
    NameIt(key, own, Local{ en.ref, en.it }); g_Smooth[key] = Smooth{ en.ref, en.it, at, at, now, true }; ApplyItemPose(en.ref, en.it, at, true); g_Suppress[en.it] = now + 1500000;
    FileLog("[GL-ITEM] merged: our own repo=%s takes the place of the copy for key=%016llx (%s), the copy is parked", RepoStr(en.repo), (unsigned long long)key, key == own ? "same number" : "same owner and type");
    return true;
}
bool AlreadyGone(const Entry& en, uint64_t own, uint64_t now) {
    size_t best = g_Gone.size(); float bd = kGoneM; bool sure = false;
    for (size_t g = 0; g < g_Gone.size() && !sure; ++g) {
        if (g_Gone[g].key == own) { best = g; sure = true; break; }
        if (Kin(g_Gone[g].key) != Kin(own) || now - g_Gone[g].us > kGoneUs) continue;
        if (const float d = Dist(en.pos, g_Gone[g].pos); d < bd) { bd = d; best = g; }
    }
    if (best >= g_Gone.size()) return false;
    const uint64_t key = g_Gone[best].key; g_Gone.erase(g_Gone.begin() + best); const Local l{ en.ref, en.it };
    if (g_ByKey.count(key)) Hide(key ^ 0xc2b2ae3d27d4eb4full, l); else { g_ByKey[key] = l; Hide(key, l); }
    FileLog("[GL-ITEM] repo=%s left its owner here after the other player took it (%s): hidden", RepoStr(en.repo), sure ? "same number" : "same owner and type, close by"); return true;
}
bool NearSomebody(const float p[3]) { ZEntityRef hero; Pose hp; float o[3]; return (HeroRef(hero) && GetPose(hero, hp) && Dist(p, hp.p) < kWatchM) || (NpcSyncPeerAt(o) && Dist(p, o) < kWatchM); }
void Scan(uint64_t now, const ItemSendFn& send) {
    ZEntityRef hero; if (!HeroRef(hero)) return;
    Pose hp; if (!GetPose(hero, hp)) return;
    if (!g_Primed || !g_OwnNumbers) { g_OwnNumbers = OwnNumbersSeh(); g_Keys.clear(); }
    std::unordered_map<void*, Owned> owned;
    std::unordered_set<void*> world, live;
    std::unordered_map<void*, Near> nearby;
    std::unordered_map<void*, Entry> fresh, worldE, heldE;
    const size_t n = ItemCount();
    if (!n || n > kMaxItems) return;
    uint32_t unread[kRdN] = {};
    struct Keep { uint32_t* d; uint32_t* s; ~Keep() { std::memcpy(d, s, sizeof(uint32_t) * kRdN); } } keepUnread{ g_Unread, unread };
    for (size_t i = 0; i < n; ++i) {
        TEntityRef<IItemBase> e; if (!ItemAt(i, e)) return;
        Entry en{}; int why = kRdOk; if (!ReadEntrySeh(e, hero, en, why)) { ++unread[why]; if (why != kRdNull) NoteUnreadable(e, en, why); continue; }
        live.insert(en.it);
        if (en.mine) { Owned o{ en.ref, {} }; std::memcpy(o.repo, en.repo, 16); owned[en.it] = o; continue; }
        if (en.attached) heldE[en.it] = en;
        if (!en.Loose()) continue;
        world.insert(en.it); worldE[en.it] = en;
        if (Dist(en.pos, hp.p) <= kNearM) { Near nr{ en.ref, KeyOf(en.ref, en.it), {}, {} }; std::memcpy(nr.pos, en.pos, 12); std::memcpy(nr.repo, en.repo, 16); nearby[en.it] = nr; }
        if (g_Primed && !g_World.count(en.it) && (!g_KeyOverride.count(en.it) || g_Holder.count(en.it))) fresh[en.it] = en;
    }

    std::unordered_set<void*> matched, late;
    std::unordered_set<void*> parked; for (const auto& [k, h] : g_Hidden) parked.insert(h.it);
    if (g_Primed) {
        for (const auto& [it, o] : owned) {
            if (g_Owned.count(it)) continue;
            if (parked.count(it)) {
                std::erase_if(g_Hidden, [&](const auto& h) { return h.second.it == it; }); ResyncPhysics(o.ref, "picked up although hidden", 2);
                FileLog("[GL-ITEM] a copy parked under the map was picked up here, repo=%s: shown again, not announced", RepoStr(o.repo)); continue;
            }
            const auto nb = g_Near.find(it);
            if (nb != g_Near.end()) SendTaken(send, nb->second.key, o.repo, nb->second.pos, "pickup");
            else if (g_World.count(it) || g_Dyn.count(it) || g_KeyOverride.count(it)) {
                auto prev=g_PosPrev.find(it);
                SendTaken(send,KeyOf(o.ref,it),o.repo,prev!=g_PosPrev.end()?prev->second.p:hp.p,"previous world item");
            } else if (g_Holder.count(it)) SendTaken(send, KeyOf(o.ref, it), o.repo, hp.p, "taken from somebody");
        }
        for (const auto& [it, nb] : g_Near)
            if (!world.count(it) && !owned.count(it) && !parked.count(it)) SendTaken(send, nb.key, nb.repo, nb.pos, live.count(it) ? "taken by another owner" : "left the world", live.count(it) != 0);
        for (const auto& [it, en] : heldE) {
            if (!g_World.count(it) || g_Near.count(it) || parked.count(it) || NpcSyncShown(en.owner)) continue;
            const auto pv = g_PosPrev.find(it); if (pv != g_PosPrev.end() && NearSomebody(pv->second.p)) SendTaken(send, KeyOf(en.ref, it), en.repo, pv->second.p, "taken by another owner");
        }
        for (const auto& [it, o] : g_Owned) {
            if (owned.count(it)) continue;
            NpcSyncLocalThrow();
            if (world.count(it)) { StartTrack(o.ref, it, o.repo, now, "drop/throw"); matched.insert(it); }
            else { DropWait d{}; std::memcpy(d.repo, o.repo, 16); d.atUs = now; g_Drops.push_back(d);
                   FileLog("[GL-ITEM] local item repo=%s left the hero but is not in the world yet; waiting for its world copy", RepoStr(o.repo)); }
        }
        for (const auto& [it, en] : fresh) {
            if (Dist(en.pos, hp.p) > kNearM) continue;
            for (size_t d = 0; d < g_Drops.size(); ++d)
                if (!std::memcmp(g_Drops[d].repo, en.repo, 16)) { StartTrack(en.ref, it, en.repo, now, "drop (new world entity)", true); g_Drops.erase(g_Drops.begin() + d); g_Dyn.insert(it); matched.insert(it); break; }
        }
        for (const auto& [it, en] : fresh) {
            g_Dyn.insert(it);
            if (matched.count(it) || g_Ann.count(it)) continue;
            const uint64_t own = ItemKey(en.ref, en.it); const auto from = g_Holder.find(it);
            if (!g_KeyOverride.count(it)) {
                if (TakeAwaited(en, own, now) || MergeCopy(en, own, now, live)) continue;
                if (AlreadyGone(en, own, now)) { late.insert(it); continue; }
            }
            if (from != g_Holder.end() && NpcSyncShown(from->second)) {
                static uint32_t s_N = 0; if (s_N++ < 40) FileLog("[GL-ITEM] repo=%s key=%016llx fell from somebody who is only shown here, at (%.2f,%.2f,%.2f): not announced", RepoStr(en.repo), (unsigned long long)own, en.pos[0], en.pos[1], en.pos[2]);
                g_Quiet.insert(it); continue;
            }
            const bool atOnce = from != g_Holder.end() && NpcSyncSent(from->second);
            Ann a{}; a.ref = en.ref; std::memcpy(a.repo, en.repo, 16); a.firstUs = atOnce ? now - kAnnGraceUs : now; g_Ann[it] = a;
            FileLog("[GL-ITEM] new world item repo=%s key=%016llx at (%.2f,%.2f,%.2f): announcing %s", RepoStr(en.repo), (unsigned long long)own, en.pos[0], en.pos[1], en.pos[2], atOnce ? "at once" : "in 0.8 s");
        }
        for (auto a = g_Ann.begin(); a != g_Ann.end();) {
            const auto we = worldE.find(a->first);
            if (we == worldE.end() || owned.count(a->first)) { a = g_Ann.erase(a); continue; }
            if (now - a->second.firstUs < kAnnGraceUs) { ++a; continue; }
            const Entry& en = we->second;
            const uint64_t own = ItemKey(en.ref, en.it); bool known = false; for (const auto& [k, l] : g_ByKey) if (l.it == en.it) { known = true; break; }
            if (known || TakeAwaited(en, own, now) || MergeCopy(en, own, now, live)) { a = g_Ann.erase(a); continue; }
            StartTrack(en.ref, en.it, en.repo, now, "new world item", true);
            a = g_Ann.erase(a);
        }
    }
    for (size_t d = 0; d < g_Drops.size();)
        if (now - g_Drops[d].atUs > kDropMatchUs) { FileLog("[GL-ITEM] drop repo=%s: no world copy appeared (consumed / stashed)", RepoStr(g_Drops[d].repo)); g_Drops.erase(g_Drops.begin() + d); }
        else ++d;
    for (size_t i = 0; i < g_Tracks.size();)
        if (!world.count(g_Tracks[i].it)) g_Tracks.erase(g_Tracks.begin() + i); else ++i;

    if (g_Primed) {
        std::unordered_set<void*> hiddenIts; for (const auto& [k, h] : g_Hidden) hiddenIts.insert(h.it);
        for (const auto& [it, en] : worldE) {
            const auto pv = g_PosPrev.find(it); if (pv == g_PosPrev.end()) continue;
            if (Dist(en.pos, pv->second.p) <= kMoveEpsM) continue;
            const auto su = g_Suppress.find(it); if (su != g_Suppress.end() && now < su->second) continue;
            if (g_Stuck.count(it) || g_Quiet.count(it)) continue;
            if (hiddenIts.count(it) || g_Smooth.count(KeyOf(en.ref, it)) || g_Ann.count(it)) continue;
            bool tracked = false; for (const auto& t : g_Tracks) if (t.it == it) { tracked = true; break; }
            if (!tracked && g_Tracks.size() < 16) StartTrack(en.ref, it, en.repo, now, "moved in the world", true);
        }
    }
    if (g_Primed) for (const auto& [it, en] : worldE) {
        const auto k = g_Told.find(it); if (k == g_Told.end() || parked.count(it) || late.count(it)) continue;
        if (!UsedUpSeh(it)) k->second = 0; else if (!k->second) k->second = now;
        else if (now - k->second >= kUsedUpUs) { SendTaken(send, KeyOf(en.ref, it), en.repo, en.pos, "used up", false); g_Told.erase(k); }
    }
    for (void* it : late) { nearby.erase(it); worldE.erase(it); }
    for (auto& [it,nearItem] : nearby) nearItem.key=KeyOf(nearItem.ref,it);
    g_PosPrev.clear(); for (const auto& [it, en] : worldE) { Pose3 p3; std::memcpy(p3.p, en.pos, 12); g_PosPrev[it] = p3; }
    for (auto it = g_Dyn.begin(); it != g_Dyn.end();) if (!live.count(*it)) it = g_Dyn.erase(it); else ++it;
    for (auto it = g_SpawnedAt.begin(); it != g_SpawnedAt.end();) if (!live.count(it->first)) it = g_SpawnedAt.erase(it); else ++it;
    for (auto it = g_Keys.begin(); it != g_Keys.end();) if (!live.count(it->first)) it = g_Keys.erase(it); else ++it;
    for (auto it = g_Spent.begin(); it != g_Spent.end();) if (!live.count(*it)) it = g_Spent.erase(it); else ++it;
    for (auto it = g_Told.begin(); it != g_Told.end();) if (!live.count(it->first)) it = g_Told.erase(it); else ++it;
    for (auto it = g_Quiet.begin(); it != g_Quiet.end();) if (!live.count(*it) || owned.count(*it) || heldE.count(*it)) it = g_Quiet.erase(it); else ++it;
    g_Holder.clear(); for (const auto& [it, en] : heldE) { g_Holder[it] = en.owner; ItemKey(en.ref, it); }
    for (auto it = g_Suppress.begin(); it != g_Suppress.end();) if (now > it->second + 2000000) it = g_Suppress.erase(it); else ++it;
    for (auto it = g_KeyOverride.begin(); it != g_KeyOverride.end();) if (!live.count(it->first)) it = g_KeyOverride.erase(it); else ++it;
    for (auto it = g_ByKey.begin(); it != g_ByKey.end();) if (!live.count(it->second.it)) it = g_ByKey.erase(it); else ++it;
    for (auto it = g_Hidden.begin(); it != g_Hidden.end();) if (!live.count(it->second.it)) it = g_Hidden.erase(it); else ++it;

    if (!g_Primed) {
        size_t own = 0; for (const auto& [it, o] : owned) own += OwnNumberSeh(o.ref);
        FileLog("[GL-ITEM] primed: %zu items, %zu held by the hero (%zu numbered as his own, %s), %zu in the world", n, owned.size(), own, g_OwnNumbers ? "his numbers known" : "HIS NUMBERS NOT KNOWN", world.size());
    }
    g_Owned.swap(owned); g_World.swap(world); g_Live.swap(live); g_Near.swap(nearby);
    g_Primed = true;
}

bool FindLocal(uint64_t key, Local& out, const float* at = nullptr) {
    const auto b = g_ByKey.find(key);
    if (b != g_ByKey.end()) { out = b->second; return true; }
    ZEntityRef hero; if (!HeroRef(hero)) return false;
    const size_t n = ItemCount(); float bd = kKinM; bool kin = false; uint64_t own = 0; uint8_t repo[16] = {};
    for (size_t i = 0; i < n && i < kMaxItems; ++i) {
        TEntityRef<IItemBase> e; if (!ItemAt(i, e)) break;
        Entry en{}; if (!ReadEntry(e, hero, en) || !en.Loose()) continue;
        const uint64_t k = ItemKey(en.ref, en.it); if (Kin(k) != Kin(key)) continue;
        if (const auto o = g_KeyOverride.find(en.it); o != g_KeyOverride.end() && o->second != key) continue;
        if (k == key) { out = Local{ en.ref, en.it }; g_ByKey[key] = out; g_Ann.erase(en.it); g_Quiet.erase(en.it); return true; }
        const float d = at ? Dist(en.pos, at) : 1e9f; if (d >= bd) continue;
        bool told = false; for (const auto& [bk, l] : g_ByKey) if (l.it == en.it) { told = true; break; }
        if (told) continue;
        bd = d; out = Local{ en.ref, en.it }; own = k; kin = true; std::memcpy(repo, en.repo, 16);
    }
    if (!kin) return false;
    NameIt(key, own, out); g_Ann.erase(out.it);
    FileLog("[GL-ITEM] the other game's key=%016llx is our repo=%s key=%016llx: same owner and type, %.2f m from the place it named", (unsigned long long)key, RepoStr(repo), (unsigned long long)own, bd);
    return true;
}
bool IsMine(void* it) { return g_Owned.count(it) != 0; }
bool HeldSeh(void* it) { __try { return (bool)((ZHM5Item*)it)->m_pOwner; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }

using SpawnerPickedFn = void(*)(void*);
const uint32_t kSpawnerPicked = 0xde90a0_rva;
void* SpawnerOfSeh(const void* it) {
    __try {
        const uint64_t* v = (const uint64_t*)((const uint8_t*)it + 0x410); const bool here = (v[2] >> 62) & 1;
        const uint64_t* e = here ? v : (const uint64_t*)v[0]; const uint64_t n = here ? v[2] & 0xff : (v[1] - v[0]) >> 5; if (!e || n > 64) return nullptr;
        const uint64_t want = (uint64_t)GetModuleHandleA(nullptr) + kSpawnerPicked;
        for (uint64_t i = 0; i < n; ++i) if (e[i * 4] == want) return (void*)e[i * 4 + 3];
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return nullptr;
}
bool SpawnerCodeOk() {
    static int s = -1; if (s >= 0) return s != 0;
    const uint8_t pro[] = { 0x40,0x53,0x48,0x83,0xec,0x30,0x80,0x3d }; bool ok = false;
    __try { ok = !std::memcmp((const uint8_t*)GetModuleHandleA(nullptr) + kSpawnerPicked, pro, sizeof pro); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    s = ok; FileLog("[GL-ITEM] the level hears of the other player's pickups: %s", ok ? "ready" : "prologue MISMATCH, OFF"); return ok;
}
int TellLevelSeh(void* spawner) { __try { ((SpawnerPickedFn)((uint8_t*)GetModuleHandleA(nullptr) + kSpawnerPicked))(spawner); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
void TellLevel(uint64_t key, void* it) {
    if (!SpawnerCodeOk()) return; void* s = SpawnerOfSeh(it); if (!s) return;
    const int ok = TellLevelSeh(s); FileLog("[GL-ITEM] rx taken key=%016llx: the level here was told of the pickup%s", (unsigned long long)key, ok ? "" : " (FAULT)");
}

void OthersPickupStep();
void ReleaseStuck(void* it);
void Hide(uint64_t key, const Local& l) {
    g_StickRx.erase(key); ReleaseStuck(l.it);
    Pose p; if (!GetItemPose(l.ref, l.it, p)) return;
    p.p[2] -= kHideDepthM;
    if (!ApplyItemPose(l.ref, l.it, p, true)) return;
    ResyncPhysics(l.ref, "hidden", 1);
    { Hidden h{ l.ref, l.it, p, {}, NowUsLocal() }; __try { std::memcpy(h.repo, &((ZHM5Item*)l.it)->m_pItemConfigDescriptor->m_ItemID, 16); } __except (EXCEPTION_EXECUTE_HANDLER) {} g_Hidden[key] = h; }
    g_Near.erase(l.it); g_Ann.erase(l.it); g_SpawnedAt.erase(l.it);
    g_KeyOverride[l.it] = key; ++g_HiddenN; g_Smooth.erase(key);
    for (size_t i = 0; i < g_Tracks.size(); ++i) if (g_Tracks[i].it == l.it) { g_Tracks.erase(g_Tracks.begin() + i); break; }
    FileLog("[GL-ITEM] rx taken key=%016llx: hid the local copy under the map", (unsigned long long)key);
}

class SpawnCb { public: void OnItem(uint32_t ticket, TEntityRef<IItemBase> r); };
SpawnCb s_SpawnCb;

void SpawnCb::OnItem(uint32_t ticket, TEntityRef<IItemBase> r) {
    const auto pd = g_Pending.find(ticket);
    if (pd == g_Pending.end()) { FileLog("[GL-ITEM] spawn ticket=%u arrived but nothing is waiting for it", ticket); return; }
    Pending p = pd->second; g_Pending.erase(pd);
    void* it = nullptr;
    __try { it = r.m_entityRef ? r.m_entityRef.QueryInterface<ZHM5Item>() : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { it = nullptr; }
    if (!it) { ++g_SpawnFail; FileLog("[GL-ITEM] spawn ticket=%u key=%016llx: no item entity", ticket, (unsigned long long)p.key); return; }
    const Local l{ r.m_entityRef, it };
    g_ByKey[p.key] = l; g_KeyOverride[it] = p.key; ++g_Spawned; g_Suppress[it] = NowUsLocal() + 2000000;
    { Spawned sp{}; sp.key = p.key; sp.us = NowUsLocal(); sp.ref = r.m_entityRef; if (p.haveRepo) std::memcpy(sp.repo, p.repo, 16); g_SpawnedAt[it] = sp; }
    if (p.hide) { Hide(p.key, l); return; }
    const float was = ModelOff(l.it, p.pose); const bool ok = ApplyItemPose(l.ref, l.it, p.pose, true);
    ResyncPhysics(l.ref, "spawned copy");
    FileLog("[GL-ITEM] spawned copy key=%016llx ticket=%u -> (%.2f,%.2f,%.2f) pose=%s, model %.2f m off -> %.2f m", (unsigned long long)p.key, ticket, p.pose.p[0], p.pose.p[1], p.pose.p[2], ok ? "set" : "FAILED",
            was, ModelOff(l.it, p.pose));
}

uint32_t RequestItemSeh(const uint8_t repo[16], ZEntityRef hero) {
    __try {
        if (!Globals::WorldInventory || !Globals::EntityManager) return 0xffffffffu;
        const uint64_t id = Functions::ZEntityManager_GenerateDynamicObjectID->Call(Globals::EntityManager, hero, EDynamicEntityType::eDET_CharacterInventoryItem, 0);
        ZRepositoryID rid; std::memcpy((void*)&rid, repo, 16);
        const ZMemberDelegate<SpawnCb, void(uint32_t, TEntityRef<IItemBase>)> d(&s_SpawnCb, &SpawnCb::OnItem);
        const uint32_t t = Functions::ZWorldInventory_RequestNewItem->Call(Globals::WorldInventory, rid, d, id, false, {}, hero);
        return t == *Globals::WorldInventory_InvalidTicket ? 0xffffffffu : t;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0xfffffffeu; }
}

void RequestCopy(uint64_t key, const uint8_t repo[16], const Pose& pose) {
    ZEntityRef hero; if (!HeroRef(hero)) return;
    const uint32_t t = RequestItemSeh(repo, hero);
    if (t >= 0xfffffffeu) { ++g_SpawnFail; FileLog("[GL-ITEM] rx placed key=%016llx repo=%s: spawn request %s", (unsigned long long)key, RepoStr(repo), t == 0xfffffffeu ? "faulted" : "rejected (invalid ticket)"); return; }
    Pending pd{}; pd.key = key; pd.pose = pose; pd.haveRepo = true; std::memcpy(pd.repo, repo, 16); pd.sinceUs = NowUsLocal();
    g_Pending[t] = pd;
    FileLog("[GL-ITEM] rx placed key=%016llx repo=%s: no local copy, requested one (ticket=%u)", (unsigned long long)key, RepoStr(repo), t);
}
Pending* PendingFor(uint64_t key) {
    for (auto& [t, p] : g_Pending) if (p.key == key) return &p;
    return nullptr;
}

bool FreshSeq(uint64_t key, uint32_t seq) {
    auto& last = g_RxSeq[key];
    if (last && (int32_t)(seq - last) <= 0) return false;
    last = seq; return true;
}
}

void ItemSyncInit() { WorldItems(); }
namespace {
const uint32_t kPinThrown = 0x38820999, kPinDestroyed = 0x5e7d2c35, kPinShot = 0x43bf28af, kPinOwnedByNpc = 0x8c1d0f4b;
const uint32_t kIllegalTrigger = 0x1c1f80_rva; const uint8_t kIllegalTriggerPro[] = { 0x40,0x56,0x48,0x83,0xec,0x70 };
using IllegalFn = void(*)(void*, void*); IllegalFn o_Illegal = nullptr; thread_local bool t_Copying = false;
void H_Illegal(void* self, void* data) { if (!t_Copying && !GhostApplying()) o_Illegal(self, data); }
struct FusePin { ZEntityRef ref; uint32_t pin; uint64_t us; };
std::mutex g_FuseMx; std::vector<FusePin> g_FuseIn;
struct FuseTx { ZEntityRef ref; void* it; uint64_t key, us; bool npc, went; };
struct BlastAt { Pose pose; uint8_t repo[16]; };
std::unordered_map<uint64_t, BlastAt> g_BlastAt;
std::vector<FuseTx> g_FuseTx; std::unordered_map<uint64_t, Fuse::Copy> g_FuseRx; std::unordered_map<void*, uint64_t> g_FuseOf;
void* FusedItemSeh(const ZEntityRef& r, uint8_t repo[16], ZEntityRef& owner) {
    __try {
        ZHM5Item* it = r.QueryInterface<ZHM5Item>(); if (!it || !it->m_pItemConfigDescriptor) return nullptr;
        std::memcpy(repo, &it->m_pItemConfigDescriptor->m_ItemID, 16); owner = it->m_pOwner; return it;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
bool FirePinSeh(const ZEntityRef& r, uint32_t pin) { __try { ZObjectRef none; r.SignalOutputPin(pin, none); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool FireCopy(const Local& l, uint32_t pin) { ZEntityRef own = l.ref; ItemOwnRef(l.it, own); t_Copying = true; const bool ok = FirePinSeh(own, pin); t_Copying = false; return ok; }
void SendFuse(const ItemSendFn& send, uint64_t key, bool npc, bool went) {
    ItemFusePayload p{}; p.Key = key; p.Npc = npc; p.Went = went; send(PacketType::ItemFuse, &p, sizeof p, true);
    FileLog("[GL-ITEM] tx fuse key=%016llx: %s", (unsigned long long)key, went ? "it went off" : npc ? "thrown by a guard" : "thrown by this player");
}
void SendBlast(const ItemSendFn& send, const ZEntityRef& ref, void* it, const uint8_t repo[16], bool npc) {
    for (const auto& [k, h] : g_Hidden) if (h.it == it) return;
    Pose at; const uint64_t key = KeyOf(ref, it); if (!key || !GetItemPose(ref, it, at)) return;
    ItemFusePayload p{}; p.Key = key; p.Npc = npc; p.Went = p.Blast = 1; std::memcpy(p.Pos, at.p, 12); std::memcpy(p.Rot, at.r, 36); std::memcpy(p.Repo, repo, 16);
    send(PacketType::ItemFuse, &p, sizeof p, true);
    FileLog("[GL-ITEM] tx blast key=%016llx repo=%s at (%.2f,%.2f,%.2f)", (unsigned long long)key, RepoStr(repo), at.p[0], at.p[1], at.p[2]);
}
void BlastStep(uint64_t key, Fuse::Copy& c, uint64_t now) {
    const auto a = g_BlastAt.find(key); if (a == g_BlastAt.end() || c.shot || c.blown || PendingFor(key)) return;
    Local l; const bool have = FindLocal(key, l, a->second.pose.p) && g_Live.count(l.it);
    if (!have) { if (!c.asked) { c.asked = true; g_ByKey.erase(key); RequestCopy(key, a->second.repo, a->second.pose); } return; }
    if (g_Spent.count(l.it) || IsMine(l.it)) {
        c.blown = true; FileLog("[GL-ITEM] rx blast key=%016llx: %s", (unsigned long long)key, IsMine(l.it) ? "this player holds it, left alone" : "it went off here already"); return;
    }
    if (!c.readyUs) {
        g_Hidden.erase(key); g_Smooth.erase(key); ReleaseStuck(l.it); g_KeyOverride[l.it] = key; g_Suppress[l.it] = now + 1500000; g_FuseOf[l.it] = key;
        ApplyItemPose(l.ref, l.it, a->second.pose, true); c.readyUs = now; return;
    }
    if (!c.Blow(now)) return;
    c.shot = true; c.shotUs = now; const bool ok = FireCopy(l, kPinShot);
    FileLog("[GL-ITEM] rx blast key=%016llx repo=%s: going off here %.2f s after the word came%s", (unsigned long long)key, RepoStr(a->second.repo), (now - c.sinceUs) / 1e6, ok ? "" : " FAULT");
}
void FuseStep(uint64_t now, const ItemSendFn& send) {
    std::vector<FusePin> in; { std::lock_guard<std::mutex> l(g_FuseMx); in.swap(g_FuseIn); }
    for (const FusePin& f : in) {
        uint8_t repo[16] = {}; ZEntityRef owner; void* it = FusedItemSeh(f.ref, repo, owner); if (!it) continue;
        const bool blast = Fuse::Blasts(repo); const bool first = f.pin != kPinDestroyed || g_Spent.insert(it).second;
        if (!first || (!blast && !Fuse::Of(repo))) continue;
        const auto copy = g_FuseOf.find(it);
        if (f.pin == kPinDestroyed) {
            if (copy != g_FuseOf.end()) { const auto c = g_FuseRx.find(copy->second); if (c != g_FuseRx.end() && !c->second.blown) { c->second.blown = true; FileLog("[GL-ITEM] fuse key=%016llx: the copy went off here, %.2f s after the throw", (unsigned long long)copy->second, (now - c->second.sinceUs) / 1e6); } }
            else if (blast) { const auto h = g_Holder.find(it); if (h == g_Holder.end() || !NpcSyncShown(h->second)) SendBlast(send, f.ref, it, repo, !IsMine(it)); }
            else for (FuseTx& t : g_FuseTx) if (t.it == it) t.went = true;
            continue;
        }
        if (blast) continue;
        if (copy != g_FuseOf.end()) continue;
        const bool mine = IsMine(it); const auto h = g_Holder.find(it);
        if (!mine && ((h != g_Holder.end() && NpcSyncShown(h->second)) || (owner && NpcSyncShown(owner)))) continue;
        std::erase_if(g_FuseTx, [&](const FuseTx& t) { return t.it == it; }); g_FuseTx.push_back(FuseTx{ f.ref, it, 0, f.us, !mine, false });
    }
    for (auto t = g_FuseTx.begin(); t != g_FuseTx.end();) {
        if (!t->key) for (const Track& k : g_Tracks) if (k.it == t->it && k.sent) { t->key = k.key; SendFuse(send, t->key, t->npc, false); break; }
        if (t->key && t->went) { SendFuse(send, t->key, t->npc, true); t = g_FuseTx.erase(t); continue; }
        if (now - t->us > (t->key ? Fuse::kForgetUs : Fuse::kNoTrackUs)) { if (!t->key) FileLog("[GL-ITEM] a thrown item with a fuse was never announced to the other game"); t = g_FuseTx.erase(t); continue; }
        ++t;
    }
    for (auto f = g_FuseRx.begin(); f != g_FuseRx.end();) {
        const uint64_t key = f->first; Fuse::Copy& c = f->second; if (c.blast) BlastStep(key, c, now);
        const auto b = g_ByKey.find(key);
        const bool here = b != g_ByKey.end() && !PendingFor(key) && !g_Hidden.count(key) && g_Live.count(b->second.it) && !IsMine(b->second.it) && !HeldSeh(b->second.it);
        if (c.Light(here)) {
            const Local l = b->second; uint8_t repo[16] = {}; ZEntityRef owner; const Fuse::Kind* k = FusedItemSeh(l.ref, repo, owner) ? Fuse::Of(repo) : nullptr;
            c.lit = true; c.together = k && k->together; g_FuseOf[l.it] = key;
            const bool a = !c.npc || FireCopy(l, kPinOwnedByNpc), t = FireCopy(l, kPinThrown);
            FileLog("[GL-ITEM] rx fuse key=%016llx: lit here %.2f s after the word came (%s)%s", (unsigned long long)key, (now - c.sinceUs) / 1e6, c.npc ? "a guard's" : "the other player's", a && t ? "" : " FAULT");
        }
        if (c.Shoot() && here) { c.shot = true; c.shotUs = now; const bool ok = FireCopy(b->second, kPinShot); FileLog("[GL-ITEM] rx fuse key=%016llx: going off together with the other game%s", (unsigned long long)key, ok ? "" : " FAULT"); }
        if (c.shot && !c.blown && !c.missed && here && now - c.shotUs > 500000) { c.missed = true; FileLog("[GL-ITEM] rx fuse key=%016llx: told to go off, but it did NOT", (unsigned long long)key); }
        if (c.HideNow(now)) { c.blown = true; if (here) Hide(key, b->second); }
        if (c.Done(now)) { std::erase_if(g_FuseOf, [&](const auto& o) { return o.second == key; }); g_BlastAt.erase(key); f = g_FuseRx.erase(f); } else ++f;
    }
}
void FuseClear() { std::lock_guard<std::mutex> l(g_FuseMx); g_FuseIn.clear(); g_FuseTx.clear(); g_FuseRx.clear(); g_FuseOf.clear(); g_BlastAt.clear(); g_Spent.clear(); }
}
bool InstallFuses() {
    o_Illegal = (IllegalFn)InstallNearHook(kIllegalTrigger, kIllegalTriggerPro, sizeof kIllegalTriggerPro, (void*)&H_Illegal);
    FileLog("[GL-ITEM] thrown grenades burn in both games: %s", o_Illegal ? "ready" : "prologue MISMATCH, OFF"); return o_Illegal != nullptr;
}
void ItemSyncOnOutPin(const ZEntityRef& entity, uint32_t pin) {
    if ((pin != kPinThrown && pin != kPinDestroyed) || !g_Active || !o_Illegal || (t_Copying && pin == kPinThrown)) return;
    std::lock_guard<std::mutex> l(g_FuseMx); if (g_FuseIn.size() < 256) g_FuseIn.push_back(FusePin{ entity, pin, NowUsLocal() });
}
void ItemSyncOnFuse(const uint8_t* body, size_t len) {
    if (!g_Active || !o_Illegal || len < sizeof(ItemFusePayload)) return;
    ItemFusePayload p; std::memcpy(&p, body, sizeof p);
    if (p.Blast) {
        BlastAt a{}; std::memcpy(a.pose.p, p.Pos, 12); std::memcpy(a.pose.r, p.Rot, 36); std::memcpy(a.repo, p.Repo, 16); if (!Fuse::Blasts(a.repo)) return;
        for (float v : p.Pos) if (!std::isfinite(v)) return;
        Fuse::Copy c; c.sinceUs = NowUsLocal(); c.npc = p.Npc != 0; c.blast = c.went = true; g_BlastAt[p.Key] = a; g_FuseRx[p.Key] = c; g_Await.erase(p.Key); return;
    }
    if (p.Went) { const auto f = g_FuseRx.find(p.Key); if (f != g_FuseRx.end()) f->second.went = true; return; }
    Fuse::Copy c; c.sinceUs = NowUsLocal(); c.npc = p.Npc != 0; g_FuseRx[p.Key] = c;
    if (const auto w = g_Await.find(p.Key); w != g_Await.end()) { const Await a = w->second; g_Await.erase(w); RequestCopy(p.Key, a.repo, a.pose); }
}
namespace {
using CastFn = void*(*)(uint64_t, void*);
const uint32_t kCast = 0xf19a30_rva, kSetWorld = 0xf47400_rva, kListAdd = 0x754250_rva, kListErase = 0x7544f0_rva, kRelease = 0x749820_rva;
const uint32_t kPhysAspect = 0x4634650_rva, kSpatialType = 0x4633568_rva, kStickSubType = 0x463d470_rva, kStickSubVt = 0x1e4e250_rva;
bool StickCodeOk() {
    static int s = -1; if (s >= 0) return s != 0;
    const uint8_t cast[] = { 0x48,0x89,0x5c,0x24,0x08,0x48,0x8b,0x01,0x4c,0x8b,0xda }, setw[] = { 0x48,0x8b,0xc4,0x48,0x89,0x58,0x08,0x48,0x89,0x70,0x10 },
        add[] = { 0x40,0x53,0x57,0x48,0x83,0xec,0x28,0x48,0x8b,0xd9 }, era[] = { 0x48,0x89,0x5c,0x24,0x08,0x4c,0x8b,0xc9,0x49,0x8b,0xd8 };
    const uint8_t* b = (const uint8_t*)GetModuleHandleA(nullptr); bool ok = false;
    __try { ok = !std::memcmp(b + kCast, cast, sizeof cast) && !std::memcmp(b + kSetWorld, setw, sizeof setw) && !std::memcmp(b + kListAdd, add, sizeof add) && !std::memcmp(b + kListErase, era, sizeof era); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    s = ok; FileLog("[GL-ITEM] stuck item code %s", ok ? "verified" : "MISMATCH -> thrown items will not stick on this copy"); return ok;
}
bool InExe(const void* f) { const uint64_t b = (uint64_t)GetModuleHandleA(nullptr); return (uint64_t)f > b && (uint64_t)f < b + 0x2000000; }
uint64_t* StickSub() {
    auto h = SDK()->GetLocalPlayer(); uint8_t* hero = h ? (uint8_t*)h.m_pInterfaceRef : nullptr; if (!hero) return nullptr;
    uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr);
    __try {
        uint8_t* ctl = *(uint8_t**)(hero + 0xf28); if (!ctl) return nullptr;
        const uint64_t ent = *(uint64_t*)(ctl + 0x1a8); if (!ent) return nullptr;
        uint64_t* sub = (uint64_t*)((CastFn)(b + kCast))(ent, b + kStickSubType);
        return sub && *sub == (uint64_t)(b + kStickSubVt) ? sub : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
uint64_t* StickEntry(uint64_t* list, void* it) {
    const bool inl = (list[2] >> 62) & 1; uint64_t* p = inl ? list : (uint64_t*)list[0]; uint64_t* e = inl ? list + (list[2] & 0xff) * 4 : (uint64_t*)list[1];
    for (int n = 0; p && p != e && n < 64; ++n, p += 4) if (p[1] == (uint64_t)it + 0x20) return p;
    return nullptr;
}
bool BoneWorld(void* lk, int bone, float m[12]) {
    void** vt = *(void***)lk; if (!InExe(vt[0x3f0 / 8])) return false;
    float t[16] = {}; ((void*(*)(void*, float*, int))vt[0x3f0 / 8])(lk, t, bone);
    for (int i = 0; i < 12; ++i) if (!(std::fabs(t[i]) < 5000.f)) return false;
    std::memcpy(m, t, 48); return true;
}
int AttachToBone(void* it, const ZEntityRef& itemRef, void* actor, uint64_t actorRef, const ItemStickPayload& p) {
    uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr); uint64_t* sub = StickSub(); if (!sub || !StickCodeOk()) return 0;
    __try {
        void* lk = *(void**)((uint8_t*)actor + 0xd0); const uint64_t geom = *(uint64_t*)((uint8_t*)it + 0x328); if (!lk || !geom) return 0;
        void** lv = *(void***)lk; void* sp = ((CastFn)(b + kCast))(geom, b + kSpatialType);
        if (!sp || !InExe(lv[0x2f8 / 8]) || !InExe(lv[0x3a8 / 8])) return 0;
        float B[12]; if (!BoneWorld(lk, p.Bone, B)) return 0;
        const int id = ((int(*)(void*, int))lv[0x2f8 / 8])(lk, p.Bone); if (id == -1) return 0;
        if (const uint64_t ph = *(uint64_t*)((uint8_t*)it + 0x128)) if (void** as = (void**)((CastFn)(b + kCast))(ph, b + kPhysAspect)) {
            void** av = *(void***)as;
            if (((bool(*)(void*))av[0x30 / 8])(as)) if (void** o = ((void**(*)(void*))av[0x38 / 8])(as)) {
                void** ov = *(void***)o;
                if (((bool(*)(void*))ov[0x328 / 8])(o)) {
                    ((void(*)(void*))ov[0x238 / 8])(o); ((void(*)(void*, int, int, int))ov[0x330 / 8])(o, 0, 0, 1); ((void(*)(void*, int))av[0x60 / 8])(as, 1);
                }
            }
        }
        if (!(((uint64_t(*)(void*, void*, int))lv[0x3a8 / 8])(lk, sp, id) & 0xff)) return 0;
        alignas(16) float W[16] = {}; const float* O = p.Off;
        for (int r = 0; r < 4; ++r) for (int c = 0; c < 3; ++c) W[r * 4 + c] = O[r * 3] * B[c] + O[r * 3 + 1] * B[3 + c] + O[r * 3 + 2] * B[6 + c] + (r == 3 ? B[9 + c] : 0.f);
        W[15] = 1.f; ((void(*)(void*, float*))(b + kSetWorld))(sp, W);
        uint64_t e[4] = {}; std::memcpy(&e[0], &itemRef, 8); e[1] = (uint64_t)it + 0x20; e[2] = actorRef; e[3] = (uint64_t)actor;
        if (!StickEntry(sub + 7, it)) ((void*(*)(void*, uint64_t*))(b + kListAdd))(sub + 7, e);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
void ReleaseStuck(void* it) {
    if (!g_Stuck.count(it)) return;
    uint64_t* sub = StickSub(); uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr); bool ok = false;
    if (sub && StickCodeOk()) __try {
        if (uint64_t* e = StickEntry(sub + 7, it)) {
            ((void(*)(void*, uint64_t*))(b + kRelease))(sub, e); uint64_t out[2] = {}; ((void*(*)(void*, void*, uint64_t**))(b + kListErase))(sub + 7, out, &e); ok = true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; }
    g_Stuck.erase(it); FileLog("[GL-ITEM] stuck item %p let go: %s", it, ok ? "ok" : "was not in the hero's list");
}
void StickStep(uint64_t now, const ItemSendFn& send) {
    for (StickTx& t : g_StickTx) {
        if (t.p.Bone >= 0) {
            Track tr{}; tr.ref = t.ref; tr.it = t.it; tr.key = t.key; std::memcpy(tr.repo, t.repo, 16); SendPlaced(send, tr, t.pose, true);
            for (size_t i = 0; i < g_Tracks.size(); ++i) if (g_Tracks[i].it == t.it) { g_Tracks.erase(g_Tracks.begin() + i); break; }
            g_Ann.erase(t.it);
        }
        t.p.Seq = ++g_TxSeq; send(PacketType::ItemStick, &t.p, sizeof t.p, true);
        FileLog("[GL-ITEM] tx %s key=%016llx body=%016llx bone %d", t.p.Bone >= 0 ? "stuck" : "came loose", (unsigned long long)t.key, (unsigned long long)t.p.Actor, t.p.Bone);
    }
    g_StickTx.clear();
    for (auto w = g_StickRx.begin(); w != g_StickRx.end();) {
        const ItemStickPayload& p = w->second.p; Local l; uint64_t ar = 0; void* a = PendingFor(p.Key) ? nullptr : NpcSyncDownActor(p.Actor, &ar);
        if (now - w->second.sinceUs > 4000000) { FileLog("[GL-ITEM] rx stuck key=%016llx: %s here after 4 s, the item stays where it was placed", (unsigned long long)p.Key, a ? "no item" : "the body is not down"); w = g_StickRx.erase(w); continue; }
        if (!a || !FindLocal(p.Key, l)) { ++w; continue; }
        if (!IsMine(l.it)) {
            g_Smooth.erase(p.Key); if (g_Hidden.erase(p.Key)) { ++g_Restored; ResyncPhysics(l.ref, "restored", 2); }
            const int r = AttachToBone(l.it, l.ref, a, ar, p); if (r == 1) g_Stuck[l.it] = Stuck{ p.Key, true };
            FileLog("[GL-ITEM] rx stuck key=%016llx body=%016llx bone %d -> %s", (unsigned long long)p.Key, (unsigned long long)p.Actor, p.Bone, r == 1 ? "attached to the same bone" : r ? "FAULT" : "NOT possible");
        }
        w = g_StickRx.erase(w);
    }
}
}
void ItemSyncQueueStick(void* it, void* actor, int bone) {
    if (!g_Active || !it) return;
    StickTx t{}; float B[12], W[12]; bool ok = false;
    __try {
        if (!EntityOf(it, t.ref)) return;
        ZEntityRef geom; std::memcpy(&geom, (uint8_t*)it + 0x328, 8); void* lk = *(void**)((uint8_t*)actor + 0xd0);
        std::memcpy(t.repo, &((ZHM5Item*)it)->m_pItemConfigDescriptor->m_ItemID, 16);
        ok = t.ref && geom && lk && BoneWorld(lk, bone, B) && GetPose(geom, t.pose);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    t.it = it; t.p.Actor = NpcSyncActorKey(actor); t.p.Bone = bone;
    if (!ok || !t.p.Actor) { FileLog("[GL-ITEM] an item stuck in a body here but could not be read (body key %016llx): not sent", (unsigned long long)t.p.Actor); return; }
    t.key = t.p.Key = KeyOf(t.ref, it);
    std::memcpy(W, t.pose.r, 36); std::memcpy(W + 9, t.pose.p, 12);
    for (int r = 0; r < 4; ++r) for (int c = 0; c < 3; ++c) {
        const float v[3] = { W[r * 3] - (r == 3 ? B[9] : 0.f), W[r * 3 + 1] - (r == 3 ? B[10] : 0.f), W[r * 3 + 2] - (r == 3 ? B[11] : 0.f) };
        t.p.Off[r * 3 + c] = v[0] * B[c * 3] + v[1] * B[c * 3 + 1] + v[2] * B[c * 3 + 2];
    }
    g_Stuck[it] = Stuck{ t.key, false }; g_StickTx.push_back(t);
}
void ItemSyncQueueUnstick(void* it) {
    const auto s = g_Stuck.find(it); if (s == g_Stuck.end()) return;
    const Stuck k = s->second; g_Stuck.erase(s);
    if (k.peer || !g_Active) return;
    StickTx t{}; t.it = it; t.key = t.p.Key = k.key; t.p.Bone = -1; g_StickTx.push_back(t);
}
void ItemSyncOnStick(const uint8_t* body, size_t len) {
    if (!g_Active || len < sizeof(ItemStickPayload)) return;
    ItemStickPayload p; std::memcpy(&p, body, sizeof p); if (!FreshSeq(p.Key, p.Seq)) return;
    if (p.Bone < 0) { g_StickRx.erase(p.Key); const auto b = g_ByKey.find(p.Key); if (b != g_ByKey.end() && g_Live.count(b->second.it)) ReleaseStuck(b->second.it); return; }
    for (float f : p.Off) if (!(std::fabs(f) < 10.f)) return;
    g_StickRx[p.Key] = StickRx{ p, NowUsLocal() };
}

namespace { void DrainImpacts(uint64_t now, const ItemSendFn& send); }
namespace {
uint64_t RefAt(void* it, size_t off) { __try { return *(const uint64_t*)((const uint8_t*)it + off); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
void ListNoisy(uint64_t now) {
    static uint64_t s_HeldUs = 0; std::vector<NoisyItem> list;
    const auto add = [&](const ZEntityRef& ref, void* it, uint64_t key) {
        if (!key) return; NoisyItem n{ key, nullptr, RefAt(it, 0x128), 0 }; std::memcpy(&n.item, &ref, 8);
        Body b{}; if (ItemBody(it, b)) n.body = b.obj; list.push_back(n);
    };
    for (const Track& t : g_Tracks) add(t.ref, t.it, t.key);
    if (now - s_HeldUs >= kScanUs) { s_HeldUs = now; for (const auto& [it, o] : g_Owned) if (g_Live.count(it)) add(o.ref, it, KeyOf(o.ref, it)); }
    ImpactAudioItems(list);
}
}
void ItemSyncTick(bool active, uint64_t now, const ItemSendFn& send) {
    if (!active) {
        if (g_Active) { FileLog("[GL-ITEM] inactive"); g_Owned.clear(); g_World.clear(); g_Near.clear(); g_Tracks.clear(); g_Drops.clear(); g_Ann.clear(); g_SpawnedAt.clear(); g_Dyn.clear(); g_PosPrev.clear(); g_Suppress.clear(); g_Holder.clear(); g_Quiet.clear(); g_Await.clear(); g_Told.clear(); g_UnreadLogged.clear(); std::memset(g_Unread, 0, sizeof g_Unread); }
        g_Active = g_Primed = false; return;
    }
    if (!g_Active) { g_Active = true; g_Primed = false; g_LastScanUs = 0; FileLog("[GL-ITEM] active"); }
    StickStep(now, send);
    StreamTracks(now, send);
    DrainImpacts(now, send);
    ListNoisy(now); ImpactAudioTick(send);
    for (auto it = g_Smooth.begin(); it != g_Smooth.end();) {
        Smooth& s = it->second;
        if (!g_Live.count(s.it) || g_Hidden.count(it->first) || IsMine(s.it)) { it = g_Smooth.erase(it); continue; }
        g_Suppress[s.it] = now + 1500000;
        const float dt = std::min(0.1f, (float)((now - s.lastUs) / 1e6)); s.lastUs = now;
        const bool close = Dist(s.cur.p, s.target.p) < 0.002f;
        if (close && s.fin) {
            ApplyItemPose(s.ref, s.it, s.target, true); ResyncPhysics(s.ref, "final pose");
            const float off = ModelOff(s.it, s.target); static uint32_t n = 0; if (n++ < 60 || off > 0.05f) FileLog("[GL-ITEM] key=%016llx lies still, model %.2f m from its place", (unsigned long long)it->first, off);
            it = g_Smooth.erase(it); continue;
        }
        if (!close) { BlendPose(s.cur, s.target, 1.f - std::exp(-dt / kSmoothTauS)); if (!ApplyItemPose(s.ref, s.it, s.cur, true)) ++g_Faults; }
        ++it;
    }
    if (now - g_LastScanUs >= kScanUs) { g_LastScanUs = now; Scan(now, send); }
    if (g_Primed) { ClaimStep(now, send); FuseStep(now, send); OthersPickupStep(); }
    DenyStep(now);
    for (const auto& [k, h] : g_Hidden) if (now - h.atUs < kFreshHideUs && g_Live.count(h.it) && !IsMine(h.it) && BackInSight(h)) ParkAgain(h);
    for (auto w = g_Await.begin(); w != g_Await.end();) {
        if (now - w->second.sinceUs < kAwaitUs) { ++w; continue; }
        const uint64_t key = w->first; const Await a = w->second; w = g_Await.erase(w); RequestCopy(key, a.repo, a.pose);
    }
    if (now - g_LastPinUs >= kHidePinUs) {
        g_LastPinUs = now;
        for (const auto& [k, h] : g_Hidden) {
            if (!g_Live.count(h.it) || IsMine(h.it)) continue;
            Pose check{};
            if (!GetItemPose(h.ref,h.it,check) || Dist(check.p,h.pose.p)>0.25f)
                ApplyItemPose(h.ref,h.it,h.pose,true);
            if (BackInSight(h)) ParkAgain(h);
        }
        for (auto it = g_Pending.begin(); it != g_Pending.end();)
            if (now - it->second.sinceUs > 10000000) { ++g_SpawnFail; FileLog("[GL-ITEM] spawn ticket=%u key=%016llx never arrived", it->first, (unsigned long long)it->second.key); it = g_Pending.erase(it); }
            else ++it;
    }
    snprintf(g_Status, sizeof(g_Status), "held %zu world %zu tracking %zu | tx taken %u placed %u | rx taken %u placed %u | spawned %u (fail %u) hidden %u restored %u faults %u | unreadable now: not an item %u, no config %u, no transform %u, fault %u",
             g_Owned.size(), g_World.size(), g_Tracks.size(), g_TakenTx, g_PlacedTx, g_TakenRx, g_PlacedRx, g_Spawned, g_SpawnFail, g_HiddenN, g_Restored, g_Faults,
             g_Unread[kRdNoItem], g_Unread[kRdNoConfig], g_Unread[kRdNoPose], g_Unread[kRdFault]);
    static uint64_t s_LogUs = 0;
    if (now - s_LogUs > 15000000) {
        s_LogUs = now; FileLog("[GL-ITEM] status: %s", g_Status);
        if (g_ClaimTx || g_ClaimRx) FileLog("[GL-ITEM] pickup claims: sent %u, received %u, conflicts %u, no copy here %u", g_ClaimTx, g_ClaimRx, g_ClaimConflicts, g_ClaimUnres);
    }
}

namespace { void NoteGone(const ItemTakenPayload& p) {
    std::erase_if(g_Gone, [&](const Gone& g) { return g.key == p.Key; }); if (g_Gone.size() >= 256) g_Gone.erase(g_Gone.begin());
    Gone g{}; std::memcpy(g.repo, p.Repo, 16); std::memcpy(g.pos, p.Pos, 12); g.key = p.Key; g.us = NowUsLocal(); g_Gone.push_back(g);
} }
void ItemSyncOnTaken(const uint8_t* body, size_t len) {
    if (!g_Active || len < sizeof(ItemTakenPayload)) return;
    ItemTakenPayload p; std::memcpy(&p, body, sizeof(p));
    ++g_TakenRx;
    if (!FreshSeq(p.Key, p.Seq)) return;
    g_Await.erase(p.Key);
    if (Pending* pd = PendingFor(p.Key)) { pd->hide = true; if (p.HaveRepo) NoteGone(p); return; }
    if (const auto f = g_FuseRx.find(p.Key); !p.Picked && f != g_FuseRx.end() && f->second.Stays()) { f->second.gone = true; if (p.HaveRepo) NoteGone(p); return; }
    Local l;
    if (!FindLocal(p.Key, l, p.HaveRepo ? p.Pos : nullptr)) {
        if (p.HaveRepo) NoteGone(p);
        FileLog("[GL-ITEM] rx taken key=%016llx repo=%s: nothing like it is lying here", (unsigned long long)p.Key, p.HaveRepo ? RepoStr(p.Repo) : "?"); return;
    }
    g_PeerClaims.erase(p.Key);
    if (IsMine(l.it)) { ++g_ClaimConflicts; FileLog("[GL-ITEM] rx taken key=%016llx: we hold it too, keeping ours (CONFLICT: both pickups had begun)", (unsigned long long)p.Key); return; }
    if (HeldSeh(l.it)) { if (p.HaveRepo) NoteGone(p); FileLog("[GL-ITEM] rx taken key=%016llx: somebody of the level holds it here", (unsigned long long)p.Key); return; }
    if (p.HaveRepo && g_SpawnedAt.count(l.it)) NoteGone(p);
    if (p.Picked) TellLevel(p.Key, l.it);
    Hide(p.Key, l);
}

namespace {
void* HeldAs(uint64_t key, const float at[3], ZEntityRef* who) {
    void* kin = nullptr;
    for (const auto& [it, w] : g_Holder) {
        const auto k = g_Keys.find(it); const auto o = g_KeyOverride.find(it); const uint64_t have = o != g_KeyOverride.end() ? o->second : k != g_Keys.end() ? k->second.key : 0;
        if (Kin(have) != Kin(key) || !g_Live.count(it) || !HeldSeh(it)) continue;
        if (have == key) { if (who) *who = w; return it; }
        Pose p; if (!kin && GetPose(w, p) && Dist(p.p, at) <= kKinM) { kin = it; if (who) *who = w; }
    }
    return kin;
}
bool LetGoOf(uint64_t key, const float at[3]) {
    ZEntityRef who; void* it = HeldAs(key, at, &who); if (!it || !NpcSyncShown(who) || !NpcSyncLetGo(who, false)) return false;
    if (HeldSeh(it)) NpcSyncLetGo(who, true);
    return !HeldSeh(it);
}
}
void ItemSyncOnPlaced(const uint8_t* body, size_t len) {
    if (!g_Active || len < sizeof(ItemPlacedPayload)) return;
    ItemPlacedPayload p; std::memcpy(&p, body, sizeof(p));
    ++g_PlacedRx;
    if (!FreshSeq(p.Key, p.Seq)) return;
    if (const auto f = g_FuseRx.find(p.Key); f != g_FuseRx.end() && f->second.went) return;
    Pose pose; std::memcpy(pose.p, p.Pos, 12); std::memcpy(pose.r, p.Rot, 36);
    std::erase_if(g_Gone, [&](const Gone& g) { return g.key == p.Key; });
    if (Pending* pd = PendingFor(p.Key)) { pd->pose = pose; pd->hide = false; return; }
    if (LetGoOf(p.Key, pose.p)) FileLog("[GL-ITEM] rx placed key=%016llx repo=%s: the one who held it here lets go of it too", (unsigned long long)p.Key, RepoStr(p.Repo));
    Local l; bool have = FindLocal(p.Key, l, pose.p);
    if (have && !IsMine(l.it) && HeldSeh(l.it)) { g_ByKey.erase(p.Key); have = false; }
    if (have) {
        g_Await.erase(p.Key);
        if (IsMine(l.it)) return;
        g_Told.try_emplace(l.it, 0); ReleaseStuck(l.it);
        g_KeyOverride[l.it] = p.Key; g_Suppress[l.it] = NowUsLocal() + 1500000;
        if (g_Hidden.erase(p.Key)) { ++g_Restored; ResyncPhysics(l.ref, "restored", 2); FileLog("[GL-ITEM] rx placed key=%016llx: restored hidden copy at (%.2f,%.2f,%.2f)", (unsigned long long)p.Key, pose.p[0], pose.p[1], pose.p[2]); }
        auto sm = g_Smooth.find(p.Key);
        if (sm == g_Smooth.end() || Dist(sm->second.cur.p, pose.p) > kSnapM) {
            if (!ApplyItemPose(l.ref, l.it, pose, true)) ++g_Faults;
            g_Smooth[p.Key] = Smooth{ l.ref, l.it, pose, pose, NowUsLocal(), p.Final != 0 };
        } else { sm->second.target = pose; sm->second.fin = p.Final != 0; }
        if (p.Final) FileLog("[GL-ITEM] rx placed key=%016llx FINAL at (%.2f,%.2f,%.2f)", (unsigned long long)p.Key, pose.p[0], pose.p[1], pose.p[2]);
        return;
    }
    if (!g_FuseRx.count(p.Key) && HeldAs(p.Key, pose.p, nullptr)) {
        Await& w = g_Await.try_emplace(p.Key, Await{ pose, {}, NowUsLocal(), false }).first->second; w.pose = pose; w.fin = p.Final != 0; std::memcpy(w.repo, p.Repo, 16);
        return;
    }
    RequestCopy(p.Key, p.Repo, pose);
}

namespace {
const uint32_t kEmitRva = 0x68aa40_rva, kArrDtorRva = 0x4ba80_rva;
constexpr uint8_t kEmitPrologue[16] = { 0x48,0x8b,0xc4,0x48,0x89,0x58,0x10,0x48,0x89,0x68,0x18,0x48,0x89,0x70,0x20,0x57 };
constexpr uint8_t kArrDtorPrologue[16] = { 0x40,0x53,0x48,0x83,0xec,0x20,0x48,0xb8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xc0 };
const uint32_t kCfgRvas[7] = { 0x3164b20_rva, 0x3164b30_rva, 0x3164b40_rva, 0x3164b50_rva, 0x3164b60_rva, 0x3164b70_rva, 0x3164b80_rva };
std::mutex g_ImpMx; std::vector<void*> g_ImpQ; std::unordered_map<void*, uint64_t> g_ImpLast;
uint32_t g_ImpTx = 0, g_ImpRx = 0, g_ImpEmit = 0, g_ImpFail = 0, g_ImpSeq = 0;
using EmitFn = void*(*)(void*, void*, void*); using DtorFn = void(*)(void*);
EmitFn g_Emit = nullptr; DtorFn g_ArrDtor = nullptr; bool g_EmitTried = false;
bool CodeMatches(uint32_t rva, const uint8_t* ex, size_t n) {
    const uint8_t* p = (const uint8_t*)GetModuleHandleA(nullptr) + rva; bool ok = false;
    __try { ok = std::memcmp(p, ex, n) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return ok;
}
bool EmitItemSound(const ZEntityRef& item, const ZEntityRef& thrower, const float pos[3]) {
    if (!g_EmitTried) {
        g_EmitTried = true;
        const uint8_t* b = (const uint8_t*)GetModuleHandleA(nullptr);
        if (CodeMatches(kEmitRva, kEmitPrologue, sizeof kEmitPrologue) && CodeMatches(kArrDtorRva, kArrDtorPrologue, sizeof kArrDtorPrologue)) { g_Emit = (EmitFn)(b + kEmitRva); g_ArrDtor = (DtorFn)(b + kArrDtorRva); }
        FileLog("[GL-ITEM] AI sound emit exe+0x%X / array dtor exe+0x%X %s", kEmitRva, kArrDtorRva, g_Emit ? "verified" : "prologue MISMATCH -> impact sounds unavailable");
    }
    if (!g_Emit) return false;
    __try {
        const uint8_t* b = (const uint8_t*)GetModuleHandleA(nullptr);
        for (uint32_t off : kCfgRvas) if (!*(void* const*)(b + off)) return false;
        const uint8_t* cfg = *(const uint8_t* const*)(b + kCfgRvas[4]);
        void* producer = *(void* const*)(cfg + 0x20); if (!producer) return false;
        uint64_t ev[10] = {};
        std::memcpy(&ev[0], &item, 8); std::memcpy(&ev[6], &item, 8); std::memcpy(&ev[7], &thrower, 8);
        float* f = (float*)((uint8_t*)ev + 0x10); f[0] = pos[0]; f[1] = pos[1]; f[2] = pos[2]; f[3] = 1.0f;
        *(float*)((uint8_t*)ev + 0x40) = 1.0f; *(float*)((uint8_t*)ev + 0x44) = 1.0f;
        uint64_t out[3] = { 0, 0, 0x4000000000000000ull };
        g_Emit(producer, out, ev);
        g_ArrDtor(out);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void DrainImpacts(uint64_t now, const ItemSendFn& send) {
    std::vector<void*> q; { std::lock_guard<std::mutex> l(g_ImpMx); q.swap(g_ImpQ); }
    for (void* it : q) {
        ZEntityRef ref; bool ok = false;
        __try { ok = EntityOf(it, ref); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        Pose p; if (!ok || !GetPose(ref, p)) continue;
        ItemImpactPayload pl{}; pl.Key = KeyOf(ref, it); pl.Seq = ++g_ImpSeq; std::memcpy(pl.Pos, p.p, 12);
        if (!pl.Key) continue;
        send(PacketType::ItemImpact, &pl, sizeof pl, true); ++g_ImpTx;
        if (g_ImpTx <= 12) FileLog("[GL-ITEM] tx impact key=%016llx at (%.2f,%.2f,%.2f)", (unsigned long long)pl.Key, p.p[0], p.p[1], p.p[2]);
    }
}
}
void ItemSyncQueueImpact(void* item) {
    if (!g_Active || !item) return;
    const uint64_t now = NowUsLocal();
    if (g_KeyOverride.count(item)) { const auto s = g_Suppress.find(item); if (s != g_Suppress.end() && now < s->second) return; }
    std::lock_guard<std::mutex> l(g_ImpMx);
    uint64_t& last = g_ImpLast[item]; if (now - last < 400000) return; last = now;
    if (g_ImpQ.size() < 32) g_ImpQ.push_back(item);
}
void ItemSyncOnImpact(const uint8_t* body, size_t len) {
    if (!g_Active || len < sizeof(ItemImpactPayload)) return;
    ItemImpactPayload p; std::memcpy(&p, body, sizeof(p)); ++g_ImpRx;
    ZEntityRef hero; if (!HeroRef(hero)) return;
    Local l; const bool have = FindLocal(p.Key, l);
    const bool ok = EmitItemSound(have ? l.ref : hero, hero, p.Pos);
    if (ok) ++g_ImpEmit; else ++g_ImpFail;
    if (g_ImpRx <= 12) FileLog("[GL-ITEM] rx impact key=%016llx at (%.2f,%.2f,%.2f): local copy %s -> AI sound event %s", (unsigned long long)p.Key, p.Pos[0], p.Pos[1], p.Pos[2], have ? "found" : "missing (hero ref used)", ok ? "emitted" : "NOT emitted");
}

void ItemSyncOnClearScene() {
    FuseClear();
    g_Gone.clear(); ImpactAudioClear(); g_Lost.clear(); { std::lock_guard<std::mutex> l(g_DenyMx); g_Deny.clear(); }
    g_Owned.clear(); g_World.clear(); g_Live.clear(); g_Near.clear(); g_Tracks.clear(); g_Drops.clear(); g_Ann.clear(); g_SpawnedAt.clear(); g_Dyn.clear(); g_PosPrev.clear(); g_Suppress.clear();
    g_KeyOverride.clear(); g_ByKey.clear(); g_Hidden.clear(); g_Holder.clear(); g_Quiet.clear(); g_Await.clear(); g_Told.clear(); g_Keys.clear(); g_RxSeq.clear(); g_Pending.clear(); g_Smooth.clear(); g_Stuck.clear(); g_StickTx.clear(); g_StickRx.clear();
    if (g_ClaimTx || g_ClaimRx) FileLog("[GL-ITEM] clear scene: pickup claims sent %u, received %u, conflicts %u, no copy here %u", g_ClaimTx, g_ClaimRx, g_ClaimConflicts, g_ClaimUnres);
    { std::lock_guard<std::mutex> l(g_ClaimMx); g_ClaimIn.clear(); g_OthersIn.clear(); }
    g_MyClaims.clear(); g_PeerClaims.clear(); g_ClaimTx = g_ClaimRx = g_ClaimConflicts = g_ClaimUnres = 0;
    g_Active = g_Primed = false;
}
namespace {
void OthersPickupStep() {
    std::vector<ZEntityRef> in; { std::lock_guard<std::mutex> l(g_ClaimMx); in.swap(g_OthersIn); }
    for (const ZEntityRef& ref : in) {
        void* it = nullptr; __try { it = ref ? ref.QueryInterface<ZHM5Item>() : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { it = nullptr; }
        if (!it || IsMine(it) || HeldSeh(it)) continue;
        const uint64_t key = ItemKey(ref, it); if (!key || g_Hidden.count(key)) continue;
        FileLog("[GL-ITEM] key=%016llx goes straight into the other player's pocket: not left lying here", (unsigned long long)key);
        Hide(key, Local{ ref, it });
    }
}
}
void ItemSyncOthersPickup(const ZEntityRef& item) { std::lock_guard<std::mutex> l(g_ClaimMx); if (g_OthersIn.size() < 32) g_OthersIn.push_back(item); }
void ItemSyncQueueLocalPickup(const ZEntityRef& subaction, bool started) {
    std::lock_guard<std::mutex> l(g_ClaimMx); if (g_ClaimIn.size() < 32) g_ClaimIn.push_back(ClaimIn{ subaction, started });
}
void ItemSyncOnClaim(const uint8_t* body, size_t len) {
    if (!g_Active || !g_Primed || len < sizeof(ItemClaimPayload)) return;
    ItemClaimPayload p; std::memcpy(&p, body, sizeof(p)); ++g_ClaimRx;
    if (!FreshSeq(p.Key, p.Seq)) return;
    const uint64_t now = NowUsLocal();
    if (p.Kind == 0) {
        if (Local given; FindLocal(p.Key, given)) g_Lost.erase(given.it);
        const auto pc = g_PeerClaims.find(p.Key); if (pc == g_PeerClaims.end()) return;
        bool ok = true; if (!g_Hidden.count(p.Key) && g_Live.count(pc->second.it) && !IsMine(pc->second.it)) ok = SetPickupEnabled(pc->second.ref, true);
        FileLog("[GL-ITEM] the other player stopped picking up key=%016llx: pickup prompt back on here (%s)", (unsigned long long)p.Key, ok ? "set" : "FAILED");
        g_PeerClaims.erase(pc); return;
    }
    Local l; const bool have = FindLocal(p.Key, l, p.HaveRepo ? p.Pos : nullptr);
    if (!have) { ++g_ClaimUnres; FileLog("[GL-ITEM] the other player started picking up key=%016llx: no copy of it here", (unsigned long long)p.Key); return; }
    if (IsMine(l.it) || HeldSeh(l.it) || g_Hidden.count(p.Key)) return;
    const auto mc = g_MyClaims.find(l.it);
    if (mc != g_MyClaims.end() && now - mc->second.atUs < kClaimUs) {
        ++g_ClaimConflicts;
        FileLog("[GL-ITEM] both players reached for key=%016llx (ours began %.0f ms before theirs arrived): %s", (unsigned long long)p.Key, (now - mc->second.atUs) / 1000.0, g_Host ? "ours, this is the host" : "theirs, the host keeps it");
        if (!g_Host) { g_MyClaims.erase(mc); Deny(l.it, now + kClaimUs); g_PeerClaims[p.Key] = PeerClaim{ l.ref, l.it, now + kClaimUs }; }
        return;
    }
    const bool ok = SetPickupEnabled(l.ref, false);
    g_PeerClaims[p.Key] = PeerClaim{ l.ref, l.it, now + kClaimUs };
    FileLog("[GL-ITEM] the other player started picking up key=%016llx: pickup prompt off here (%s)", (unsigned long long)p.Key, ok ? "set" : "FAILED");
}

void ItemSyncSetHost(bool host) { if (host != g_Host) { g_Host = host; g_Keys.clear(); } }
bool InstallPickupGuard() {
    uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr); void** slot = (void**)(b + kPickupVt) + 18; bool ok = false; DWORD old = 0;
    __try { ok = *slot == b + kPickupTake; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (ok) ok = VirtualProtect(slot, 8, PAGE_READWRITE, &old) != 0;
    if (ok) { g_PickupTake = (PickupTakeFn)(b + kPickupTake); InterlockedExchangePointer(slot, (void*)&PickupTakeHook); VirtualProtect(slot, 8, old, &old); }
    FileLog("[GL-ITEM] one winner when both players reach for the same item: %s", ok ? "ready" : "MISMATCH, OFF"); return ok;
}
bool ItemSyncCarried(std::map<std::string, int>& ids) {
    ids.clear(); if (!g_Primed) return false;
    for (const auto& [it, o] : g_Owned) { if (!g_Live.count(it)) continue; ZRepositoryID id; std::memcpy(&id, o.repo, 16); std::string s = id.ToString().c_str(); for (char& c : s) if (c >= 'A' && c <= 'F') c += 32; ++ids[s]; }
    return true;
}
const char* ItemSyncStatus() { return g_Status; }
}
