#include "NpcPose.h"
#include "GameAddress.h"
#include "NpcPoseLogic.h"
#include "NpcDirector.h"
#include "NpcFallLogic.h"
#include "Link.h"
#include "WeaponReplay.h"
#include "FileLog.h"
#include "Perf.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <unordered_set>
namespace GL {
namespace {
using namespace Pose;
const uint32_t kEval = 0x11caee0_rva, kDrive = 0x71abf0_rva, kRequest = 0x11cc750_rva, kBounds = 0xe73fc0_rva, kManager = 0x36d08e0_rva;
const uint32_t kRender = 0x3981b88_rva, kGameTime = 0x3c28d08_rva;
constexpr size_t kEye = 0xea690, kZoom = 0xea6a0;
const uint32_t kLinkedVt = 0x1f5db58_rva, kProxyVt = 0x1f61f08_rva;
constexpr int kMaxBone = 400; constexpr uint32_t kPoseHead = 60;
#ifndef GL_EXE_BASE
#define GL_EXE_BASE GetModuleHandleA(nullptr)
#endif
uint8_t* Exe() { static uint8_t* b = (uint8_t*)GL_EXE_BASE; return b; }
double NowMs() { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return c.QuadPart * 1000.0 / f.QuadPart; }

enum Stop : uint8_t { kFine, kNotHere, kNoMesh, kOtherMesh, kNoPose, kNoSkeleton, kNeverRun, kUnchecked, kSwitchedOff, kOdd, kFaulted, kStops };
const char* const kStopName[kStops] = { "fine", "NPC not found here", "no body mesh", "unknown mesh class", "mesh has no pose yet", "skeleton unreadable",
    "the game never worked out its pose", "bone check not passed yet", "bone check failed", "values out of range", "access fault" };
struct Skeleton : Shape { bool ok = false; };
struct Watch { Bone clip; bool haveClip = false, clipTold = false;
    uint8_t why = 0; uint64_t until[kReasons] = {}; uint16_t every[kReasons] = {}; float off[kReasons] = {}; uint32_t gap = 33;
    uint8_t* mesh = nullptr; uint8_t* own = nullptr; Skeleton sk; Frame cap; bool fresh = false, asked = false; double turn = 0, since = 0; uint32_t sent = 0, bytes = 0, got = 0, size = 300; Keys keys; V was{ 0, 0, 0 }; double wasMs = 0; Pace pace;
    std::atomic<uint8_t> stop{kNeverRun};
};
struct Parts { uint32_t seq = 0, hash = 0; double ms = 0; uint16_t gap = 33, from = 0; uint8_t n = 0, got = 0, why = 0, flags = 0; std::vector<std::vector<uint8_t>> p; };
struct Show {
    uint8_t why = 0, flags = 0; uint8_t* mesh = nullptr; uint8_t* own = nullptr; Skeleton sk; Player pl; Parts in; float w = 0, up = 150; Bone entity{}; bool haveEntity = false, ready = false;
    std::atomic<bool> placed{false}; Mix mix; Pace pace; double seen = -1e9; uint32_t gap = 33; Slide slide; V off{ 0, 0, 0 };
    uint32_t lastSeq = 0, frames = 0, bad = 0, parts = 0; std::atomic<uint32_t> set{0}, kept{0}; double since = 0, rxMs = 0;
    const char* stop = "no whole pose arrived"; bool ever = false; Known known; uint32_t knownHash = 0;
    const float* markAt = nullptr; int markBone[4] = {}; float mark[4][7] = {};
    const uint8_t* limbs = nullptr; V speed{ 0, 0, 0 }; double shownMs = -1e9, downMs = 0; std::vector<float> fell; double fellMs = 0; std::atomic<uint32_t> led{0};
};
struct Check { uint32_t asked = 0, done = 0, read = 0, poses = 0, bytes = 0, stops[kStops] = {}; float worst = 0, slack = 0; } g_Check;
SRWLOCK g_Lock = SRWLOCK_INIT;
std::unordered_map<uint64_t, std::unique_ptr<Watch>> g_W;
std::unordered_map<uint64_t, std::unique_ptr<Show>> g_S;
constexpr size_t kMaxShown = 512;
bool g_Dirty = true;
std::unordered_map<void*, Watch*> g_WByMesh;
std::unordered_map<void*, Show*> g_SByMesh;
std::atomic<int> g_Busy{0}, g_Conv{0};
std::atomic<uint32_t> g_Faults{0}, g_Tries{0};
std::mutex g_RxMu; std::vector<std::vector<uint8_t>> g_Rx; Clock g_Clock; Unwrap g_Unwrap; FrameClock g_Frames; std::atomic<double> g_Stamp{ 0 };
int64_t GameTicks() { __try { return *(const int64_t*)(Exe() + kGameTime); } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return 0; } }
using EvalFn = uint64_t(*)(uint8_t*, void*, void*, void*);
EvalFn o_Eval = nullptr; int g_Ready = -1;

Bone Get(const float* s, bool flip) { return { flip ? Q{ -s[0], -s[1], -s[2], s[3] } : Q{ s[0], s[1], s[2], s[3] }, { s[4], s[5], s[6] } }; }
void Put(float* s, const Bone& b, bool flip) { const float k = flip ? -1.f : 1.f; s[0] = b.q.x * k; s[1] = b.q.y * k; s[2] = b.q.z * k; s[3] = b.q.w; s[4] = b.p.x; s[5] = b.p.y; s[6] = b.p.z; }
Bone Entity(const uint8_t* m) { const float* f = (const float*)(m + 0x20); return { FromAxes(f), { f[9], f[10], f[11] } }; }

void Learn(uint8_t* mesh, const float* loc, const int32_t* par, int n) {
    const uint32_t tries = ++g_Tries;
    if (tries > 400) { if (tries == 401) { g_Conv = 2; FileLog("[GL-POSE] bone maths does not match the game's: pose copying OFF"); } return; }
    const uint64_t fn = (*(uint64_t**)mesh)[0x3f0 / 8], base = (uint64_t)Exe(); if (fn < base || fn > base + 0x2000000) { if (tries <= 3) FileLog("[GL-POSE] bone check: no bone function on this mesh"); return; }
    for (int i = 0; i < n; ++i) if (par[i] >= n || par[i] < -1) { if (tries <= 3) FileLog("[GL-POSE] bone check: bone %d of %d has parent %d", i, n, par[i]); return; }
    const Bone e = Entity(mesh); float worst[2] = {}; std::vector<Bone> l((size_t)n);
    for (int way = 0; way < 2; ++way) {
        for (int i = 0; i < n; ++i) l[i] = Get(loc + i * 8, way == 1);
        for (int k = 0; k < 12; ++k) {
            const int i = (n - 1) * k / 11; alignas(16) float t[16] = {};
            ((void*(*)(void*, float*, int))fn)(mesh, t, i);
            const float d = Len(World(e, l.data(), par, i).p - V{ t[9], t[10], t[11] });
            worst[way] = std::isfinite(d) ? std::max(worst[way], d) : 1e9f;
        }
    }
    const int good = worst[0] < worst[1] ? 0 : 1;
    if (worst[good] > 0.02f || worst[1 - good] < 0.05f) { if (tries <= 3) FileLog("[GL-POSE] bone check undecided: %.3f m / %.3f m off", worst[0], worst[1]); return; }
    int un = 0; if (g_Conv.compare_exchange_strong(un, good ? -1 : 1)) FileLog("[GL-POSE] bone maths matches the game's (%.4f m off, the other way round %.2f m), %d bones", worst[good], worst[1 - good], n);
}
bool ReadSkeleton(const uint8_t* mesh, Skeleton& sk) {
    const int conv = g_Conv; if (conv != 1 && conv != -1) return false;
    const uint8_t* pose = *(uint8_t* const*)(mesh + 0x228); const uint8_t* s = *(uint8_t* const*)(mesh + 0x238); if (!pose || !s) return false;
    const int n = *(const int*)(pose + 0x10); const int32_t* par = *(const int32_t* const*)(s + 0x78); const float* bind = *(const float* const*)(s + 0xa8);
    if (n <= 0 || n > kMaxBone || !par || !bind) return false;
    sk.parent.assign(par, par + n); sk.bind.resize((size_t)n);
    for (int i = 0; i < n; ++i) { if (par[i] >= n || par[i] < -1) return false; sk.bind[i] = Get(bind + i * 8, conv < 0); if (!Sane(sk.bind[i], 100.f)) return false; }
    Describe(sk); sk.ok = true; return true;
}
bool SafeSkeleton(const uint8_t* mesh, Skeleton& sk) { __try { return ReadSkeleton(mesh, sk); } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return false; } }

