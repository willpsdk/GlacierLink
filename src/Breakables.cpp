#include "Breakables.h"
#include "GameAddress.h"
#include "EntityKey.h"
#include "FileLog.h"
#include "WeaponReplay.h"
#include <Windows.h>
#include <cmath>
#include <cstddef>
#include <cstring>
#include <deque>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace GL {
namespace {
const uint32_t kAttach = 0x10c3270_rva;
const uint32_t kWork = 0x10ea290_rva;
const uint32_t kQueue = 0x10eb930_rva;
constexpr uint8_t kAttachPro[] = { 0x48, 0x89, 0x5c, 0x24, 0x08 }, kWorkPro[] = { 0x40, 0x53, 0x41, 0x54, 0x41, 0x55, 0x41, 0x57, 0x48, 0x83, 0xec, 0x58 };
constexpr uint8_t kQueuePro[] = { 0x48, 0x89, 0x5c, 0x24, 0x18, 0x55, 0x56, 0x57, 0x48, 0x8d, 0x6c, 0x24, 0xc0 };
constexpr uint32_t kObjQueue = 0x308, kObjShapes = 0x198, kObjEntity = 0x280, kObjBreakAt = 0x100, kObjCrackAt = 0xbc;
constexpr uint32_t kMark = 0x4B4E4C47;
constexpr uint64_t kWaitMs = 250, kSameMs = 400;
enum : uint8_t { kBullet, kBlast, kCollision, kBreakAll, kDetach };

struct Impact {
    uint8_t Type, p0[7]; void* Object; float Pos[4]; float Energy, Radius; uint8_t Forced, p1[3]; uint32_t Mark; void* Shape; void* p2;
    float M[16]; float Vel[4], Spin[4], VelAfter[4], SpinAfter[4]; void* Profile; void* p3;
};
static_assert(sizeof(Impact) == 0xD0 && offsetof(Impact, Energy) == 0x20 && offsetof(Impact, Forced) == 0x28 && offsetof(Impact, Mark) == 0x2C && offsetof(Impact, M) == 0x40 && offsetof(Impact, VelAfter) == 0xA0 && offsetof(Impact, Profile) == 0xC0);

using AttachFn = void(*)(void*, void*); using WorkFn = void(*)(void*); using QueueFn = Impact*(*)(void*, void*, uint8_t);
AttachFn o_Attach = nullptr; WorkFn o_Work = nullptr; QueueFn g_Queue = nullptr;

struct Wait { BreakImpactPayload P; uint64_t AtMs; };
std::mutex g_Mx; std::unordered_map<uint64_t, void*> g_ActOf; std::vector<void*> g_New; std::unordered_map<uint64_t, uint64_t> g_HereMs; std::vector<BreakImpactPayload> g_Out; std::deque<Wait> g_Wait;
bool g_On = false; uint32_t g_Attached = 0, g_NoKey = 0, g_Seq = 0, g_Tx = 0, g_Rx = 0, g_Done = 0, g_Same = 0, g_NoObject = 0, g_Faults = 0;

template <class T> T* Items(uint8_t* a, size_t* n) {
    const uint64_t cap = *(uint64_t*)(a + 0x10); if (cap >> 62 & 1) { *n = cap & 0xff; return (T*)a; }
    T* b = *(T**)a; *n = b ? (*(uint8_t**)(a + 8) - (uint8_t*)b) / sizeof(T) : 0; return b;
}
uint64_t ObjectKey(uint8_t* obj) {
    __try {
        if (!obj) return 0; void* inner = *(void**)(obj + kObjEntity); if (!inner) return 0;
        uint64_t slot = 0; uint64_t* r = (*(uint64_t*(***)(void*, uint64_t*))inner)[5](inner, &slot);
        const uint64_t e = (uintptr_t)r > 0x10000 ? *r : slot; return e < 0x10000 || (e & 7) ? 0 : EntityKey(ZEntityRef((ZEntityType**)e));
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
uint8_t* ObjectOf(void* act) { __try { return act ? *(uint8_t**)((uint8_t*)act + 8) : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }

int ReadImpacts(uint8_t* q, BreakImpactPayload* out, int cap, uint8_t** object) {
    int n = 0; *object = nullptr;
    __try {
        uint8_t* o = *(uint8_t**)(q + 0x10); if (!o) return 0; *object = o;
        size_t c = 0, shapes = 0; const Impact* a = Items<Impact>(q + 0x20, &c); void** s = Items<void*>(o + kObjShapes, &shapes);
        for (size_t i = 0; i < c && n < cap; ++i) {
            const Impact& m = a[i]; if (m.Mark == kMark || !m.Shape || m.Type > kDetach) continue;
            if (m.Type <= kCollision && !m.Forced && m.Energy < *(float*)(o + kObjBreakAt) && !(m.Type == kCollision && m.Energy >= *(float*)(o + kObjCrackAt))) continue;
            size_t k = 0; while (k < shapes && s[k] != m.Shape) ++k; if (k == shapes) continue;
            BreakImpactPayload& p = out[n]; p = {}; p.Type = m.Type; p.Forced = m.Forced; p.Shape = (uint16_t)k; p.Energy = m.Energy; p.Radius = m.Radius;
            const float d[3] = { m.Pos[0] - m.M[12], m.Pos[1] - m.M[13], m.Pos[2] - m.M[14] }; bool ok = std::isfinite(m.Energy);
            for (int r = 0; r < 3; ++r) {
                const float* x = m.M + r * 4; const float l = x[0] * x[0] + x[1] * x[1] + x[2] * x[2]; p.Pos[r] = l > 1e-8f ? (d[0] * x[0] + d[1] * x[1] + d[2] * x[2]) / l : 0.f;
                p.Push[r] = m.VelAfter[r] - m.Vel[r]; p.Turn[r] = m.SpinAfter[r] - m.Spin[r]; ok = ok && std::isfinite(p.Pos[r] + p.Push[r] + p.Turn[r]);
            }
            if (m.Type > kCollision) for (int r = 0; r < 3; ++r) p.Push[r] = p.Turn[r] = 0.f;
            n += ok;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
    return n;
}
int Queue(uint8_t* o, const BreakImpactPayload& p) {
    __try {
        uint8_t* q = o + kObjQueue; if (*(uint8_t**)(q + 0x10) != o) return 0;
        size_t shapes = 0; void** s = Items<void*>(o + kObjShapes, &shapes); if (p.Shape >= shapes || !s[p.Shape]) return 0;
        Impact* m = g_Queue(q, s[p.Shape], p.Type); if (!m) return 0;
        m->Mark = kMark; m->Forced = p.Forced; m->Energy = p.Energy; m->Radius = p.Radius;
        for (int r = 0; r < 3; ++r) { m->Pos[r] = m->M[12 + r] + m->M[r] * p.Pos[0] + m->M[4 + r] * p.Pos[1] + m->M[8 + r] * p.Pos[2]; m->VelAfter[r] = m->Vel[r] + p.Push[r]; m->SpinAfter[r] = m->Spin[r] + p.Turn[r]; }
        m->Pos[3] = 1.f; return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

void H_Attach(void* act, void* obj) { o_Attach(act, obj); std::lock_guard l(g_Mx); g_New.push_back(act); ++g_Attached; }
void NameNew() {
    std::vector<void*> fresh; { std::lock_guard l(g_Mx); fresh.swap(g_New); } if (fresh.empty()) return;
    std::vector<std::pair<uint64_t, void*>> named; for (void* a : fresh) named.push_back({ ObjectKey(ObjectOf(a)), a });
    std::lock_guard l(g_Mx); for (auto& [key, a] : named) { if (key) g_ActOf[key] = a; else ++g_NoKey; }
    static int s_N = 0; if (s_N++ < 20) FileLog("[GL-BREAK] %zu objects set up, %zu known by name, %u without one", named.size(), g_ActOf.size(), g_NoKey);
}
void H_Work(void* q) {
    BreakImpactPayload p[24]; uint8_t* o = nullptr; const int n = g_On ? ReadImpacts((uint8_t*)q, p, 24, &o) : 0;
    o_Work(q);
    if (n < 0) { std::lock_guard l(g_Mx); if (++g_Faults <= 3) FileLog("[GL-BREAK] the impacts of a breakable object could not be read"); return; }
    if (!n) return;
    const uint64_t key = ObjectKey(o); std::lock_guard l(g_Mx);
    if (!key) { ++g_NoObject; return; }
    g_HereMs[key] = GetTickCount64();
    for (int i = 0; i < n && g_Out.size() < 2048; ++i) { p[i].Key = key; p[i].Seq = ++g_Seq; g_Out.push_back(p[i]); }
}
const char* Name(uint8_t t) { static const char* n[] = { "bullet", "blast", "collision", "break all", "detach" }; return t < 5 ? n[t] : "?"; }
}

bool InstallBreakables() {
    uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr);
    if (std::memcmp(b + kQueue, kQueuePro, sizeof kQueuePro)) { FileLog("[GL-BREAK] exe+0x%X differs: breakable objects are not shared", kQueue); return false; }
    g_Queue = (QueueFn)(b + kQueue);
    o_Attach = (AttachFn)InstallNearHook(kAttach, kAttachPro, sizeof kAttachPro, (void*)&H_Attach);
    if (o_Attach) o_Work = (WorkFn)InstallNearHook(kWork, kWorkPro, sizeof kWorkPro, (void*)&H_Work);
    FileLog("[GL-BREAK] breakable objects: %s", o_Attach && o_Work ? "impacts are shared" : "hook MISMATCH, not shared"); return o_Attach && o_Work;
}

void BreakablesTick(bool active, uint64_t nowMs, const ItemSendFn& send) {
    std::vector<BreakImpactPayload> out; std::vector<Wait> due;
    {
        std::lock_guard l(g_Mx); g_On = active && o_Work; if (!g_On) { g_Out.clear(); return; }
    }
    NameNew();
    {
        std::lock_guard l(g_Mx);
        out.swap(g_Out); g_Tx += (uint32_t)out.size();
        while (!g_Wait.empty() && nowMs - g_Wait.front().AtMs >= kWaitMs) { due.push_back(g_Wait.front()); g_Wait.pop_front(); }
    }
    for (const BreakImpactPayload& p : out) {
        send(PacketType::BreakImpact, &p, sizeof p, true);
        static int s_N = 0; if (s_N++ < 60) FileLog("[GL-BREAK] %016llx broke here: %s, part %u, energy %.2f%s", (unsigned long long)p.Key, Name(p.Type), p.Shape, p.Energy, p.Forced ? ", forced" : "");
    }
    for (const Wait& w : due) {
        void* act = nullptr; bool same = false;
        { std::lock_guard l(g_Mx); if (auto it = g_ActOf.find(w.P.Key); it != g_ActOf.end()) act = it->second; if (auto it = g_HereMs.find(w.P.Key); it != g_HereMs.end()) same = it->second + kSameMs >= w.AtMs; if (same) ++g_Same; }
        if (same) continue;
        uint8_t* o = ObjectOf(act); const bool right = o && ObjectKey(o) == w.P.Key; const int r = right ? Queue(o, w.P) : 0;
        { std::lock_guard l(g_Mx); if (r > 0) ++g_Done; else if (r < 0) ++g_Faults; else ++g_NoObject; }
        static int s_N = 0; if (s_N++ < 60) FileLog("[GL-BREAK] the other game broke %016llx (%s, part %u, energy %.2f): %s", (unsigned long long)w.P.Key, Name(w.P.Type), w.P.Shape, w.P.Energy,
            r > 0 ? "broken here too" : r < 0 ? "FAULT" : !act ? "no such object here" : !right ? "that object is gone here" : "it has no such part here");
    }
}
void BreakablesOnPacket(const uint8_t* body, size_t len) {
    if (len < sizeof(BreakImpactPayload)) return;
    Wait w{}; std::memcpy(&w.P, body, sizeof w.P); w.AtMs = GetTickCount64(); if (w.P.Type > kDetach) return;
    std::lock_guard l(g_Mx); ++g_Rx; g_Wait.push_back(w);
}
void BreakablesOnClearScene() {
    std::lock_guard l(g_Mx);
    FileLog("[GL-BREAK] clear scene: %u breakable objects set up, %zu known by name; impacts sent %u, received %u (broken here %u, happened here anyway %u, no match %u), faults %u", g_Attached, g_ActOf.size(), g_Tx, g_Rx, g_Done, g_Same, g_NoObject, g_Faults);
    g_ActOf.clear(); g_New.clear(); g_HereMs.clear(); g_Out.clear(); g_Wait.clear(); g_On = false; g_Attached = g_NoKey = 0;
}
}