void Capture(uint8_t* mesh, const float* loc, int n, Watch& w) {
    if (!w.sk.ok || (int)w.sk.parent.size() != n || !w.asked) return;
    const bool flip = g_Conv < 0; Bone e = Entity(mesh); w.cap.b.resize((size_t)n);
    if (w.haveClip) for (int i = 0; i < n; ++i) if (w.sk.parent[i] < 0) {
        const V root = Get(loc + i * 8, flip).p; const bool lead = ClipLeads(root, e, w.clip);
        if (!w.clipTold) { w.clipTold = true; const V a = Under(e, { { 0, 0, 0, 1 }, root }).p; FileLog("[GL-POSE] lifted body: it stands at (%.2f,%.2f,%.2f), its clip runs at (%.2f,%.2f,%.2f), root bone %.2f m from it, drawn at (%.2f,%.2f,%.2f) -> placed by %s", e.p.x, e.p.y, e.p.z, w.clip.p.x, w.clip.p.y, w.clip.p.z, Len(root), a.x, a.y, a.z, lead ? "the clip" : "the body"); }
        if (lead) e = w.clip; break;
    }
    for (int i = 0; i < n; ++i) { const Bone b = Get(loc + i * 8, flip); if (!Sane(b, 100.f)) { w.stop = kOdd; return; } w.cap.b[i] = w.sk.parent[i] < 0 ? Under(e, b) : b; }
    w.stop = kFine; w.cap.entity = w.own && w.own != mesh ? Entity(w.own) : e; w.cap.ms = g_Stamp.load(std::memory_order_relaxed); w.asked = false; w.fresh = true;
}
void Overwrite(uint8_t* mesh, uint8_t* pose, float* loc, int n, Show& s) {
    if (s.w <= 0.f || !s.sk.ok || (int)s.sk.parent.size() != n) return;
    if (!s.mix.n) return;
    const bool flip = g_Conv < 0; Bone e = Entity(mesh); if (s.placed && s.own == mesh) { e = Place(s.mix); e.p = e.p + s.off; } const float k = s.w * s.w * (3 - 2 * s.w);
    for (int i = 0; i < n; ++i) {
        Bone want = Limb(s.mix, (size_t)i); if (s.sk.parent[i] < 0) { want.p = want.p + s.off; want = Relative(e, want); }
        if (s.w < 1.f) want = Blend(Get(loc + i * 8, flip), want, k);
        Put(loc + i * 8, want, flip);
    }
    uint8_t* sk = *(uint8_t**)(mesh + 0x238);
    ((void(*)(void*, void*, uint64_t))(Exe() + kBounds))(pose, sk + 0x70, *(uint64_t*)(sk + 0x20));
    for (int k = 0; k < 4; ++k) { s.markBone[k] = (n - 1) * k / 3; std::memcpy(s.mark[k], loc + s.markBone[k] * 8, 28); }
    s.markAt = loc; s.set.fetch_add(1, std::memory_order_relaxed);
}
void Before(uint8_t* mesh) {
    __try {
        const auto it = g_SByMesh.find(mesh); if (it == g_SByMesh.end() || !it->second->markAt) return;
        Show& s = *it->second; const uint8_t* pose = *(uint8_t* const*)(mesh + 0x228); const float* loc = pose ? *(const float* const*)(pose + 8) : nullptr; bool same = loc == s.markAt;
        for (int k = 0; k < 4 && same; ++k) same = !std::memcmp(s.mark[k], loc + s.markBone[k] * 8, 28);
        s.markAt = nullptr; if (same) s.kept.fetch_add(1, std::memory_order_relaxed);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; }
}
void After(uint8_t* mesh) {
    __try {
        const auto w = g_WByMesh.find(mesh); const auto s = g_SByMesh.find(mesh); if (w == g_WByMesh.end() && s == g_SByMesh.end()) return;
        uint8_t* pose = *(uint8_t**)(mesh + 0x228); uint8_t* sk = *(uint8_t**)(mesh + 0x238); if (!pose || !sk) return;
        float* loc = *(float**)(pose + 8); const int n = *(int*)(pose + 0x10); const int32_t* par = *(int32_t**)(sk + 0x78); if (!loc || !par || n <= 0 || n > kMaxBone) return;
        if (g_Conv == 0) { if (w != g_WByMesh.end()) w->second->stop = kUnchecked; Learn(mesh, loc, par, n); return; }
        if (g_Conv == 2) { if (w != g_WByMesh.end()) w->second->stop = kSwitchedOff; return; }
        if (w != g_WByMesh.end()) Capture(mesh, loc, n, *w->second);
        if (s != g_SByMesh.end()) Overwrite(mesh, pose, loc, n, *s->second);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; }
}
using DriveFn = void(*)(uint8_t*, void*, uint8_t*, void*); DriveFn o_Drive = nullptr; thread_local uint8_t* t_Mesh = nullptr;
void LeadFall(uint8_t* mesh, uint8_t* pose) {
    __try {
        const auto it = g_SByMesh.find(mesh); if (it == g_SByMesh.end()) return; Show& s = *it->second; if (s.fell.empty()) return;
        const float k = Fall::OwnPose(NowMs() - s.fellMs); if (k >= 1.f || !pose) return;
        float* loc = *(float**)(pose + 8); const int n = *(const int*)(pose + 0x10); if (!loc || (size_t)n * 8 != s.fell.size()) return;
        for (int i = 0; i < n; ++i) Put(loc + i * 8, Blend(Get(s.fell.data() + i * 8, false), Get(loc + i * 8, false), k), false);
        s.led.fetch_add(1, std::memory_order_relaxed);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; }
}
void H_Drive(uint8_t* a, void* sk, uint8_t* pose, void* m) {
    if (t_Mesh && g_Busy.load(std::memory_order_acquire) && g_Faults < 50) { AcquireSRWLockShared(&g_Lock); LeadFall(t_Mesh, pose); ReleaseSRWLockShared(&g_Lock); }
    o_Drive(a, sk, pose, m);
}
bool KeepFall(Show& s, double now) {
    __try {
        const uint8_t* pose = s.mesh ? *(uint8_t* const*)(s.mesh + 0x228) : nullptr; const float* loc = pose ? *(const float* const*)(pose + 8) : nullptr; const int n = pose ? *(const int*)(pose + 0x10) : 0;
        if (!loc || n <= 0 || n > kMaxBone || !s.sk.ok || (int)s.sk.parent.size() != n) return false;
        s.fell.resize((size_t)n * 8); std::memcpy(s.fell.data(), loc, (size_t)n * 32); s.fellMs = now; s.led = 0; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; s.fell.clear(); return false; }
}
uint64_t H_Eval(uint8_t* mesh, void* b, void* c, void* d) {
    const bool on = g_Busy.load(std::memory_order_acquire) && g_Faults < 50;
    if (on) { AcquireSRWLockShared(&g_Lock); Before(mesh); ReleaseSRWLockShared(&g_Lock); }
    uint8_t* const outer = t_Mesh; t_Mesh = mesh; const uint64_t r = o_Eval(mesh, b, c, d); t_Mesh = outer;
    if ((uint8_t)r && on) { Perf::Scope perf(Perf::PoseWork); AcquireSRWLockShared(&g_Lock); After(mesh); ReleaseSRWLockShared(&g_Lock); }
    return r;
}
bool Ready() {
    if (g_Ready >= 0) return g_Ready == 1;
    static const uint8_t ev[] = { 0x48,0x89,0x6c,0x24,0x18,0x56,0x57,0x41,0x56,0x48,0x81,0xec,0x90,0x00,0x00,0x00 }, rq[] = { 0x48,0x83,0xec,0x28,0x48,0x83,0xb9,0x20,0x02,0x00,0x00,0x00 },
                         bo[] = { 0x40,0x53,0x48,0x83,0xec,0x50,0x8b,0x41,0x10,0x48,0x8b,0xd9 };
    g_Ready = 0;
    if (!std::memcmp(Exe() + kRequest, rq, sizeof rq) && !std::memcmp(Exe() + kBounds, bo, sizeof bo) && !std::memcmp(Exe() + kEval, ev, sizeof ev)) {
        o_Eval = (EvalFn)InstallNearHook(kEval, ev, (int)sizeof ev, (void*)&H_Eval); g_Ready = o_Eval ? 1 : 0; }
    if (g_Ready) { static const uint8_t dr[] = { 0x40,0x55,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0x80,0x00,0x00,0x00 }; o_Drive = (DriveFn)InstallNearHook(kDrive, dr, (int)sizeof dr, (void*)&H_Drive); }
    FileLog("[GL-POSE] pose copying: %s, falls start from the pose that was shown: %s", g_Ready ? "ready" : "byte mismatch, OFF", o_Drive ? "ready" : "OFF"); return g_Ready == 1;
}
uint8_t* MeshOf(void* actor, uint8_t& stop, uint8_t*& own, bool linked = false) {
    __try { own = nullptr;
        if (!actor) { stop = kNotHere; return nullptr; }
        uint8_t* m = linked ? (uint8_t*)actor : *(uint8_t**)((uint8_t*)actor + 0xd0); if (!m) { stop = kNoMesh; return nullptr; }
        const uint64_t vt = *(uint64_t*)m - (uint64_t)Exe(); own = m;
        if (vt == kProxyVt) { if (uint8_t* master = *(uint8_t**)(m + 0x328)) m = master; }
        else if (vt != kLinkedVt) { static int n = 0; if (n++ < 5) FileLog("[GL-POSE] body mesh of an unknown class: vtable exe+0x%llX", (unsigned long long)vt); stop = kOtherMesh; return nullptr; }
        if (!(m[0x314] & 1) || !*(uint8_t**)(m + 0x228)) { stop = kNoPose; return nullptr; }
        if (!*(uint8_t**)(m + 0x238)) { stop = kNoSkeleton; return nullptr; }
        stop = kFine; return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; stop = kFaulted; return nullptr; }
}
const uint8_t* LimbsOf(const void* actor) { if (!actor) return nullptr; __try { return *(const uint8_t* const*)((const uint8_t*)actor + 0x68); } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return nullptr; } }
bool Limp(const uint8_t* limbs) { if (!limbs) return false; __try { const uint8_t* r = *(const uint8_t* const*)(limbs + 0xa8); return r && r[0x30]; } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return false; } }
bool Force(uint8_t* mesh) {
    __try {
        const int i = *(int*)(mesh + 0x30c); if (i < 0 || i >= 20000) return false;
        uint8_t* e = Exe() + kManager + (size_t)i * 0x30; if (*(uint8_t**)(e + 8) != mesh) return false;
        ((void(*)(void*))(Exe() + kRequest))(mesh); e[0x34] |= 4; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return false; }
}
void Ask(uint8_t* mesh) { __try { ((void(*)(void*))(Exe() + kRequest))(mesh); } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; } }
bool Drawn(const uint8_t* mesh) {
    __try {
        const uint8_t* r = *(uint8_t* const*)(Exe() + kRender); if (!r) return true;
        const uint64_t* top = *(const uint64_t* const*)(r + 0xa78); const uint64_t* low = *(const uint64_t* const*)(r + 0xa80); const uint32_t n = *(const uint32_t*)(r + 0xa88), i = *(const uint32_t*)(mesh + 0xc8);
        return !top || !low || (i < n && (top[i >> 13] >> (i >> 7 & 63) & 1) && (low[i >> 6] >> (i & 63) & 1));
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return true; }
}
bool Camera(float eye[3], float& zoom) {
    __try { const uint8_t* m = Exe() + kManager; std::memcpy(eye, m + kEye, 12); zoom = *(const float*)(m + kZoom); return std::isfinite(eye[0] + eye[1] + eye[2] + zoom) && std::fabs(eye[0]) + std::fabs(eye[1]) > 0.01f && zoom > 0.05f && zoom < 200.f; }
    __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return false; }
}
bool PlaceOf(const uint8_t* m, V& p) { __try { const float* f = (const float*)(m + 0x20); p = { f[9], f[10], f[11] }; return std::isfinite(p.x + p.y + p.z); } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return false; } }
float EntityGap(const uint8_t* m, V p) { __try { const float* f = (const float*)(m + 0x20); return Len(V{ f[9], f[10], f[11] } - p); } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return 0; } }
const char* WhyName(uint8_t w) { return w == kNear ? "near" : w == kFall ? "fall" : w == kTouched ? "touched by a player" : "-"; }
void Reindex() {
    if (!g_Dirty) return;
    g_Dirty = false; g_WByMesh.clear(); g_SByMesh.clear();
    for (auto& [k, w] : g_W) if (w->mesh) g_WByMesh[w->mesh] = w.get();
    for (auto& [k, s] : g_S) if (s->mesh) g_SByMesh[s->mesh] = s.get();
    g_Busy.store((int)(g_WByMesh.size() + g_SByMesh.size()), std::memory_order_release);
}
constexpr uint32_t Short(uint64_t key) { return (uint32_t)(key ^ key >> 32); }
constexpr double kStillSeenMs = 1200;
struct Told { uint16_t id; double ms; }; std::vector<Told> g_Got, g_Lost; uint32_t g_LostN = 0; bool g_GotNew = false;
struct Peer { std::unordered_set<uint32_t> sees; float eye[3] = {}, zoom = 1; double ms = -1e9; uint32_t seq = 0; std::atomic<uint32_t> news{ 0 }; } g_Peer;
std::mutex g_SeenMu; std::vector<uint8_t> g_SeenRx; std::atomic<float> g_PingRx{ 0 }; std::atomic<uint32_t> g_PingN{ 0 }; Traffic g_Traffic;
bool PeerTells(double now) { return now - g_Peer.ms < 3000; }
void TakeSeen(double now) {
    std::vector<uint8_t> d; { std::lock_guard<std::mutex> l(g_SeenMu); d.swap(g_SeenRx); }
    NpcSeenHeader h; if (d.size() < sizeof h) return; std::memcpy(&h, d.data(), sizeof h); if (d.size() != sizeof h + h.Count * 4ull + (h.Got + h.Lost) * 2ull || !std::isfinite(h.Eye[0] + h.Eye[1] + h.Eye[2] + h.Zoom)) return;
    if (PeerTells(now) && (int32_t)(h.Seq - g_Peer.seq) <= 0) return;
    std::unordered_set<uint32_t> s; bool more = !PeerTells(now); for (uint32_t i = 0, k; i < h.Count; ++i) { std::memcpy(&k, d.data() + sizeof h + i * 4ull, 4); s.insert(k); more |= !g_Peer.sees.count(k); }
    g_Peer.sees.swap(s); std::memcpy(g_Peer.eye, h.Eye, 12); g_Peer.zoom = h.Zoom; g_Peer.ms = now; g_Peer.seq = h.Seq; if (more) ++g_Peer.news;
    std::unordered_set<uint16_t> got, lost; const uint8_t* p = d.data() + sizeof h + h.Count * 4ull; for (int i = 0; i < h.Got + h.Lost; ++i, p += 2) { uint16_t id; std::memcpy(&id, p, 2); (i < h.Got ? got : lost).insert(id); }
    if (!got.empty() || !lost.empty()) for (auto& [k, w] : g_W) { Keys& y = w->keys; if (y.next.id && got.count(y.next.id)) y.Got(y.next.id); if (y.use.id && lost.count(y.use.id)) y.Lost(y.use.id); }
}
void TellSeen(const PoseSendFn& send, double now) {
    static double last = 0; static std::unordered_set<uint32_t> told; static uint32_t seq = 0; if (g_S.empty() || now - last < 50) return;
    if (!seq) seq = (uint32_t)((uint64_t)now | 1);
    std::vector<uint32_t> ids; bool more = false; for (auto& [k, s] : g_S) if (now - s->seen < kStillSeenMs) { ids.push_back(Short(k)); more |= !told.count(ids.back()); }
    if (!more && now - last < (g_GotNew ? 100 : 250)) return; last = now; told = { ids.begin(), ids.end() }; g_GotNew = false;
    for (auto* v : { &g_Got, &g_Lost }) { std::erase_if(*v, [&](const Told& t) { return now - t.ms > 600; }); if (v->size() > 255) v->erase(v->begin(), v->end() - 255); }
    NpcSeenHeader h{}; h.Seq = ++seq; if (!Camera(h.Eye, h.Zoom)) return; h.Got = (uint8_t)std::min<size_t>(g_Got.size(), 160); h.Lost = (uint8_t)std::min<size_t>(g_Lost.size(), 60); const size_t told2 = (h.Got + h.Lost) * 2ull; h.Count = (uint16_t)std::min(ids.size(), (Link::kMaxLoose - sizeof h - told2) / 4);
    std::vector<uint8_t> d(sizeof h + h.Count * 4ull + told2); std::memcpy(d.data(), &h, sizeof h); std::memcpy(d.data() + sizeof h, ids.data(), h.Count * 4ull); uint8_t* p = d.data() + sizeof h + h.Count * 4ull;
    for (size_t i = g_Got.size() - h.Got; i < g_Got.size(); ++i, p += 2) std::memcpy(p, &g_Got[i].id, 2); for (size_t i = g_Lost.size() - h.Lost; i < g_Lost.size(); ++i, p += 2) std::memcpy(p, &g_Lost[i].id, 2);
    send(PacketType::NpcSeen, d.data(), d.size(), false);
}
void Use(uint64_t key, Show& s, const Parts& in, bool newest, double now) {
    if (newest) { s.lastSeq = in.seq; s.why = in.why; } if (!s.sk.ok) { s.stop = "its skeleton is not known here yet"; return; }
    if (in.hash != s.sk.hash) { s.stop = "another skeleton here"; if (s.bad++ == 0) FileLog("[GL-POSE] %016llx has another skeleton here: its pose cannot be shown", (unsigned long long)key); return; }
    std::vector<uint8_t> all; for (auto& p : in.p) all.insert(all.end(), p.begin(), p.end());
    if (s.knownHash != s.sk.hash) { s.known.k.clear(); s.knownHash = s.sk.hash; }
    const Frame* from = in.from ? s.known.Find(in.from) : nullptr; if (in.from && !from) { s.stop = "the pose it is the difference to is not here"; ++g_LostN; if (std::none_of(g_Lost.begin(), g_Lost.end(), [&](const Told& t) { return t.id == in.from; })) { g_Lost.push_back({ in.from, now }); g_GotNew = true; } return; }
    Frame f; f.ms = in.ms; if (!Unpack(all.data(), all.size(), s.sk, f, from)) { s.stop = "damaged pose"; ++s.bad; return; }
    if (in.flags & kRemember) { const uint16_t id = (uint16_t)in.seq; s.known.Add(id, now, f); g_Got.push_back({ id, now }); g_GotNew = true; }
    s.pl.Add(std::move(f), std::max<uint32_t>(s.gap, in.gap)); ++s.frames; if (newest) { s.gap = in.gap; s.flags = in.flags; }
}
void Take(const std::vector<uint8_t>& d, double now) {
    NpcBonesHeader h; std::memcpy(&h, d.data(), sizeof h);
    if (!h.Key || !h.Parts || h.Part >= h.Parts || h.Parts > 8 || h.Why < kNear || h.Why > kTouched) return;
    auto it = g_S.find(h.Key);
    if (it == g_S.end()) { if (g_S.size() >= kMaxShown) return; it = g_S.emplace(h.Key, std::make_unique<Show>()).first; it->second->since = now; g_Dirty = true; }
    Show& s = *it->second; const bool recent = now - s.rxMs < 5000, old = s.lastSeq && recent && (int32_t)(h.Seq - s.lastSeq) <= 0; ++s.parts; if (old && h.Parts > 1) return;
    const double ms = g_Unwrap.Ms(h.Ms); g_Clock.Hear(now, ms);
    auto open = [&](Parts& in) { in = Parts{}; in.seq = h.Seq; in.ms = ms; in.hash = h.Skeleton; in.n = h.Parts; in.why = h.Why; in.flags = h.Flags; in.gap = h.Gap ? h.Gap : 33; in.from = h.From; in.p.resize(h.Parts); };
    if (h.Parts == 1) { Parts one; open(one); one.p[0].assign(d.begin() + sizeof h, d.end()); s.rxMs = now; Use(h.Key, s, one, !old, now); return; }
    Parts& in = s.in; if (in.seq != h.Seq || in.p.size() != h.Parts) { if (in.seq && recent && (int32_t)(h.Seq - in.seq) < 0) return; open(in); }
    s.rxMs = now; if (!in.p[h.Part].empty()) return;
    in.p[h.Part].assign(d.begin() + sizeof h, d.end()); if (++in.got == in.n) Use(h.Key, s, in, true, now);
}
}
bool NpcPoseInstall() { return Ready(); }
bool NpcPoseHeight(void* linked, float& mean, float* at) {
    uint8_t stop = kFine; uint8_t* own = nullptr; uint8_t* mesh = MeshOf(linked, stop, own, true); if (!mesh) return false;
    __try {
        const uint8_t* pose = *(uint8_t* const*)(mesh + 0x228); const int n = *(const int*)(pose + 0x10); const uint64_t fn = (*(uint64_t**)mesh)[0x3f0 / 8], base = (uint64_t)Exe();
        if (n < 12 || n > kMaxBone || fn < base || fn > base + 0x2000000) return false;
        float sum = 0; for (int k = 0; k < 12; ++k) { alignas(16) float t[16] = {}; ((void*(*)(void*, float*, int))fn)(mesh, t, (n - 1) * k / 11); sum += t[11]; }
        const float* e = (const float*)(own + 0x20); at[0] = e[9]; at[1] = e[10]; at[2] = e[11]; mean = sum / 12.f; return std::isfinite(mean) && std::isfinite(at[0] + at[1] + at[2]);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return false; }
}
void NpcPoseClip(uint64_t key, const float* m) {
    AcquireSRWLockExclusive(&g_Lock);
    if (const auto w = g_W.find(key); w != g_W.end()) {
        if (!m) w->second->haveClip = w->second->clipTold = false;
        else { const float f[9] = { m[0], m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10] }; w->second->clip = { FromAxes(f), { m[12], m[13], m[14] } }; w->second->haveClip = true; }
    }
    ReleaseSRWLockExclusive(&g_Lock);
}
void* NpcPoseMesh(void* actor) { uint8_t stop = kFine; uint8_t* own = nullptr; return MeshOf(actor, stop, own); }
std::string NpcPoseTell(uint64_t key) {
    const double now = NowMs(); std::string o; char t[420];
    if (const auto i = g_W.find(key); i != g_W.end()) {
        const Watch& w = *i->second; const uint64_t tick = GetTickCount64();
        snprintf(t, sizeof t, "  sent from here: %s, every %u ms (wanted %u/%u/%u), off %.1f mm, last turn %.0f ms ago, asked %d, fresh %d, %u sent, %u bytes, %s, for %lld ms more\n", WhyName(w.why), w.gap, w.every[1], w.every[2], w.every[3], w.off[1] * 1000,
            now - w.turn, (int)w.asked, (int)w.fresh, w.sent, w.size, kStopName[w.stop], (long long)(w.until[kNear] - tick)); o += t; }
    for (const auto& [k, p] : g_S) {
        const Show& s = *p; const auto& f = s.pl.f; const double at = s.pl.play, ahead = f.empty() ? 0 : f.back().ms - at; if (key ? k != key : !(now - s.seen < kStillSeenMs && (ahead > 1500 || ahead < -1500))) continue;
        snprintf(t, sizeof t, "  %016llx shown here: weight %.2f, %s, ready %d, placed %d, gap %u, delay %.0f, jitter %.0f, %zu poses from %.0f to %.0f ms around the moment shown, last packet %.0f ms ago, %u poses, at %.2f %.2f, slide %.2f m, seen %.0f ms ago, %s\n", (unsigned long long)k, s.w, WhyName(s.why),
            (int)s.ready, (int)s.placed, s.gap, s.pl.delay, g_Clock.late, f.size(), f.empty() ? 0. : f.front().ms - at, ahead, now - s.rxMs, s.frames, s.entity.p.x, s.entity.p.y, Len(s.off), now - s.seen, s.stop); o += t; }
    return o.empty() ? "  nothing\n" : o;
}
bool NpcPoseDrawn(void* actor) { uint8_t stop = kFine; uint8_t* own = nullptr; const uint8_t* m = MeshOf(actor, stop, own); return m && Drawn(m); }
bool NpcPoseRead(void* actor, float (*out)[3], int count) {
    const int conv = g_Conv; uint8_t stop = kFine; uint8_t* own = nullptr; if ((conv != 1 && conv != -1) || count < 2) return false;
    const uint8_t* mesh = MeshOf(actor, stop, own); if (!mesh) return false;
    static std::vector<Bone> l;
    __try {
        const uint8_t* pose = *(uint8_t* const*)(mesh + 0x228); const uint8_t* s = *(uint8_t* const*)(mesh + 0x238); if (!pose || !s) return false;
        const float* loc = *(const float* const*)(pose + 8); const int n = *(const int*)(pose + 0x10); const int32_t* par = *(const int32_t* const*)(s + 0x78); if (!loc || !par || n <= 0 || n > kMaxBone) return false;
        l.resize((size_t)n); for (int i = 0; i < n; ++i) { if (par[i] >= n || par[i] < -1) return false; l[i] = Get(loc + i * 8, conv < 0); }
        const Bone e = Entity(mesh); for (int k = 0; k < count; ++k) { const V p = World(e, l.data(), par, (n - 1) * k / (count - 1)).p; out[k][0] = p.x; out[k][1] = p.y; out[k][2] = p.z; }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return false; }
}
void NpcPoseWatch(uint64_t key, uint8_t why, uint64_t forMs, uint32_t everyMs, float off) {
    if (!key || why < kNear || why > kTouched) return;
    AcquireSRWLockExclusive(&g_Lock);
    auto& u = g_W[key]; if (!u) { u = std::make_unique<Watch>(); u->since = NowMs(); u->turn = u->since - 1e6; }
    u->until[why] = std::max<uint64_t>(u->until[why], GetTickCount64() + forMs); u->every[why] = (uint16_t)everyMs; u->off[why] = off;
    ReleaseSRWLockExclusive(&g_Lock);
}
void NpcPoseCheck(uint64_t key) {
    if (!key) return;
    AcquireSRWLockExclusive(&g_Lock);
    auto& u = g_W[key]; if (!u) { u = std::make_unique<Watch>(); u->since = NowMs(); u->turn = u->since - 1e6; }
    if (!u->until[0]) { u->until[0] = GetTickCount64() + 2500; u->got = 0; ++g_Check.asked; }
    ReleaseSRWLockExclusive(&g_Lock);
}
void NpcPoseUnwatch(uint64_t key, uint8_t why) { const auto w = g_W.find(key); if (w != g_W.end() && why && why <= kTouched) w->second->until[why] = 0; }
uint8_t NpcPoseWatched(uint64_t key) {
    const auto w = g_W.find(key); if (w == g_W.end()) return 0;
    const uint64_t t = GetTickCount64(); for (int i = kTouched; i; --i) if (w->second->until[i] > t) return (uint8_t)i;
    return 0;
}
bool NpcPoseFall(const void* limbs, float v[3]) {
    AcquireSRWLockExclusive(&g_Lock); bool found = false; const double now = NowMs();
    for (const auto& [k, s] : g_S) if (s->limbs == limbs && now - s->shownMs < Fall::kRecentMs) { v[0] = s->speed.x; v[1] = s->speed.y; v[2] = s->speed.z; found = true; KeepFall(*s, now); break; }
    ReleaseSRWLockExclusive(&g_Lock); if (found) Fall::Start(v); return found;
}
uint32_t NpcPoseLed(uint64_t key) { const auto s = g_S.find(key); return s != g_S.end() ? s->second->led.load() : 0; }
float NpcPoseWeight(uint64_t key) { const auto s = g_S.find(key); return s != g_S.end() ? s->second->w : 0.f; }
uint8_t NpcPoseShown(uint64_t key) { const auto s = g_S.find(key); return s != g_S.end() && s->second->w > 0.f ? s->second->why : 0; }
bool NpcPoseSee(uint64_t key, PoseView& v) {
    const auto it = g_S.find(key); if (it == g_S.end()) return false;
    const Show& s = *it->second; v.ready = s.ready && s.haveEntity; v.weight = s.w; v.why = s.why; v.flags = s.flags; v.quietMs = NowMs() - s.rxMs; v.gapMs = s.gap; v.onOutfit = s.mesh && s.own != s.mesh; v.drawn = NowMs() - s.seen < kStillSeenMs; Bone e = s.entity; e.p = e.p + s.off; Axes(e, v.place); return true;
}
void NpcPosePlaced(uint64_t key, bool on) { const auto it = g_S.find(key); if (it != g_S.end()) it->second->placed = on; }
void NpcPoseKeys(std::vector<uint64_t>& out) { out.clear(); for (auto& [k, s] : g_S) out.push_back(k); }
void NpcPoseOnPacket(const uint8_t* body, size_t len) {
    if (len <= sizeof(NpcBonesHeader) || len > 1400) return;
    std::lock_guard<std::mutex> l(g_RxMu); if (g_Rx.size() < 2048) g_Rx.emplace_back(body, body + len);
}
void NpcPoseOnSeen(const uint8_t* body, size_t len) { std::lock_guard<std::mutex> l(g_SeenMu); g_SeenRx.assign(body, body + len); }
void NpcPosePing(float ms) { g_PingRx = ms; ++g_PingN; }
uint32_t NpcPoseNews() { return g_Peer.news; }
Twin::Need NpcPoseNeed(uint64_t key, const float at[3], float toHero, bool lively) {
    if (!PeerTells(NowMs())) return Twin::Wanted(toHero, 1.f, true, lively);
    const V d{ at[0] - g_Peer.eye[0], at[1] - g_Peer.eye[1], at[2] - g_Peer.eye[2] }; return Twin::Wanted(std::min(toHero, Len(d)), g_Peer.zoom, g_Peer.sees.count(Short(key)) != 0, lively);
}
void NpcPoseClear() {
    { std::lock_guard<std::mutex> l(g_RxMu); g_Rx.clear(); }
    { std::lock_guard<std::mutex> l(g_SeenMu); g_SeenRx.clear(); } g_Peer.sees.clear(); g_Peer.ms = -1e9; g_Clock = {}; g_Unwrap = {};
    AcquireSRWLockExclusive(&g_Lock); g_W.clear(); g_S.clear(); g_Got.clear(); g_Lost.clear(); g_Check = {}; g_Dirty = true; Reindex(); ReleaseSRWLockExclusive(&g_Lock);
}
void NpcPoseTick(const PoseSendFn& send, const std::function<void*(uint64_t)>& actorOf, const std::function<int(uint64_t, uint8_t)>& mayMirror, const std::function<uint8_t(void*)>& flagsOf) {
    if (g_Ready != 1) return;
    Perf::Scope perf(Perf::Pose);
    static double last = 0, log = 0; static uint32_t nTx = 0, nTxEnd = 0, nRx = 0, nRxEnd = 0, seq = 0, sentFrames = 0, sentBytes = 0, pings = 0, slides = 0, mostBytes = 0, held = 0, asDiff = 0; static float slid = 0;
    static Pace shownPace, sentPace; const double now = NowMs(), frame = g_Frames.Tick(now, GameTicks()), stamp = g_Stamp.exchange(frame); const float dt = (float)std::min(now - last, 100.0); last = now;
    if (!seq) seq = (uint32_t)((uint64_t)now | 1);
    std::vector<std::vector<uint8_t>> rx; { std::lock_guard<std::mutex> l(g_RxMu); rx.swap(g_Rx); }
    std::vector<std::vector<uint8_t>> out; std::vector<uint8_t*> force, ask; const uint64_t tick = GetTickCount64(); const size_t rxParts = rx.size();
    static uint32_t rxSince = 0; rxSince += (uint32_t)rxParts; uint32_t stuck[kStops] = {}, shown = 0, drawnN = 0, frameBytes = 0;
    if (const uint32_t n = g_PingN.load(); n != pings) { pings = n; g_Traffic.Ping(g_PingRx.load()); }
    TakeSeen(now); struct Due { double late; Watch* w; }; std::vector<Due> due; double wanted = 0;
    AcquireSRWLockExclusive(&g_Lock);
    for (auto& d : rx) Take(d, now);
    for (auto it = g_W.begin(); it != g_W.end();) {
        const uint64_t key = it->first; Watch& w = *it->second; const uint8_t why = NpcPoseWatched(key); const bool check = w.until[0] > tick;
        if (w.until[0] && !check) { w.until[0] = 0; ++g_Check.done; if (w.got) ++g_Check.read; else ++g_Check.stops[w.stop]; }
        if (w.why && !why && nTxEnd++ < 120) FileLog("[GL-POSE] tx end %016llx (%s): %.1f s, %u poses, %.0f bytes each%s%s", (unsigned long long)key, WhyName(w.why), (now - w.since) / 1000, w.sent, w.sent ? (double)w.bytes / w.sent : 0.0,
            w.sent ? "" : ", because: ", w.sent ? "" : kStopName[w.stop]);
        if (!why && !check) { it = g_W.erase(it); g_Dirty = true; continue; }
        if (why != w.why) { if (!w.why) { w.since = now; w.sent = w.bytes = 0; } w.why = why; if (why && nTx++ < 120) FileLog("[GL-POSE] tx %016llx (%s)", (unsigned long long)key, WhyName(why)); }
        float off = 0.0015f; uint32_t gap = 33;
        if (why) { gap = 2000; off = 1; for (int i = 1; i < kReasons; ++i) if (w.until[i] > tick) { gap = std::min<uint32_t>(gap, std::max<uint32_t>(w.every[i], 16)); off = std::min(off, w.off[i]); } }
        wanted += why ? (w.size + kPoseHead) * 1000.0 / gap : 0; w.gap = why == kNear ? (uint32_t)std::min(1500.0, gap * g_Traffic.stretch) : gap;
        uint8_t stop = kFine; uint8_t* mesh = MeshOf(actorOf(key), stop, w.own); if (mesh != w.mesh) { w.mesh = mesh; w.sk = {}; w.keys.Clear(); w.fresh = false; w.stop = kNeverRun; g_Dirty = true; }
        if (!mesh) w.stop = stop;
        if (mesh && !w.sk.ok && !SafeSkeleton(mesh, w.sk) && (g_Conv == 1 || g_Conv == -1)) w.stop = kNoSkeleton;
        if (w.fresh) {
            w.fresh = false; if (w.gap < 120) { w.pace.Add(Len(w.cap.entity.p - w.was), w.cap.ms - w.wasMs); w.was = w.cap.entity.p; w.wasMs = w.cap.ms; } const Frame* from = w.keys.From(); const uint16_t fromId = w.keys.use.id; std::vector<uint8_t> z; Pack(w.cap, w.sk, off, z, from); w.size = w.sent ? (w.size * 3 + (uint32_t)z.size()) / 4 : (uint32_t)z.size();
            const bool mark = why && (uint16_t)(seq + 1) && w.keys.Due(now, w.gap); Frame back; if ((mark || check) && !Unpack(z.data(), z.size(), w.sk, back, from)) back.b.clear();
            if (check) { ++w.got; ++g_Check.poses; g_Check.bytes += (uint32_t)z.size(); g_Check.slack = std::max(g_Check.slack, off); g_Check.worst = std::max(g_Check.worst, back.b.empty() ? 1e9f : Worst(w.cap, back, w.sk.parent)); }
            if (why) {
                constexpr size_t kPart = Link::kMaxLoose - sizeof(NpcBonesHeader);
                NpcBonesHeader h{}; h.Key = key; h.Seq = ++seq; h.Ms = Stamp(w.cap.ms); h.Skeleton = w.sk.hash; h.Parts = (uint8_t)((z.size() + kPart - 1) / kPart); h.Why = why; h.Flags = flagsOf(actorOf(key)); h.Gap = (uint16_t)w.gap; h.From = fromId; if (mark && !back.b.empty()) { h.Flags |= kRemember; w.keys.Mark((uint16_t)seq, now, std::move(back)); }
                ++w.sent; w.bytes += (uint32_t)z.size(); ++sentFrames; asDiff += fromId != 0; sentBytes += (uint32_t)z.size(); frameBytes += (uint32_t)z.size();
                for (; h.Part < h.Parts; ++h.Part) {
                    const size_t at = h.Part * kPart, len = std::min(kPart, z.size() - at); std::vector<uint8_t> d(sizeof h + len);
                    std::memcpy(d.data(), &h, sizeof h); std::memcpy(d.data() + sizeof h, z.data() + at, len); out.push_back(std::move(d));
                }
            }
        }
        if (w.stop != kFine) ++stuck[w.stop];
        if (why && mesh && w.asked && now - w.turn > 900 && !w.cap.b.empty()) { w.turn = now; w.cap.ms = frame; w.fresh = true; ++held; }
        if (mesh && w.asked) force.push_back(mesh); else if (mesh && now - w.turn >= w.gap - dt / 2) due.push_back({ (now - w.turn) / w.gap, &w });
        ++it;
    }
    g_Traffic.Frame(dt, wanted); mostBytes = std::max(mostBytes, frameBytes);
    std::sort(due.begin(), due.end(), [](const Due& a, const Due& b) { return a.late > b.late; });
    for (const Due& d : due) {
        const bool free = d.w->why != kNear; if (g_Traffic.purse <= 0 && !free) continue; g_Traffic.purse -= d.w->size + kPoseHead;
        d.w->turn = d.late >= 2 ? now - d.w->gap * (double)(Short((uint64_t)(uintptr_t)d.w) % 97) / 400 : d.w->turn + d.w->gap; d.w->asked = true; force.push_back(d.w->mesh);
    }
    if (g_Check.asked && g_Check.done == g_Check.asked) {
        std::string why; for (int i = 0; i < kStops; ++i) if (g_Check.stops[i]) why += std::string(why.empty() ? "" : ", ") + std::to_string(g_Check.stops[i]) + "x " + kStopName[i];
        const bool good = g_Check.read == g_Check.asked && g_Check.worst < 0.02f + 3.f * g_Check.slack;
        FileLog("[GL-POSE] self-check %s: %u of %u people read, %u poses, %.0f bytes each, %.1f mm lost by packing (%.1f mm a bone are allowed at that distance)%s%s", good ? "OK" : "FAILED", g_Check.read, g_Check.asked, g_Check.poses,
            g_Check.poses ? (double)g_Check.bytes / g_Check.poses : 0.0, g_Check.worst * 1000, g_Check.slack * 1000, why.empty() ? "" : " | ", why.c_str());
        g_Check = {};
    }
    float furthest = 0, eye[3] = {}, zoom = 1; uint32_t placedN = 0; const bool eyeOk = Camera(eye, zoom);
    for (auto it = g_S.begin(); it != g_S.end();) {
        const uint64_t key = it->first; Show& s = *it->second; uint8_t stop = kFine; void* actor = actorOf(key); uint8_t* mesh = MeshOf(actor, stop, s.own); s.limbs = LimbsOf(actor);
        if (mesh != s.mesh) { s.mesh = mesh; s.sk = {}; s.pl = {}; s.w = 0; s.markAt = nullptr; g_Dirty = true; }
        if (mesh && !s.sk.ok) SafeSkeleton(mesh, s.sk);
        if (s.placed && s.haveEntity && ++placedN && s.own && s.own == s.mesh) furthest = std::max(furthest, EntityGap(s.own, s.entity.p + s.off));
        if (mesh && Drawn(mesh)) s.seen = now; const bool drawn = now - s.seen < kStillSeenMs; drawnN += drawn;
        if (!drawn && eyeOk) { const float d = Len(s.entity.p - V{ eye[0], eye[1], eye[2] }); s.pl.Step(frame, g_Clock, Twin::Wanted(d, zoom, true, false).every, false); } else s.pl.Step(frame, g_Clock, s.gap, drawn);
        const bool was = s.w > 0, ready = s.ready = mesh && s.sk.ok && (s.pl.Ready() || (!drawn && !s.pl.f.empty())) && !s.pl.Stale(s.gap), ours = ready && !Mirror(NpcPoseWatched(key), s.why);
        const int may = mayMirror(key, s.why); const bool last = s.placed && mesh && s.sk.ok && !s.pl.f.empty(), on = (ready || last) && !ours && may > 0;
        if (!mesh) s.stop = kStopName[stop]; else if (ours) s.stop = "this copy shows its own"; else if (on) s.stop = kStopName[kFine]; else if (ready) s.stop = "another sync has it";
        const bool had = s.haveEntity; const V before = s.entity.p; s.haveEntity = s.pl.Pick(s.mix); if (s.haveEntity) s.entity = Place(s.mix); if (const double passed = frame - stamp; had && s.haveEntity && passed > 1 && passed < 200) { const V v = (s.entity.p - before) * (float)(1000 / passed); if (Len(v) < 12) s.speed = s.speed + (v - s.speed) * 0.3f; } if (had && drawn && s.w >= 1 && s.why == kNear) s.pace.Add(Len(s.entity.p - before), frame - stamp); else s.pace.pace = 0;
        if (on && s.haveEntity && s.why == kNear) {
            V from; float d;
            if (s.w <= 0) { s.up = drawn ? 150.f : 1.f; s.slide = {}; if (drawn && s.own && PlaceOf(s.own, from) && (d = Len(from - s.entity.p)) > 0.02f && d < kSlideMost) { s.slide.Begin(from - s.entity.p, now); ++slides; slid = std::max(slid, d); } }
            else if (had && drawn && Jumped(d = Len(s.entity.p - before), dt)) { s.slide.Begin(before + s.off - s.entity.p, now); ++slides; slid = std::max(slid, d); }
        } else if (s.w <= 0) { s.up = 150.f; s.slide = {}; } else if (s.why != kNear) s.slide.Hurry(now);
        s.off = s.slide.Now(now);
        if (may >= 0) s.downMs = 0; else if (!s.downMs) s.downMs = now;
        const bool fell = may == 0 && s.why == kNear && s.fellMs > 0 && now - s.fellMs < Fall::kFellMs; const Fall::Keep keep = Fall::Shown(may < 0, (may < 0 || fell) && Limp(s.limbs), now - s.downMs, fell); if (keep != Fall::Keep::Hold) s.w = keep == Fall::Keep::Drop ? 0.f : Ramp(s.w, on, dt, s.why == kFall, s.up);
        if (s.w > 0) { ++shown; ask.push_back(mesh); s.shownMs = now; }
        if (!was && s.w > 0) { s.ever = true; s.since = now; s.frames = 0; s.set = 0; s.kept = 0; if (nRx++ < 120 || (s.flags & kCarried)) FileLog("[GL-POSE] rx %016llx (%s): shown from the other copy%s, at (%.2f,%.2f,%.2f)", (unsigned long long)key, WhyName(s.why), s.flags & kCarried ? ", lifted by the other player" : "", s.entity.p.x, s.entity.p.y, s.entity.p.z); }
        if (was && s.w <= 0 && nRxEnd++ < 120) FileLog("[GL-POSE] rx end %016llx (%s): %.1f s, %u poses received, set %u times, still there afterwards %u, %u unusable", (unsigned long long)key, WhyName(s.why), (now - s.since) / 1000, s.frames, s.set.load(), s.kept.load(), s.bad);
        if (s.w <= 0 && now - s.rxMs > 4000) {
            if (!s.ever && nRxEnd++ < 120) FileLog("[GL-POSE] rx %016llx (%s): %u packets, never shown: %s", (unsigned long long)key, WhyName(s.why), s.parts, s.stop);
            it = g_S.erase(it); g_Dirty = true; continue;
        }
        s.pace.Into(shownPace);
        ++it;
    }
    for (auto& [k, w] : g_W) w->pace.Into(sentPace);
    Reindex();
    ReleaseSRWLockExclusive(&g_Lock);
    TellSeen(send, now);
    for (uint8_t* m : force) Force(m);
    for (uint8_t* m : ask) if (m) Ask(m);
    for (auto& d : out) send(PacketType::NpcBones, d.data(), d.size(), false);
    if (now - log > 10000 && (!g_W.empty() || !g_S.empty() || sentFrames || rxSince)) {
        FileLog("[GL-POSE] on this screen %u of %zu | the other player sees %zu of ours%s, zoom %.1f | line: at most %.0f KB/s, everybody waits %.2f times as long, most in one frame %.1f KB | %u times a place was caught up slowly, at most %.2f m | %u poses repeated for a world that stands still", drawnN, g_S.size(), g_Peer.sees.size(),
            PeerTells(now) ? "" : " (nothing heard)", g_Peer.zoom, g_Traffic.budget / 1000, g_Traffic.stretch, mostBytes / 1024.0, slides, slid, held); slides = mostBytes = held = 0; slid = 0;
        std::string why; for (int i = 0; i < kStops; ++i) if (stuck[i]) why += " | " + std::to_string(stuck[i]) + " stuck: " + kStopName[i];
        FileLog("[GL-POSE] how evenly people walk: as sent from here %.0f s of walking, stuck for %.1f%% of it | on this screen %.0f s, stuck for %.1f%% | the line is up to %.0f ms late", sentPace.walked / 1000, sentPace.Share(), shownPace.walked / 1000, shownPace.Share(), g_Clock.late); shownPace = {}; sentPace = {};
        FileLog("[GL-POSE] watching %zu, %u poses sent since the last line (%.0f KB, %.0f%% as the difference to an earlier one; %u that arrived could not be used) | known from the other copy %zu, shown %u, placed %u (at most %.2f m off a frame later), %u packets in | faults %u, bone check %d%s", g_W.size(), sentFrames, sentBytes / 1024.0, sentFrames ? 100.0 * asDiff / sentFrames : 0.0, g_LostN, g_S.size(), shown, placedN, furthest, rxSince, g_Faults.load(), g_Conv.load(), why.c_str());
        log = now; sentFrames = sentBytes = rxSince = asDiff = g_LostN = 0;
    }
}
}
