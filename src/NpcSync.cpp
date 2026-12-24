#include "Downed.h"
#include "GameAddress.h"
#include "NpcSync.h"
#include "WeaponReplay.h"
#include "NpcPolicy.h"
#include "NpcGuardLogic.h"
#include "NpcTwinLogic.h"
#include "NpcFallLogic.h"
#include "NpcDirector.h"
#include "GameWire.h"
#include "NpcPose.h"
#include "NpcPoseLogic.h"
#include "NpcVoice.h"
#include "Link.h"
#include "Perf.h"
#include "HeroTrace.h"
#include "HudSync.h"
#include "EntityKey.h"
#include "EnginePatch.h"
#include "NearPages.h"
#include "FileLog.h"
#include "GhostTrace.h"
#include "ItemSync.h"
#include "ContractEvents.h"
#include <Windows.h>
#include <IModSDK.h>
#include <Globals.h>
#include <Functions.h>
#include <Hooks.h>
#include "AiWake.h"
#include <Glacier/ZActor.h>
#include <Glacier/ZEntityManager.h>
#include <Glacier/ZItem.h>
#include <Glacier/ZSpatialEntity.h>
#include <atomic>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace GL {
namespace {
constexpr uint64_t kScanUs = 150000, kPendingTtlMs = 15000, kClassifyMs = 450;
constexpr size_t kAliveByte = 0x1178; constexpr uint8_t kAliveBit = 0x04;
const uint32_t kPacifyRva = 0x158e20_rva;
constexpr uint8_t kPacifyPrologue[16] = { 0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57 };
enum : uint8_t { kUp = 0, kDead = 1, kKnockedOut = 2 };
enum : uint8_t { kMsgDragBegin = 3, kMsgDragEnd = 4, kMsgHidden = 5, kMsgUnhidden = 6, kMsgBodyMoved = 7, kMsgNude = 8, kMsgDress = 9 };
constexpr uint64_t kDragMask = 0x40ull, kHiddenMask = 1ull << 37, kNudeMask = 1ull << 20;
constexpr uint64_t kBodyPosMs = 150;
constexpr float kBodyMoveEpsM = 0.05f;
struct St {
    ZEntityRef ref; ZActor* a = nullptr; bool known = false; uint8_t state = kUp; uint64_t seenMs = 0, downSinceMs = 0;
    int32_t lifeState = 0, deathKind = 0; uint64_t flags = 0; int diagN = 0;
    bool drag = false, hid = false, nude = false, rdrag = false, pull = false, tp = false, tpFrom = false, tpHold = false; uint64_t tpUntil = 0, tpStart = 0, tpDur = 0; float tpPos[3] = {}, tpSrc[3] = {}; float sentPos[3] = {}, tgt[3] = {}; uint64_t posMs = 0, rdragMs = 0, pullUntil = 0; int pullN = 0;
    uint64_t reactRxMs = 0;
    uint64_t streamUntil = 0;
    bool poseActive = false; uint8_t poseN = 0; float poseTgt[24][12] = {}; uint64_t poseUntil = 0, poseTxMs = 0, settleAt = 0, contUntil = 0, carryUntil = 0, carryWait = 0; bool carryGot = false, carryAnim = false, poseKin = false, driven = false, downByPeer = false; uint32_t poseSeq = 0; int poseLogN = 0;
    uint64_t downRequestMs = 0; uint8_t requestedState = 0;
    uint64_t lastDriftLog = 0, combatUntil = 0, followUntil = 0, bumpedUntil = 0; Twin::Times me, peer; uint8_t duty = 0, peerDuty = 0; bool away = false; uint64_t peerDutyMs = 0, tiredMs = 0;
    Director::Seat seat; Director::Grab grab; bool mine = false, refuse = false; uint64_t glanceMs = 0, letGoMs = 0, mixedMs = 0; float fastest = 0.f; uint8_t tamed = 0; int mood = 0;
    uint64_t remoteMoveUntil = 0, bumpUntil = 0; uint32_t rootSeq = 0; bool haveRoot = false;
    float remoteTgt[3] = {}; bool remoteTgtSet = false, locoRefused = false;
    void* dumpSeq = nullptr; uint32_t dumpRootN = 0;
};
std::unordered_map<uint64_t, St> g_St;
struct WalkTgt { float body[3]; uint64_t driftSince = 0; float pos[3]; float rot[4]; float vel[2]; uint64_t ms; bool correcting; float lastWritten[3]; bool wrote; bool loco = false; uint32_t speed = 0, mode = 0; };
struct WalkSent { float pos[3]; uint64_t ms; bool loco = false; };
struct LocoCap { void* anim = nullptr; float pos[3] = {}; float face[4] = {}; uint32_t speed = 0, mode = 0; uint64_t ms = 0; };
std::unordered_map<uint64_t, WalkTgt> g_Wk; std::unordered_map<uint64_t, WalkSent> g_WkSent;
std::unordered_map<void*, LocoCap> g_LocoByAnim; std::unordered_map<uint64_t, LocoCap> g_LocoByKey; std::mutex g_LocoMu;
uint32_t g_LocoSeen = 0, g_LocoBad = 0, g_LocoNoNpc = 0, g_LocoResolved = 0;
std::vector<std::vector<uint8_t>> g_WkRx; std::mutex g_WkMu; float g_PeerHero[3] = {}; uint64_t g_PeerHeroMs = 0;
std::unordered_map<uint64_t, WalkSent> issued;
std::unordered_map<uint64_t, uint64_t> failAt, ownerRefresh;
std::unordered_map<uint64_t, uint32_t> walkSeq, ownerSeq, epochs; std::unordered_map<uint64_t, Director::Word> g_Word; uint64_t g_HuntMs[2] = {};
std::mutex g_NpcOwnMu; std::unordered_map<uint64_t, uint8_t> g_NpcOwn;
std::atomic<uint8_t> g_PeerLive{0};
std::atomic<uint32_t> g_GhostGen{0};
void PublishPeer(const float p[3]); bool ReadPeer(float o[3]); bool IsHost();
struct TwinLive { ZActor* a = nullptr; uint64_t startMs = 0, lastGood = 0, gunMs = 0, due = 0; float at[3] = {}, put[16] = {}, worst = 0.f; uint32_t shots = 0; bool held = false, fresh = false, had = false; uint8_t icon = 0; int iconWas = 0; uint64_t iconMs = 0, sitMs = 0; bool away = false; };
std::unordered_map<uint64_t, TwinLive> g_Twin; std::unordered_map<uint64_t, uint64_t> g_TwCool; std::unordered_set<uint64_t> g_Streamed;
struct Said { uint8_t what = 0, duty = 0; bool took = false; uint32_t epoch = 0; uint64_t ms = 0; }; std::unordered_map<uint64_t, Said> g_Said;
std::atomic<uint64_t> g_CrimeMs{ 0 }, g_ThrowMs{ 0 }, g_HitUntil{ 0 };
struct Touch { void* actor; bool hands, held; const char* what; }; struct Noise { void* actor; uint8_t what; }; std::mutex g_ClaimMu; std::vector<NpcClaimEntry> g_ClaimRx; std::vector<Touch> g_TouchLate; std::vector<Noise> g_Noise; std::atomic<uint32_t> g_TickThread{0};
bool RunsHere(uint64_t key, const St& st, uint64_t ms); bool PeerOwnsNpc(uint64_t key); float Dist3(const float a[3], const float b[3]);
bool PeerSequence(uint64_t key); bool TwinReady(); int AiMode(ZActor* a); bool IsGuard(ZActor* a); int ReadTension(void* actor); bool InFight(ZActor* a); bool PauseAi(ZActor* a, bool on); bool EmptyHands(ZActor* a, bool weapons); void TwinEnd(uint64_t key, const char* why, bool toAi = true, uint64_t cool = 0); void TwinClear();
struct Pending { NpcStatePayload p; uint64_t atMs; uint8_t attempts = 0; uint64_t retryMs = 0; };
std::vector<Pending> g_Pending; std::mutex g_Mu;
uint64_t g_LastScan = 0, g_PoseCheckAt = 0; bool g_Baselined = false, g_PacOk = true, g_AliveOk = true;
uint32_t g_Seq = 0, g_Tx = 0, g_Rx = 0, g_Applied = 0, g_Faults = 0, g_DiagTotal = 0;
char g_Status[160] = "idle";
using KillFn = void(*)(ZActor*, TEntityRef<IItem>, TEntityRef<ZSetpieceEntity>, EDamageEvent, EDeathBehavior);
KillFn g_Pacify = nullptr; bool g_PacifyTried = false;

bool ReadAlive(ZActor* a, bool& alive) { __try { alive = (*((uint8_t*)a + kAliveByte) & kAliveBit) != 0; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool ReadPacified(ZActor* a, bool& pac) { __try { pac = static_cast<IActor*>(a)->IsPacified(); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool ReadDiag(ZActor* a, int32_t& life, int32_t& kind, uint64_t& flags) {
    __try {
        const uint8_t* b = (const uint8_t*)a; life = *(const volatile int32_t*)(b + 0x1188); flags = *(const volatile uint64_t*)(b + 0x1178);
        const uint8_t* h = *(const uint8_t* const volatile*)(b + 0x11b0); kind = h ? *(const volatile int32_t*)(h + 0x78) : -1; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void Name(ZActor* a, char* o, size_t n) { o[0] = 0; __try { const ZString& s = a->m_sActorName; _snprintf_s(o, n, _TRUNCATE, "%.*s", (int)(s.size() < 60 ? s.size() : 60), s.c_str()); } __except (EXCEPTION_EXECUTE_HANDLER) { _snprintf_s(o, n, _TRUNCATE, "?"); } }

struct PeerBlameSlot { void* a = nullptr; uint64_t ms = 0; };
PeerBlameSlot g_PeerBlame[64];
void MarkPeerBlame(void* a) {
    if (!a) return;
    const uint64_t ms = GetTickCount64();
    int slot = -1;
    for (int i = 0; i < 64; ++i) {
        if (g_PeerBlame[i].a == a) { g_PeerBlame[i].ms = ms; return; }
        if (slot < 0 && (!g_PeerBlame[i].a || ms - g_PeerBlame[i].ms > 600000)) slot = i;
    }
    if (slot < 0) slot = 0;
    g_PeerBlame[slot] = { a, ms };
}
bool PeerBlameActor(void* a) {
    if (!a) return false;
    const uint64_t ms = GetTickCount64();
    for (int i = 0; i < 64; ++i) {
        if (g_PeerBlame[i].a != a || ms - g_PeerBlame[i].ms >= 600000) continue;
        static int n = 0; if (n < 16) { ++n; FileLog("[GL-NPC] peer kill stays on the partner (actor %p)", a); }
        return true;
    }
    return false;
}
void ClearPeerBlame() { for (auto& s : g_PeerBlame) s = {}; }
bool FillGhostWeapon(TEntityRef<IItem>& out) {
    out = {};
    uint64_t raw = 0;
    if (!GhostTrace::GhostCharacter(&raw, nullptr) || !raw) return false;
    auto* items = WorldItems();
    if (!items) return false;
    const ZEntityRef ghost((ZEntityType**)raw);
    const STypeID* wtype = (const STypeID*)((uint8_t*)GetModuleHandleA(nullptr) + 0x4634038_rva);
    __try {
        const size_t n = items->size();
        if (!n || n > 4096) return false;
        for (size_t i = 0; i < n; ++i) {
            const TEntityRef<IItemBase>& e = (*items)[i];
            if (!e.m_entityRef) continue;
            auto* it = e.m_entityRef.QueryInterface<ZHM5Item>();
            if (!it || !(it->m_pOwner == ghost)) continue;
            if (!e.m_entityRef.QueryInterface(wtype)) continue;
            out = TEntityRef<IItem>(e.m_entityRef);
            return (bool)out;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    return false;
}
int Kill(ZActor* a, EDamageEvent ev) {
    MarkPeerBlame(a);
    TEntityRef<IItem> item;
    const bool weapon = FillGhostWeapon(item);
    __try {
        Functions::ZActor_KillActor->Call(a, item, TEntityRef<ZSetpieceEntity>(), ev, EDeathBehavior::eDB_IMPACT_ANIM);
        static int n = 0;
        if (n < 16) { ++n; FileLog("[GL-NPC] peer kill %s", weapon ? "filed under the partner's weapon" : "has no partner weapon in this process"); }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
bool PrologueOk(const uint8_t* p) { __try { return std::memcmp(p, kPacifyPrologue, sizeof kPacifyPrologue) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
int Pacify(ZActor* a) {
    if (!g_PacifyTried) {
        g_PacifyTried = true;
        const uint8_t* p = (const uint8_t*)GetModuleHandleA(nullptr) + kPacifyRva;
        if (PrologueOk(p)) { g_Pacify = (KillFn)p; FileLog("[GL-NPC] pacify routine exe+0x%X verified", kPacifyRva); }
        else if (GhostTrace::OriginalMatches(kPacifyRva, kPacifyPrologue, sizeof kPacifyPrologue)) { g_Pacify = (KillFn)p; FileLog("[GL-NPC] pacify routine exe+0x%X verified through the GhostTrace detour (pass-through)", kPacifyRva); }
        else FileLog("[GL-NPC] pacify routine exe+0x%X prologue mismatch -> knocked-out sync unavailable", kPacifyRva);
    }
    if (!g_Pacify) return -1;
    __try { g_Pacify(a, TEntityRef<IItem>(), TEntityRef<ZSetpieceEntity>(), EDamageEvent::eDE_Subdue, EDeathBehavior::eDB_IMPACT_ANIM); return 1; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

const uint32_t kSetHiddenRva = 0x15c130_rva;
constexpr uint8_t kSetHiddenPrologue[24] = { 0x40,0x53,0x48,0x83,0xec,0x40,0x48,0x89,0x74,0x24,0x38,0x0f,0xb6,0xda,0x48,0x89,0x7c,0x24,0x30,0x48,0x8b,0xf9,0x48,0x81 };
using SetHiddenFn = void(*)(ZActor*, char);
SetHiddenFn g_SetHidden = nullptr; bool g_SetHiddenTried = false;
bool BodyPos(const ZEntityRef& ref, float out[3]) {
    __try {
        ZEntityRef r = ref; auto* sp = r ? r.QueryInterface<ZSpatialEntity>() : nullptr; if (!sp) return false;
        const SMatrix m = sp->GetObjectToWorldMatrix(); out[0] = m.Trans.x; out[1] = m.Trans.y; out[2] = m.Trans.z; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool MoveBody(const ZEntityRef& ref, const float pos[3], float after[3]) {
    __try {
        ZEntityRef r = ref; auto* sp = r ? r.QueryInterface<ZSpatialEntity>() : nullptr; if (!sp) return false;
        SMatrix m = sp->GetObjectToWorldMatrix(); m.Trans.x = pos[0]; m.Trans.y = pos[1]; m.Trans.z = pos[2];
        sp->SetObjectToWorldMatrixFromEditor(m);
        const SMatrix n = sp->GetObjectToWorldMatrix(); after[0] = n.Trans.x; after[1] = n.Trans.y; after[2] = n.Trans.z; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
int PullBodies(ZActor* a, float vx, float vy, bool zero, float cur0[4]) {
    __try {
        uint8_t* act = (uint8_t*)a; if (!act) return -1;
        uint8_t* h = *(uint8_t**)(act + 0x68); if (!h) return -1;
        uint8_t* p1 = *(uint8_t**)(h + 0xa8); if (!p1) return -1;
        uint8_t* c = *(uint8_t**)(p1 + 0x68); if (!c) return -1;
        const uint64_t cap = *(uint64_t*)(c + 0x18);
        void** arr; uint32_t n;
        if (((cap >> 62) & 1) == 0) { arr = *(void***)(c + 8); n = (uint32_t)((*(uint8_t**)(c + 0x10) - (uint8_t*)arr) >> 3); }
        else { arr = (void**)(c + 8); n = (uint32_t)(cap & 0xff); }
        if (!arr || n == 0 || n > 64) return 0;
        const uint64_t base = (uint64_t)GetModuleHandleA(nullptr);
        int done = 0;
        for (uint32_t i = 0; i < n; ++i) {
            void* body = arr[i]; if (!body) continue;
            void** vt = *(void***)body; if (!vt) continue;
            using GetV = void(*)(void*, float*); using SetV = void(*)(void*, const float*);
            const uint64_t g = (uint64_t)vt[0x2f0 / 8], s = (uint64_t)vt[0x300 / 8];
            if (g < base || g > base + 0x2000000 || s < base || s > base + 0x2000000) continue;
            float v[4] = {};
            ((GetV)g)(body, v);
            if (i == 0 && cur0) std::memcpy(cur0, v, 16);
            if (zero) { v[0] = v[1] = 0.f; } else { v[0] = vx; v[1] = vy; }
            ((SetV)s)(body, v);
            ++done;
        }
        return done;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}
constexpr size_t kMaxPoseBodies = Link::PerPacket(sizeof(NpcPoseHeader), 48); static_assert(kMaxPoseBodies >= 19);
constexpr size_t kWalkPerPacket = Link::PerPacket(sizeof(NpcWalkHeader), sizeof(NpcWalkEntry)), kWalkMost = 6 * kWalkPerPacket; static_assert(kWalkPerPacket > 8 && kWalkPerPacket < 256);
 constexpr uint64_t kPoseTxMs = 0;
bool LimbBodies(uint8_t* h, void**& arr, uint32_t& n) {
    if (!h) return false;
    uint8_t* p1 = *(uint8_t**)(h + 0xa8); if (!p1) return false;
    uint8_t* c = *(uint8_t**)(p1 + 0x68); if (!c) return false;
    const uint64_t cap = *(uint64_t*)(c + 0x18);
    if (((cap >> 62) & 1) == 0) { arr = *(void***)(c + 8); n = (uint32_t)((*(uint8_t**)(c + 0x10) - (uint8_t*)arr) >> 3); }
    else { arr = (void**)(c + 8); n = (uint32_t)(cap & 0xff); }
    return arr && n > 0 && n <= 64;
}
uint8_t* LimbsOf(ZActor* a) { return a ? *(uint8_t**)((uint8_t*)a + 0x68) : nullptr; }
bool PoseBodies(ZActor* a, void**& arr, uint32_t& n) { return LimbBodies(LimbsOf(a), arr, n); }
using GetTfFn = void(*)(void*, SMatrix*); using SetTfFn = void(*)(void*, const SMatrix*); using SetVelFn = void(*)(void*, const float*);
bool PoseSlots(void* body, GetTfFn& g, SetTfFn& s, SetVelFn& sv) {
    void** vt = *(void***)body; if (!vt) return false;
    const uint64_t base = (uint64_t)GetModuleHandleA(nullptr), lim = base + 0x2000000;
    const uint64_t a = (uint64_t)vt[2], b = (uint64_t)vt[7], c = (uint64_t)vt[0x300 / 8];
    if (a < base || a > lim || b < base || b > lim || c < base || c > lim) return false;
    g = (GetTfFn)a; s = (SetTfFn)b; sv = (SetVelFn)c; return true;
}
int ReadPose(ZActor* a, float out[kMaxPoseBodies][12]) {
    __try {
        void** arr; uint32_t n; if (!PoseBodies(a, arr, n)) return 0;
        if (n > kMaxPoseBodies) n = (uint32_t)kMaxPoseBodies;
        for (uint32_t i = 0; i < n; ++i) {
            GetTfFn g; SetTfFn s; SetVelFn sv; if (!arr[i] || !PoseSlots(arr[i], g, s, sv)) return -1;
            SMatrix m; g(arr[i], &m); float* o = out[i];
            o[0] = m.XAxis.x; o[1] = m.XAxis.y; o[2] = m.XAxis.z; o[3] = m.YAxis.x; o[4] = m.YAxis.y; o[5] = m.YAxis.z;
            o[6] = m.ZAxis.x; o[7] = m.ZAxis.y; o[8] = m.ZAxis.z; o[9] = m.Trans.x; o[10] = m.Trans.y; o[11] = m.Trans.z;
        }
        uint32_t zero = 0;
        for (uint32_t i = 0; i < n; ++i) if (std::fabs(out[i][9]) + std::fabs(out[i][10]) + std::fabs(out[i][11]) < 1e-4f) ++zero;
        if (zero * 2 >= n) return -3;
        for (uint32_t i = 0; i < n; ++i) for (int k = 0; k < 12; ++k) if (!(std::fabs(out[i][k]) < 5000.0f)) return -4;
        return (int)n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}
void SpinOf(void* body, const float* v) { const uint64_t b = (uint64_t)GetModuleHandleA(nullptr), f = (*(uint64_t**)body)[0x310 / 8]; if (f == b + 0x111b220_rva) ((void(*)(void*, const float*))f)(body, v); }
int DriveBodies(ZActor* a, bool on) {
    __try {
        void** arr; uint32_t n; if (!PoseBodies(a, arr, n)) return 0;
        const uint64_t b = (uint64_t)GetModuleHandleA(nullptr); int done = 0; const float z[4] = {};
        for (uint32_t i = 0; i < n; ++i) {
            if (!arr[i]) continue; uint64_t* vt = *(uint64_t**)arr[i]; if (vt[0xb0 / 8] != b + 0x111b330_rva || vt[0xb8 / 8] != b + 0x10f5300_rva) continue;
            const int type = ((int(*)(void*))vt[0xb8 / 8])(arr[i]) & 3; if (type != (on ? 1 : 2)) continue;
            ((void(*)(void*, int, uint8_t))vt[0xb0 / 8])(arr[i], on ? 2 : 1, 0); ++done;
            if (!on) { GetTfFn g; SetTfFn s; SetVelFn sv; if (PoseSlots(arr[i], g, s, sv)) { sv(arr[i], z); SpinOf(arr[i], z); } }
        }
        return done;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
inline float Lerp(float cur, float to, float a) { return cur + (to - cur) * a; }
int ApplyPose(ZActor* a, const float tgt[][12], uint32_t tn, float alpha) {
    __try {
        void** arr; uint32_t n; if (!PoseBodies(a, arr, n)) return 0;
        if (n > tn) n = tn;
        for (uint32_t i = 0; i < n; ++i) {
            GetTfFn g; SetTfFn s; SetVelFn sv; if (!arr[i] || !PoseSlots(arr[i], g, s, sv)) return -1;
            SMatrix m; g(arr[i], &m); const float* t = tgt[i];

            m.XAxis.x = Lerp(m.XAxis.x, t[0], alpha); m.XAxis.y = Lerp(m.XAxis.y, t[1], alpha); m.XAxis.z = Lerp(m.XAxis.z, t[2], alpha);
            m.YAxis.x = Lerp(m.YAxis.x, t[3], alpha); m.YAxis.y = Lerp(m.YAxis.y, t[4], alpha); m.YAxis.z = Lerp(m.YAxis.z, t[5], alpha);
            m.ZAxis.x = Lerp(m.ZAxis.x, t[6], alpha); m.ZAxis.y = Lerp(m.ZAxis.y, t[7], alpha); m.ZAxis.z = Lerp(m.ZAxis.z, t[8], alpha);
            m.Trans.x = Lerp(m.Trans.x, t[9], alpha); m.Trans.y = Lerp(m.Trans.y, t[10], alpha); m.Trans.z = Lerp(m.Trans.z, t[11], alpha);
            s(arr[i], &m);
            const float z[4] = {}; sv(arr[i], z); SpinOf(arr[i], z);
        }
        return (int)n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}
int HoldBodies(ZActor* a, uint8_t mode) {
    __try {
        void** arr; uint32_t n; if (!PoseBodies(a, arr, n)) return 0;
        if (n > kMaxPoseBodies) n = (uint32_t)kMaxPoseBodies;
        const uint64_t base = (uint64_t)GetModuleHandleA(nullptr), lim = base + 0x2000000;
        int done = 0;
        for (uint32_t i = 0; i < n; ++i) {
            if (!arr[i]) continue;
            void** vt = *(void***)arr[i]; if (!vt) continue;
            const uint64_t f = (uint64_t)vt[0xc0 / 8];
            if (f < base || f > lim) continue;
            ((void(*)(void*, uint8_t))f)(arr[i], mode);
            ++done;
        }
        return done;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}
constexpr int kMaxBones = 400;
using BoneFn = void*(*)(void*, float*, int);
struct Calib { bool frozen = false, ok = false; uint32_t samples = 0; int nb = 0, nbones = 0; std::vector<float> mean, m2, lastBones; float lastBody[kMaxPoseBodies][12] = {}; int bone[kMaxPoseBodies] = {}; float off[kMaxPoseBodies][12] = {}; };
std::unordered_map<uint64_t, Calib> g_Calib;
bool ReadBones(ZActor* a, float (*out)[12], int& n) {
    __try {
        uint8_t* lk = (uint8_t*)NpcPoseMesh(a); if (!lk) return false;
        void** vt = *(void***)lk; if (!vt) return false;
        const uint64_t base = (uint64_t)GetModuleHandleA(nullptr), lim = base + 0x2000000, f = (uint64_t)vt[0x3f0 / 8];
        if (f < base || f > lim) return false;
        if (!(*(uint8_t*)(lk + 0x314) & 1)) { static uint32_t s_N = 0; if (s_N++ < 3) FileLog("[GL-NPC] bones: linked entity has no valid pose (flag +0x314 bit0 clear)"); return false; }
        uint8_t* pb = *(uint8_t**)(lk + 0x228); if (!pb) { static uint32_t s_N = 0; if (s_N++ < 3) FileLog("[GL-NPC] bones: no pose buffer at +0x228"); return false; }
        n = *(int*)(pb + 0x10); if (n <= 0 || n > kMaxBones) { static uint32_t s_N = 0; if (s_N++ < 3) FileLog("[GL-NPC] bones: bad bone count %d", n); return false; }
        for (int j = 0; j < n; ++j) {
            float t[12]; ((BoneFn)f)(lk, t, j);
            for (int k = 0; k < 12; ++k) { if (!(std::fabs(t[k]) < 5000.0f)) { static uint32_t s_N = 0; if (s_N++ < 3) FileLog("[GL-NPC] bones: bone %d transform not finite/sane", j); return false; } out[j][k] = t[k]; }
        }
        static uint32_t s_Ok = 0; if (s_Ok++ == 0) FileLog("[GL-NPC] bones: read %d bone world transforms (bone0 at %.2f,%.2f,%.2f)", n, out[0][9], out[0][10], out[0][11]);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { static uint32_t s_N = 0; if (s_N++ < 3) FileLog("[GL-NPC] bones: access fault reading the linked entity"); return false; }
}
inline void OffsetOf(const float* W, const float* B, float* O) {
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) O[i * 3 + j] = W[i * 3] * B[j * 3] + W[i * 3 + 1] * B[j * 3 + 1] + W[i * 3 + 2] * B[j * 3 + 2];
    const float d[3] = { W[9] - B[9], W[10] - B[10], W[11] - B[11] };
    for (int j = 0; j < 3; ++j) O[9 + j] = d[0] * B[j * 3] + d[1] * B[j * 3 + 1] + d[2] * B[j * 3 + 2];
}
inline void Compose(const float* O, const float* B, float* W) {
    for (int i = 0; i < 3; ++i) for (int j = 0; j < 3; ++j) W[i * 3 + j] = O[i * 3] * B[j] + O[i * 3 + 1] * B[3 + j] + O[i * 3 + 2] * B[6 + j];
    for (int j = 0; j < 3; ++j) W[9 + j] = O[9] * B[j] + O[10] * B[3 + j] + O[11] * B[6 + j] + B[9 + j];
}
void CalibSample(uint64_t key, St& st) {
    float body[kMaxPoseBodies][12]; const int nb = ReadPose(st.a, body); if (nb <= 0) return;
    static float bones[kMaxBones][12]; int n = 0; if (!ReadBones(st.a, bones, n)) return;
    Calib& c = g_Calib[key]; if (c.frozen) return;
    if (c.nb != nb || c.nbones != n) { c.nb = nb; c.nbones = n; c.samples = 0; c.mean.assign((size_t)nb * n * 3, 0.f); c.m2.assign((size_t)nb * n, 0.f); }
    ++c.samples; const float inv = 1.0f / (float)c.samples;
    std::memcpy(c.lastBody, body, (size_t)nb * 48); c.lastBones.assign(&bones[0][0], &bones[0][0] + (size_t)n * 12);
    for (int i = 0; i < nb; ++i) for (int j = 0; j < n; ++j) {
        float o[12]; OffsetOf(body[i], bones[j], o);
        float* mu = &c.mean[((size_t)i * n + j) * 3]; float s = 0;
        for (int k = 0; k < 3; ++k) { const float d = o[9 + k] - mu[k]; mu[k] += d * inv; s += d * (o[9 + k] - mu[k]); }
        c.m2[(size_t)i * n + j] += s;
    }
}
bool CalibFreeze(uint64_t key, St& st) {
    auto it = g_Calib.find(key); if (it == g_Calib.end()) { FileLog("[GL-NPC] carry calibration: no samples for key=%016llx", (unsigned long long)key); return false; }
    Calib& c = it->second; if (c.frozen) return c.ok;
    c.frozen = true; c.ok = false; if (c.samples < 1 || c.nb <= 0) return false;
    float (*body)[12] = c.lastBody; const int nb = c.nb; int n = c.nbones;
    if (nb <= 0 || n <= 0 || (int)c.lastBones.size() != n * 12) { FileLog("[GL-NPC] carry calibration: no stored pose pair (%d bodies, %d bones)", nb, n); return false; }
    float (*bones)[12] = (float (*)[12])c.lastBones.data();
    int good = 0; float worst = 0;
    for (int i = 0; i < nb; ++i) {
        int best = -1; float bs = 1e9f, bvar = 0, bdist = 0;
        for (int j = 0; j < n; ++j) {
            const float* mu = &c.mean[((size_t)i * n + j) * 3]; const float var = c.m2[(size_t)i * n + j] / (float)c.samples, dist = std::sqrt(mu[0] * mu[0] + mu[1] * mu[1] + mu[2] * mu[2]);
            const float score = var + 0.002f * dist; if (score < bs) { bs = score; best = j; bvar = var; bdist = dist; }
        }
        c.bone[i] = best; OffsetOf(body[i], bones[best], c.off[i]);
        const float rms = std::sqrt(bvar); if (rms < 0.03f) ++good; if (rms > worst) worst = rms;
        if (i < 24) FileLog("[GL-NPC] carry calibration body %d -> bone %d (rms scatter %.3f m, offset %.2f m)", i, best, rms, bdist);
    }
    c.ok = good * 4 >= nb * 3;
    FileLog("[GL-NPC] carry calibration key=%016llx: %d bodies, %d bones, %u samples, %d/%d bodies rigid (worst %.3f m) -> %s", (unsigned long long)key, nb, n, c.samples, good, nb, worst, c.ok ? "OK, animated skeleton will be streamed" : "REJECTED (arc fallback on the peer)");
    return c.ok;
}
int ComposeCarry(St& st, const Calib& c, float out[kMaxPoseBodies][12]) {
    static float bones[kMaxBones][12]; int n = 0; if (!ReadBones(st.a, bones, n) || n != c.nbones) return 0;
    for (int i = 0; i < c.nb; ++i) Compose(c.off[i], bones[c.bone[i]], out[i]);
    return c.nb;
}
struct PoseRx { std::vector<uint8_t> data; uint64_t atMs; };
std::unordered_map<uint64_t, PoseRx> g_PoseRx;
uint32_t g_PoseTx = 0, g_PoseApplied = 0;
void SendPoseBuf(const NpcSendFn& send, uint64_t key, const float (*m)[12], int n, bool final_, const char* why, bool carry);
void SendPose(const NpcSendFn& send, uint64_t key, St& st, bool final_, const char* why) {
    float m[kMaxPoseBodies][12]; const int n = ReadPose(st.a, m);
    if (n <= 0) { if (st.poseLogN++ < 4) FileLog("[GL-NPC] pose tx skipped (%s): read %d", why, n); return; }
    SendPoseBuf(send, key, m, n, final_, why, false);
}
void SendPoseBuf(const NpcSendFn& send, uint64_t key, const float (*m)[12], int n, bool final_, const char* why, bool carry) {
    uint8_t buf[sizeof(NpcPoseHeader) + kMaxPoseBodies * 48];
    NpcPoseHeader h{}; h.Key = key; h.Seq = ++g_Seq; h.Count = (uint8_t)n; h.Final = final_ ? 1 : 0; h.Pad[0] = carry ? 1 : 0;
    std::memcpy(buf, &h, sizeof h); std::memcpy(buf + sizeof h, m, (size_t)n * 48);
    ++g_PoseTx;
    if (final_ || g_PoseTx <= 4) FileLog("[GL-NPC] tx pose%s (%s) key=%016llx, %d rigid bodies, root (%.2f,%.2f,%.2f)", final_ ? " FINAL" : "", why, (unsigned long long)key, n, m[0][9], m[0][10], m[0][11]);
    send(PacketType::NpcPose, buf, sizeof h + (size_t)n * 48, final_);
}
uint8_t* HeroCtl();
uint64_t EntityKeyOfObj(void* obj);
std::unordered_map<uint64_t, uint64_t> g_Lift;
void LiftBegin(uint64_t key, uint64_t ms) { g_Lift[key] = ms + 9000; NpcPoseWatch(key, Pose::kTouched, 9000); }
void LiftEnd(uint64_t key) { if (g_Lift.erase(key)) NpcPoseUnwatch(key, Pose::kTouched); }
const uint32_t kMoveDump = 0x1e3bc98_rva, kMoveRail = 0x1e3be68_rva, kMoveLedge = 0x1e3ce68_rva;
bool ClipRootSeh(uint64_t& key, float* m) {
    __try {
        uint8_t* h = HeroCtl(); uint8_t* mv = h ? *(uint8_t**)(h + 0xAA0) : nullptr; if (!mv) return false;
        const uint64_t vt = *(uint64_t*)mv - (uint64_t)GetModuleHandleA(nullptr); if (vt != kMoveDump && vt != kMoveRail && vt != kMoveLedge) return false;
        void* a = *(void**)(mv + 0x50); const uint8_t* clip = *(const uint8_t* const*)(mv + 0x68); if (!a || !clip) return false;
        key = EntityKeyOfObj(a); std::memcpy(m, clip + 0x60, 64);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    float len = 0.f; for (int i = 0; i < 16; ++i) if (!std::isfinite(m[i]) || std::fabs(m[i]) > 1e6f) return false;
    for (int i = 0; i < 3; ++i) len += m[i] * m[i]; return len > 0.9f && len < 1.1f;
}
void LiftStep() {
    static uint64_t told = 0; uint64_t key = 0; float m[16];
    const bool have = !g_Lift.empty() && ClipRootSeh(key, m) && g_Lift.count(key);
    if (told && (!have || told != key)) { NpcPoseClip(told, nullptr); told = 0; }
    if (have) { NpcPoseClip(key, m); told = key; }
}
void OverEdgeStep(uint64_t ms) {
    static uint64_t cur = 0; uint64_t key = 0;
    __try {
        uint8_t* h = HeroCtl(); uint8_t* mv = h ? *(uint8_t**)(h + 0xAA0) : nullptr; const uint64_t vt = mv ? *(uint64_t*)mv - (uint64_t)GetModuleHandleA(nullptr) : 0;
        if (vt == kMoveRail || vt == kMoveLedge) if (void* a = *(void**)(mv + 0x50)) key = EntityKeyOfObj(a);
    } __except (EXCEPTION_EXECUTE_HANDLER) { key = 0; }
    if (key == cur) return;
    if (cur) { LiftEnd(cur); const auto i = g_St.find(cur); if (i != g_St.end()) { i->second.carryUntil = 0; i->second.streamUntil = ms + 6000; i->second.settleAt = ms + 6000; } g_Calib.erase(cur); FileLog("[GL-NPC] over the edge: the body fell, streaming the ragdoll"); }
    cur = key; if (!key) return;
    const auto i = g_St.find(key); if (i == g_St.end()) return;
    i->second.carryUntil = 0; LiftBegin(key, ms);
    FileLog("[GL-NPC] over the edge: body=%016llx, streaming the whole pose", (unsigned long long)key);
}
const uint32_t kLimp = 0xe29510_rva; constexpr uint8_t kLimpIs[] = { 0x48,0x8b,0xc4,0x55,0x48,0x8d,0x68,0xa1,0x48,0x81,0xec,0xf0,0x00,0x00,0x00 };
using LimpFn = void(*)(uint8_t*, uint8_t); LimpFn o_Limp = nullptr; std::mutex g_LimpMu; std::unordered_map<const void*, uint64_t> g_LimpAt;
int Launch(uint8_t* h, const float* v) {
    __try {
        void** arr; uint32_t n; if (!LimbBodies(h, arr, n)) return 0; const uint64_t base = (uint64_t)GetModuleHandleA(nullptr); const float z[4] = {}; int done = 0;
        for (uint32_t i = 0; i < n; ++i) { if (!arr[i] || (*(uint64_t**)arr[i])[0x300 / 8] != base + 0x111afa0_rva) continue; ((SetVelFn)(*(uint64_t**)arr[i])[0x300 / 8])(arr[i], v); SpinOf(arr[i], z); ++done; }
        return done;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
bool AlreadyLimp(uint8_t* h) { __try { const uint8_t* r = *(uint8_t**)(h + 0xa8); return !r || r[0x30]; } __except (EXCEPTION_EXECUTE_HANDLER) { return true; } }
struct FallTrace { uint64_t key = 0, ms = 0, roseMs = 0, limpMs = 0; size_t n = 0; float z = 0.f, mid = 0.f, top = 0.f, rose = 0.f; bool shown = false; const char* how = ""; std::string line; };
std::vector<FallTrace> g_FallTrace; std::vector<std::pair<const void*, bool>> g_LimpNew; constexpr uint32_t kTraceMs[] = { 0, 30, 60, 100, 150, 200, 300, 400, 550, 700, 900, 1200, 1500 };
bool BodyHeights(ZActor* a, float& mid, float& top) {
    float p[16][3]; if (!NpcPoseRead(a, p, 16)) return false; mid = 0.f; top = -1e9f;
    for (const auto& b : p) { if (!(std::fabs(b[2]) < 1e6f)) return false; mid += b[2] / 16.f; top = std::max(top, b[2]); } return true;
}
void TraceFall(uint64_t key, const St& st, uint64_t ms, const char* how, bool limp, bool shown) {
    static uint32_t told = 0; for (auto& t : g_FallTrace) if (t.key == key) { if (limp && !t.limpMs) t.limpMs = ms; t.shown |= shown; return; }
    if (told >= 200 || g_FallTrace.size() >= 24) return; FallTrace t; float at[3]; if (!BodyPos(st.ref, at) || !BodyHeights(st.a, t.mid, t.top)) return;
    ++told; t.key = key; t.ms = ms; t.z = at[2]; t.how = how; t.shown = shown; t.limpMs = limp ? ms : 0; g_FallTrace.push_back(std::move(t));
}
void TraceStep(uint64_t ms) {
    std::vector<std::pair<const void*, bool>> fresh; { std::lock_guard<std::mutex> l(g_LimpMu); fresh.swap(g_LimpNew); }
    for (const auto& [h, shown] : fresh) for (auto& [key, st] : g_St) { const void* mine = nullptr; __try { mine = st.a && ms - st.seenMs < 1000 ? LimbsOf(st.a) : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) {} if (mine == h) { TraceFall(key, st, ms, st.downByPeer ? "went down in the other game" : "goes limp", true, shown); break; } }
    for (auto it = g_FallTrace.begin(); it != g_FallTrace.end();) {
        FallTrace& t = *it; const auto s = g_St.find(t.key); const uint64_t age = ms - t.ms; float mid = 0.f, top = 0.f; const bool there = s != g_St.end() && s->second.a && ms - s->second.seenMs < 1500 && BodyHeights(s->second.a, mid, top);
        if (there && mid - t.mid > t.rose) { t.rose = mid - t.mid; t.roseMs = age; }
        if (there && t.n < std::size(kTraceMs) && age >= kTraceMs[t.n]) { while (t.n < std::size(kTraceMs) && age >= kTraceMs[t.n]) ++t.n; char b[40]; snprintf(b, sizeof b, "%s%llu ms %.2f/%.2f", t.line.empty() ? "" : ", ", (unsigned long long)age, mid - t.z, top - t.z); t.line += b; }
        if (there && age < kTraceMs[std::size(kTraceMs) - 1] + 40) { ++it; continue; }
        if (t.limpMs || t.rose > 0.15f) {
            char nm[64] = "gone"; int mode = -1; float force = 0.f; if (there) { Name(s->second.a, nm, sizeof nm); __try { const uint8_t* an = *(const uint8_t* const*)((const uint8_t*)s->second.a + 0x80); if (an) { mode = *(const int*)(an + 0xe4); force = *(const float*)(an + 0xfc); } } __except (EXCEPTION_EXECUTE_HANDLER) {} }
            char limp[40] = "never limp"; if (t.limpMs) snprintf(limp, sizeof limp, "limp after %llu ms", (unsigned long long)(t.limpMs - t.ms));
            FileLog("[GL-FALL] '%s' %s, %s until then, %s: rose %.2f m after %llu ms | middle/top over the floor: %s | mode %d, strength %.2f, %u frames started from the shown pose, still shown %.2f", nm, t.how, t.shown ? "shown from the other game" : "run here", limp, t.rose, (unsigned long long)t.roseMs, t.line.c_str(), mode, force, NpcPoseLed(t.key), NpcPoseWeight(t.key));
        }
        it = g_FallTrace.erase(it);
    }
}
void H_Limp(uint8_t* h, uint8_t moving) {
    alignas(16) float v[4] = {}; const bool fresh = h && !AlreadyLimp(h), known = fresh && NpcPoseFall(h, v), ours = moving && known;
    if (fresh) { std::lock_guard<std::mutex> l(g_LimpMu); if (g_LimpNew.size() < 64) g_LimpNew.push_back({ h, known }); }
    o_Limp(h, ours ? 0 : moving); if (!ours) return;
    const int n = Launch(h, v); { std::lock_guard<std::mutex> l(g_LimpMu); g_LimpAt[h] = GetTickCount64(); }
    static std::atomic<uint32_t> told{ 0 }; if (told++ < 120) FileLog("[GL-FALL] somebody who was shown from the other game goes limp: %d parts start at the %.1f m/s they were moving at", n, std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]));
}
void InstallLimp() {
    static bool tried = false; if (tried) return; tried = true;
    o_Limp = (LimpFn)InstallNearHook(kLimp, kLimpIs, sizeof kLimpIs, (void*)&H_Limp); FileLog("[GL-FALL] start of a fall exe+0x%X %s", kLimp, o_Limp ? "hooked" : "prologue MISMATCH");
}
bool CleanStart(ZActor* a, uint64_t ms) { std::lock_guard<std::mutex> l(g_LimpMu); const uint8_t* h = nullptr; __try { h = LimbsOf(a); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } const auto i = g_LimpAt.find(h); return i != g_LimpAt.end() && ms - i->second < 5000; }
int TameBodies(ZActor* a, float& fastest, bool hold) {
    __try {
        void** arr; uint32_t n; if (!PoseBodies(a, arr, n)) return 0; if (n > kMaxPoseBodies) n = (uint32_t)kMaxPoseBodies;
        const uint64_t base = (uint64_t)GetModuleHandleA(nullptr); float v[kMaxPoseBodies][3] = {};
        for (uint32_t i = 0; i < n; ++i) {
            if (!arr[i]) return 0; uint64_t* vt = *(uint64_t**)arr[i]; if (vt[0x2f0 / 8] != base + 0x111adc0_rva || vt[0x300 / 8] != base + 0x111afa0_rva || vt[0xb8 / 8] != base + 0x10f5300_rva) return 0;
            if ((((int(*)(void*))vt[0xb8 / 8])(arr[i]) & 3) != 1) return 0;
            alignas(16) float o[4] = {}; ((void*(*)(void*, float*))vt[0x2f0 / 8])(arr[i], o); for (int k = 0; k < 3; ++k) { if (!(std::fabs(o[k]) < 1e5f)) return 0; v[i][k] = o[k]; }
        }
        const Fall::Speed s = Fall::Whole(v, (int)n); fastest = std::max(fastest, std::max(s.side, s.up));
        if (!hold || !Fall::Tame(v, (int)n)) return 0;
        for (uint32_t i = 0; i < n; ++i) { alignas(16) const float o[4] = { v[i][0], v[i][1], v[i][2], 0.f }; ((SetVelFn)(*(uint64_t**)arr[i])[0x300 / 8])(arr[i], o); }
        return (int)n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
void FallStep(uint64_t ms) {
    for (auto& [key, st] : g_St) {
        if (!st.a || st.state == kUp && !st.downSinceMs) { st.tamed = 0; st.fastest = 0.f; continue; }
        if (st.tamed & 2) continue;
        if (st.downSinceMs && ms - st.downSinceMs >= Fall::kWatchMs) {
            st.tamed |= 2; if (st.fastest <= 0.f) continue;
            static uint32_t n = 0; if (n++ < 200) { char nm[64]; Name(st.a, nm, sizeof nm); FileLog("[GL-FALL] '%s' fell at up to %.1f m/s%s%s", nm, st.fastest, st.tamed & 1 ? ", held back" : "", st.downByPeer ? " (went down in the other game)" : ""); }
            continue;
        }
        if (Fall::Watch(st.downByPeer ? st.downSinceMs : st.mixedMs, st.downSinceMs, ms) && !st.drag && !st.rdrag && !st.driven && TameBodies(st.a, st.fastest, !CleanStart(st.a, ms)) > 0) st.tamed |= 1;
    }
}
void PoseSendStep(uint64_t ms, const NpcSendFn& send) {
    OverEdgeStep(ms); LiftStep(); FallStep(ms); TraceStep(ms);
    for (auto& [key, st] : g_St) {
        if (!st.a || !st.known || ms - st.seenMs > 1000 || st.state == kUp) continue;
        bool alive = true; if (!ReadAlive(st.a, alive) || alive) continue;
        if (g_Lift.count(key)) { st.settleAt = 0; st.streamUntil = 0; continue; }
        if (!st.rdrag && ms >= st.carryUntil) {
            if (st.drag || (st.downSinceMs && ms - st.downSinceMs < 4000)) CalibSample(key, st);
            else {
                static std::unordered_map<uint64_t, uint64_t> s_RestAt; uint64_t& last = s_RestAt[key];
                const auto ci = g_Calib.find(key); const uint32_t have = ci == g_Calib.end() ? 0u : ci->second.samples;
                if (have < 4 && ms - last >= 500) { last = ms; CalibSample(key, st); }
            }
        }
        if (!st.rdrag && ms < st.carryUntil) {
            st.settleAt = 0;
            auto ci = g_Calib.find(key);
            if (ci != g_Calib.end() && ci->second.ok) {
                float m[kMaxPoseBodies][12]; const int n = ComposeCarry(st, ci->second, m);
                if (n > 0) { static uint64_t s_LogMs = 0; if (ms - s_LogMs >= 400) { s_LogMs = ms; FileLog("[GL-NPC] tx carry pose key=%016llx, %d bodies, root (%.2f,%.2f,%.2f)", (unsigned long long)key, n, m[0][9], m[0][10], m[0][11]); } SendPoseBuf(send, key, m, n, false, "carry", true); }
            }
            continue;
        }
        if (st.drag && !st.rdrag) {
            if (ms - st.poseTxMs >= kPoseTxMs) { st.poseTxMs = ms; SendPose(send, key, st, false, "dragging"); }
            st.settleAt = 0;
        } else if (st.settleAt && ms >= st.settleAt && !st.rdrag) { st.settleAt = 0; st.streamUntil = 0; SendPose(send, key, st, true, "settled"); }
        else if (st.streamUntil && ms < st.streamUntil && !st.rdrag && ms - st.poseTxMs >= kPoseTxMs) { st.poseTxMs = ms; SendPose(send, key, st, false, "falling"); }
    }
}
bool ContainerPos(void* c, float out[3]) {
    __try {
        ZEntityRef r; EntityOf(c, r);
        for (int i = 0; r && i < 8; ++i) { if (BodyPos(r, out)) return true; r = r.GetLogicalParent(); }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
int ShiftBodies(ZActor* a, const float delta[3], float root[3]) {
    __try {
        void** arr; uint32_t n; if (!PoseBodies(a, arr, n)) return 0;
        for (uint32_t i = 0; i < n; ++i) {
            GetTfFn g; SetTfFn s; SetVelFn sv; if (!arr[i] || !PoseSlots(arr[i], g, s, sv)) return -1;
            SMatrix m; g(arr[i], &m);
            if (i == 0) { root[0] = m.Trans.x; root[1] = m.Trans.y; root[2] = m.Trans.z; }
            m.Trans.x += delta[0]; m.Trans.y += delta[1]; m.Trans.z += delta[2];
            s(arr[i], &m); const float z[4] = {}; sv(arr[i], z);
        }
        return (int)n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}
void TeleportStep(uint64_t ms) {
    for (auto& [key, st] : g_St) {
        if (!st.tp || !st.a) continue;
        st.poseActive = false; st.pull = false;
        if (st.tpHold && st.state == kUp) st.tpHold = false;
        if (!st.tpHold && st.poseKin && !st.rdrag) { HoldBodies(st.a, 1); st.poseKin = false; }
        if (ms > st.tpUntil && !st.tpHold) { float cur[4] = {}; const int z = PullBodies(st.a, 0, 0, true, cur); st.tp = false; FileLog("[GL-NPC] container teleport ends (%d rigid bodies released)", z); continue; }
        if (ms > st.tpUntil) st.tpUntil = ms + 1000;
        float cur[3] = {}; float probe[3] = {}; const float zero[3] = {};
        if (ShiftBodies(st.a, zero, cur) <= 0) continue;
        if (!st.tpFrom) { st.tpFrom = true; std::memcpy(st.tpSrc, cur, 12); }
        float f = st.tpDur ? (float)(ms - st.tpStart) / (float)st.tpDur : 1.0f; if (f < 0.f) f = 0.f; if (f > 1.f) f = 1.f;
        const float arc = std::sin(f * 3.14159265f) * 0.45f;
        const float tx = st.tpSrc[0] + (st.tpPos[0] - st.tpSrc[0]) * f, ty = st.tpSrc[1] + (st.tpPos[1] - st.tpSrc[1]) * f, tz = st.tpSrc[2] + (st.tpPos[2] + 0.35f - st.tpSrc[2]) * f + arc;
        const float d[3] = { tx - cur[0], ty - cur[1], tz - cur[2] };
        const int n = ShiftBodies(st.a, d, probe);
        static uint32_t s_Log = 0; if (s_Log++ < 4) FileLog("[GL-NPC] container teleport: %d rigid bodies, root (%.2f,%.2f,%.2f) -> (%.2f,%.2f,%.2f)", n, cur[0], cur[1], cur[2], st.tpPos[0], st.tpPos[1], st.tpPos[2] + 0.35f);
    }
}
void CarryFallbackStep(uint64_t ms) {
    for (auto& [key, st] : g_St) {
        if (!st.carryWait || ms < st.carryWait) continue;
        st.carryWait = 0; if (st.carryGot || !st.a) continue;
        st.tp = true; st.tpFrom = false; st.tpStart = ms; st.tpDur = 1500; st.tpUntil = ms + 1500 + 2500; st.pull = false; st.poseActive = false;
        FileLog("[GL-NPC] no carry stream arrived -> arc fallback to the container");
    }
}
void PoseApplyStep(uint64_t ms) {
    { std::lock_guard<std::mutex> l(g_Mu);
      for (auto it = g_PoseRx.begin(); it != g_PoseRx.end();) {
        auto sit = g_St.find(it->first);
        const NpcPoseHeader* h = (const NpcPoseHeader*)it->second.data.data();
        if (sit == g_St.end() || !sit->second.a || ms - sit->second.seenMs > 1000 || sit->second.state == kUp) {
            if (!h->Final || ms - it->second.atMs > kPendingTtlMs) it = g_PoseRx.erase(it); else ++it;
            continue;
        }
        St& st = sit->second;
        if (IsHost() && !h->Pad[0] && Fall::KeepsOwn(st.downByPeer, st.downSinceMs, ms, st.rdrag || st.carryGot)) { st.poseSeq = h->Seq; it = g_PoseRx.erase(it); continue; }
        if (st.carryAnim || (st.tpHold && h->Pad[0])) { st.poseSeq = h->Seq;    if (h->Final) it = g_PoseRx.erase(it); else ++it; continue; }
        if (h->Seq != st.poseSeq) {
            st.poseSeq = h->Seq; st.poseN = (uint8_t)std::min<size_t>(h->Count, kMaxPoseBodies);
            std::memcpy(st.poseTgt, it->second.data.data() + sizeof(NpcPoseHeader), (size_t)st.poseN * 48);
            if (!st.poseActive) { st.poseLogN = 0; FileLog("[GL-NPC] rx pose stream starts, %u rigid bodies%s", (unsigned)st.poseN, h->Final ? " (final)" : ""); }
            if (h->Pad[0] && !st.carryGot && !st.tpHold) { st.carryGot = true; FileLog("[GL-NPC] rx carry: the body follows the other player's hands into the container"); }
            else if (!h->Pad[0] && st.carryGot && !st.tpHold) st.carryGot = false;
            st.poseActive = true; st.pull = false; st.poseUntil = ms + (h->Final ? 1500 : 700);
        }
        if (h->Final) it = g_PoseRx.erase(it); else ++it;
      }
    }
    for (auto& [key, st] : g_St) {
        if (st.driven && st.a && (!st.poseActive || st.drag || st.rdrag || st.carryGot || st.carryAnim || st.tp || st.tpHold)) { DriveBodies(st.a, false); st.driven = false; }
        if (!st.poseActive || !st.a || st.carryAnim) continue;
        if (ms > st.poseUntil) {
            if (st.poseKin) { HoldBodies(st.a, 1); st.poseKin = false; }
            if (st.driven) { DriveBodies(st.a, false); st.driven = false; }
            float cur[4] = {}; const int z = PullBodies(st.a, 0, 0, true, cur); st.poseActive = false; st.carryGot = false;
            FileLog("[GL-NPC] rx pose stream ends (%d rigid bodies released)", z); continue;
        }
        if (st.rdrag || st.carryGot) {
            if (!st.poseKin) { const int h = HoldBodies(st.a, 3); st.poseKin = h > 0; if (st.poseKin) FileLog("[GL-NPC] drag hold: %d rigid bodies set to the game's grab motion (0x1e)", h); }
        } else if (st.poseKin) { HoldBodies(st.a, 1); st.poseKin = false; FileLog("[GL-NPC] drag hold released, ragdoll is dynamic again"); }
        if (!st.rdrag && !st.carryGot && !st.drag && !st.tp && !st.tpHold) { const int d = DriveBodies(st.a, true); if (d > 0) { if (!st.driven) FileLog("[GL-NPC] fall: %d parts follow the other copy, the physics leave them alone", d); st.driven = true; } }
        const int r = ApplyPose(st.a, st.poseTgt, st.poseN, st.rdrag || st.carryGot ? 1.f : 0.55f); ++g_PoseApplied;
        if (st.poseLogN++ < 3) FileLog("[GL-NPC] rx pose applied to %d rigid bodies (target root (%.2f,%.2f,%.2f))", r, st.poseTgt[0][9], st.poseTgt[0][10], st.poseTgt[0][11]);
    }
}
void PullStep(uint64_t ms) {
    for (auto& [key, st] : g_St) {
        if (!st.pull || !st.a || st.poseActive) continue;
        float pos[3] = {};
        const bool have = BodyPos(st.ref, pos);
        float dx = st.tgt[0] - pos[0], dy = st.tgt[1] - pos[1]; const float dist = std::sqrt(dx * dx + dy * dy);
        const bool stop = !have || ms > st.pullUntil || (dist < 0.12f && !st.rdrag);
        float cur[4] = {}; int n;
        if (stop) {
            n = PullBodies(st.a, 0, 0, true, cur); st.pull = false;
            FileLog("[GL-NPC] pull end: body at (%.2f,%.2f,%.2f), target (%.2f,%.2f,%.2f), %.2f m left, %d rigid bodies", pos[0], pos[1], pos[2], st.tgt[0], st.tgt[1], st.tgt[2], dist, n);
            continue;
        }
        const float spd = std::min(6.f, dist * 6.f), k = dist > 0.001f ? spd / dist : 0.f;
        n = PullBodies(st.a, dx * k, dy * k, false, cur);
        if (st.pullN++ < 6) FileLog("[GL-NPC] pull: dist %.2f m, v=(%.2f,%.2f,%.2f,%.2f) before -> (%.2f,%.2f), %d rigid bodies", dist, cur[0], cur[1], cur[2], cur[3], dx * k, dy * k, n);
    }
}
int SetBodyHidden(ZActor* a, bool hidden) {
    if (!g_SetHiddenTried) {
        g_SetHiddenTried = true;
        const uint8_t* p = (const uint8_t*)GetModuleHandleA(nullptr) + kSetHiddenRva;
        bool ok = false; __try { ok = std::memcmp(p, kSetHiddenPrologue, sizeof kSetHiddenPrologue) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (!ok) ok = GhostTrace::OriginalMatches(kSetHiddenRva, kSetHiddenPrologue, sizeof kSetHiddenPrologue);
        if (ok) { g_SetHidden = (SetHiddenFn)p; FileLog("[GL-NPC] SetBodyHidden exe+0x%X verified", kSetHiddenRva); }
        else FileLog("[GL-NPC] SetBodyHidden exe+0x%X prologue mismatch -> hide sync unavailable", kSetHiddenRva);
    }
    if (!g_SetHidden) return -1;
    __try { g_SetHidden(a, hidden ? 1 : 0); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

const uint32_t kNudeRva = 0x1528b0_rva, kDressRva = 0x152a40_rva;
constexpr uint8_t kNudePrologue[24] = { 0x40,0x56,0x48,0x83,0xec,0x40,0x48,0x8b,0xf1,0x48,0x81,0xc1,0x58,0x03,0x00,0x00,0x48,0x8b,0x01,0xff,0x50,0x58,0x84,0xc0 };
constexpr uint8_t kDressPrologue[24] = { 0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xec,0x40,0x48,0x8b,0xf1,0x48,0x8b,0x89,0x90,0x00,0x00,0x00,0x48,0x85,0xc9,0x74 };
using ActorFn = void(*)(ZActor*);
ActorFn g_Nude = nullptr, g_Dress = nullptr; bool g_NudeTried = false;
ActorFn Verified(uint32_t rva, const uint8_t* ex, size_t n, const char* what) {
    const uint8_t* p = (const uint8_t*)GetModuleHandleA(nullptr) + rva;
    bool ok = false; __try { ok = std::memcmp(p, ex, n) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (!ok) ok = GhostTrace::OriginalMatches(rva, ex, n);
    FileLog("[GL-NPC] %s exe+0x%X %s", what, rva, ok ? "verified" : "prologue MISMATCH -> unavailable");
    return ok ? (ActorFn)p : nullptr;
}
int CallActorFn(ActorFn fn, ZActor* a) { if (!fn) return -1; __try { fn(a); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
int SetNude(ZActor* a, bool nude) {
    if (!g_NudeTried) { g_NudeTried = true; g_Nude = Verified(kNudeRva, kNudePrologue, sizeof kNudePrologue, "SetNude"); g_Dress = Verified(kDressRva, kDressPrologue, sizeof kDressPrologue, "Dress"); }
    return CallActorFn(nude ? g_Nude : g_Dress, a);
}

struct Snap { ZActor* a; uint64_t key; ZEntityRef ref; };
Snap g_Snap[2048];
constexpr size_t kCrowdByte = 0x117b; constexpr uint8_t kCrowdBit = 0x02;
uint32_t g_StandIns = 0;
size_t TakeSnapshot() {
    size_t out = 0; uint32_t standIns = 0;
    __try {
        auto& list = Globals::ActorManager->m_activatedActors;
        const size_t n = list.size(); if (n > 2048) return 0;
        for (size_t i = 0; i < n; ++i) {
            ZActor* a = list[i].m_pInterfaceRef; if (!a) continue;
            if (((const uint8_t*)a)[kCrowdByte] & kCrowdBit) { ++standIns; continue; }
            const uint64_t key = EntityKey(list[i].m_entityRef); if (!key) continue;
            g_Snap[out].a = a; g_Snap[out].key = key; g_Snap[out].ref = list[i].m_entityRef; ++out;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; }
    g_StandIns = standIns; return out;
}
void SendState(const NpcSendFn& send, uint64_t key, uint8_t state, ZActor* a, const char* what) {
    NpcStatePayload p{}; p.Key = key; p.State = state; p.Seq = ++g_Seq; ++g_Tx;
    char nm[64]; Name(a, nm, sizeof nm);
    FileLog("[GL-NPC] tx %s '%s' key=%016llx", what, nm, (unsigned long long)key);
    send(PacketType::NpcState, &p, sizeof(p), true);
}
const uint32_t kContVtRva = 0x1e09978_rva, kContInitSlot = 10, kContInitRva = 0x501070_rva, kContEnterRva = 0x675330_rva, kContEndRva = 0x675790_rva;
const uint32_t kFnTickReg = 0x501110_rva, kFnAnimA = 0x13f8ff0_rva, kFnAnimB = 0x4c380_rva, kFnAnimC = 0x13f72b0_rva, kFnPin = 0xf457a0_rva, kFnDumpReg = 0x500310_rva, kFnActorIn = 0x15c3f0_rva,
                   kFnDump = 0x500900_rva, kFnIface = 0xf19a30_rva, kPinOpening = 0x1d4a5e4_rva, kPinGate = 0x22d2b29_rva, kEmptyVariant = 0x2363870_rva, kTypeActorIface = 0x4634020_rva;
struct FnSig { uint32_t rva; uint8_t b[10]; };
const FnSig kSigs[] = {
    { kFnTickReg, { 0x48,0x8b,0xc4,0x48,0x89,0x58,0x08,0x48,0x89,0x70 } }, { kFnAnimA, { 0x40,0x55,0x57,0x41,0x56,0x48,0x8b,0xec,0x48,0x83 } },
    { kFnAnimB, { 0x40,0x53,0x57,0x48,0x83,0xec,0x38,0x48,0x8b,0xd9 } }, { kFnAnimC, { 0x40,0x53,0x48,0x83,0xec,0x40,0x48,0x83,0xb9,0x48 } },
    { kFnPin, { 0x48,0x89,0x6c,0x24,0x18,0x56,0x57,0x41,0x56,0x48 } }, { kFnDumpReg, { 0x40,0x53,0x48,0x83,0xec,0x30,0x8b,0x81,0x10,0x01 } },
    { kFnActorIn, { 0x40,0x56,0x48,0x83,0xec,0x30,0x48,0x89,0x5c,0x24 } }, { kFnDump, { 0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18 } },
    { kFnIface, { 0x48,0x89,0x5c,0x24,0x08,0x48,0x8b,0x01,0x4c,0x8b } },
};
struct ContMsg { uint8_t kind; uint64_t ck, ak; uint64_t atMs; uint8_t shown = 0; };
constexpr uint8_t kContOpen = 1, kContDump = 2;
std::vector<void*> g_Conts; std::vector<ContMsg> g_ContTx, g_ContRx; std::mutex g_ContMu;
using ContInitFn = void(*)(void*); ContInitFn o_ContInit = nullptr;
bool g_ContOk = false, g_ContTried = false, g_PinOk = true;
uint8_t* ExeBase() { return (uint8_t*)GetModuleHandleA(nullptr); }
void H_ContInit(void* c) { o_ContInit(c); std::lock_guard<std::mutex> l(g_ContMu); for (void* p : g_Conts) if (p == c) return; g_Conts.push_back(c); }
uint64_t EntityKeyOfObj(void* obj) {
    __try {
        ZEntityRef r; return EntityOf(obj, r) ? EntityKey(r) : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
bool ContainerVerify() {
    if (g_ContTried) return g_ContOk;
    g_ContTried = true; bool ok = true;
    __try { for (const FnSig& s : kSigs) { const uint8_t* p = ExeBase() + s.rva; const bool jmp = p[0] == 0xE9 || (p[0] == 0xFF && p[1] == 0x25) || (p[0] == 0x48 && p[1] == 0xB8) || p[0] == 0x68;
        const bool m = std::memcmp(p, s.b, sizeof s.b) == 0 || GhostTrace::OriginalMatches(s.rva, s.b, sizeof s.b) || (s.rva == kFnPin && jmp); if (!m) { FileLog("[GL-NPC] exe+0x%X bytes now: %02X %02X %02X %02X %02X %02X", s.rva, p[0], p[1], p[2], p[3], p[4], p[5]); if (s.rva == kFnPin) g_PinOk = false; else ok = false; FileLog("[GL-NPC] container replay: exe+0x%X prologue MISMATCH%s", s.rva, s.rva == kFnPin ? " (pin signal skipped, replay continues)" : ""); } } }
    __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    g_ContOk = ok; FileLog("[GL-NPC] container replay %s", ok ? "verified" : "UNAVAILABLE");
    return ok;
}
void* FindContainer(uint64_t key) {
    std::lock_guard<std::mutex> l(g_ContMu);
    for (void* c : g_Conts) {
        __try { if (*(void**)c != ExeBase() + kContVtRva) continue; } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        if (EntityKeyOfObj(c) == key) return c;
    }
    return nullptr;
}
void FirePin(void* c, uint32_t pin) {
    if (!g_PinOk || !*(ExeBase() + kPinGate)) return;
    uint8_t* e = (uint8_t*)c + 8; if (*e & 1) e += (*(int64_t*)e >> 1);
    uint8_t payload[16]; std::memcpy(payload, ExeBase() + kEmptyVariant, 16);
    using PinFn = void(*)(void*, uint32_t, void*); ((PinFn)(ExeBase() + kFnPin))(e, pin, payload);
}
int OpenContainer(void* c) {
    if (!ContainerVerify()) return -1;
    __try {
        uint8_t* b = (uint8_t*)c; if (*(void**)c != ExeBase() + kContVtRva) return -1;
        if ((*(uint32_t*)(b + 0x18) & 0xfffffffbu) != 0) return 0;
        using F1 = void(*)(void*); using F2 = void(*)(void*, int); using F3 = void(*)(void*, int*);
        ((F1)(ExeBase() + kFnTickReg))(c);
        uint8_t* a = *(uint8_t**)(b + 0x48); *(uint32_t*)(b + 0x18) = 3;
        if (((a[0x150] >> 1) & 1) == 0) { ((F2)(ExeBase() + kFnAnimA))(a, 0); a = *(uint8_t**)(b + 0x48); }
        int five = 5; ((F3)(ExeBase() + kFnAnimB))(a + 0x158, &five); ((F1)(ExeBase() + kFnAnimC))(a);
        FirePin(c, *(uint32_t*)(ExeBase() + kPinOpening));
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_ContOk = false; return 0; }
}
int DumpIntoContainer(void* c, ZActor* actor, uint64_t heroEnt) {
    if (!ContainerVerify() || !heroEnt) return -1;
    __try {
        using IfaceFn = void*(*)(void*, const void*); using F2 = void(*)(void*, uint64_t*);
        ZEntityRef ar, cr; EntityOf(actor, ar); EntityOf(c, cr);
        uint64_t a0 = *(uint64_t*)&ar, c0 = *(uint64_t*)&cr;
        uint64_t arg[2] = { a0, a0 ? (uint64_t)((IfaceFn)(ExeBase() + kFnIface))((void*)a0, ExeBase() + kTypeActorIface) : 0 };
        ((F2)(ExeBase() + kFnDumpReg))(c, arg);
        uint64_t in[2] = { c0, (uint64_t)c };
        ((F2)(ExeBase() + kFnActorIn))((void*)actor, in);
        *((uint8_t*)actor + 0x1178) &= 0x7f;
        uint64_t d[2] = { heroEnt, (uint64_t)actor };
        ((F2)(ExeBase() + kFnDump))(c, d);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_ContOk = false; return 0; }
}
void SendBody(const NpcSendFn& send, uint64_t key, uint8_t msg, ZActor* a, const float pos[3], bool reliable, const char* what) {
    NpcStatePayload p{}; p.Key = key; p.State = msg; std::memcpy(p.Pos, pos, 12); p.Seq = ++g_Seq; ++g_Tx;
    if (reliable) { char nm[64]; Name(a, nm, sizeof nm); FileLog("[GL-NPC] tx %s '%s' key=%016llx pos=(%.2f,%.2f,%.2f)", what, nm, (unsigned long long)key, pos[0], pos[1], pos[2]); }
    send(PacketType::NpcState, &p, sizeof(p), reliable);
}

uint8_t* BlameAlloc(uint8_t* t) { return NearPages::Take(t); }
uint8_t* EmitBytes(uint8_t* p, const void* b, size_t n) { std::memcpy(p, b, n); return p + n; }
bool PatchRel32(uint8_t* site, int n, uint8_t* stub) {
    const intptr_t rel = (intptr_t)stub - (intptr_t)(site + 5);
    if (rel > 0x7fffffffLL || rel < -0x80000000LL) return false;
    DWORD old = 0;
    if (!VirtualProtect(site, (SIZE_T)n, PAGE_EXECUTE_READWRITE, &old)) return false;
    uint8_t buf[16]; std::memset(buf, 0x90, n); buf[0] = 0xE9;
    const int32_t r = (int32_t)rel; std::memcpy(buf + 1, &r, 4); std::memcpy(site, buf, n);
    VirtualProtect(site, (SIZE_T)n, old, &old);
    FlushInstructionCache(GetCurrentProcess(), site, n);
    return true;
}
void InstallBlameDetours() {
    static bool tried = false;
    if (tried) return;
    tried = true;
    uint8_t* base = ExeBase();
    uint8_t* counter = base + 0x8218b4_rva;
    uint8_t* seen = base + 0x821b6e_rva;
    const uint8_t cExp[8] = { 0x41,0xFF,0x84,0x24,0x1C,0x02,0x00,0x00 };
    bool match = false, readable = false;
    __try { int32_t to; std::memcpy(&to, seen + 1, 4); match = std::memcmp(counter, cExp, 8) == 0 && seen[0] == 0xE8 && seen + 5 + to == base + 0x17dde0_rva; readable = true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { match = false; }
    if (!match) {
        if (!readable) FileLog("[GL-NPC] peer-kill blame sites unreadable");
        else FileLog("[GL-NPC] peer-kill blame sites mismatch (counter %02X %02X %02X %02X %02X %02X %02X %02X, seen %02X %02X %02X %02X %02X)",
            counter[0], counter[1], counter[2], counter[3], counter[4], counter[5], counter[6], counter[7], seen[0], seen[1], seen[2], seen[3], seen[4]);
        return;
    }
    uint8_t* page = BlameAlloc(counter);
    if (!page) { FileLog("[GL-NPC] peer-kill blame: no executable page near the behaviour"); return; }
    const uint8_t callabs[] = { 0xFF,0x15,0x02,0x00,0x00,0x00, 0xEB,0x08 };
    const uint8_t jmpq[] = { 0xFF,0x25,0x00,0x00,0x00,0x00 };
    const uint64_t fn = (uint64_t)&PeerBlameActor;
    uint8_t* p = page;
    const uint8_t saves[] = { 0x50,0x51,0x52,0x41,0x50,0x41,0x51,0x41,0x52,0x41,0x53, 0x48,0x83,0xEC,0x28, 0x49,0x8B,0x4D,0x08 };
    p = EmitBytes(p, saves, sizeof saves);
    p = EmitBytes(p, callabs, sizeof callabs);
    p = EmitBytes(p, &fn, 8);
    const uint8_t restore[] = { 0x48,0x83,0xC4,0x28, 0x41,0x5B,0x41,0x5A,0x41,0x59,0x41,0x58, 0x5A,0x59,0x58, 0x84,0xC0 };
    p = EmitBytes(p, restore, sizeof restore);
    uint8_t* jnz = p; const uint8_t jcc[] = { 0x75,0x00 }; p = EmitBytes(p, jcc, 2);
    const uint8_t inc[] = { 0x41,0xFF,0x84,0x24,0x1C,0x02,0x00,0x00 };
    p = EmitBytes(p, inc, sizeof inc);
    p = EmitBytes(p, jmpq, sizeof jmpq);
    const uint64_t back = (uint64_t)(counter + 8); p = EmitBytes(p, &back, 8);
    const int skipDisp = (int)(p - (jnz + 2));
    if (skipDisp < 0 || skipDisp > 127) { FileLog("[GL-NPC] peer-kill blame stub is too long to branch (%d)", skipDisp); return; }
    jnz[1] = (uint8_t)skipDisp;
    p = EmitBytes(p, jmpq, sizeof jmpq);
    const uint64_t skipTo = (uint64_t)(base + 0x8219b0_rva); p = EmitBytes(p, &skipTo, 8);

    p = page + 256;
    const uint8_t head[] = { 0x48,0x83,0xEC,0x10, 0xF3,0x0F,0x7F,0x14,0x24, 0x51,0x52, 0x48,0x83,0xEC,0x20, 0x49,0x8B,0x4D,0x08 };
    p = EmitBytes(p, head, sizeof head);
    p = EmitBytes(p, callabs, sizeof callabs);
    p = EmitBytes(p, &fn, 8);
    const uint8_t mid[] = { 0x48,0x83,0xC4,0x20, 0x5A,0x59, 0xF3,0x0F,0x6F,0x14,0x24, 0x48,0x83,0xC4,0x10, 0x84,0xC0 };
    p = EmitBytes(p, mid, sizeof mid);
    uint8_t* jnz2 = p; p = EmitBytes(p, jcc, 2);
    p = EmitBytes(p, callabs, sizeof callabs);
    const uint64_t orig = (uint64_t)(base + 0x17dde0_rva); p = EmitBytes(p, &orig, 8);
    p = EmitBytes(p, jmpq, sizeof jmpq);
    const uint64_t back2 = (uint64_t)(seen + 5); p = EmitBytes(p, &back2, 8);
    const int seenDisp = (int)(p - (jnz2 + 2));
    if (seenDisp < 0 || seenDisp > 127) { FileLog("[GL-NPC] peer-kill seen stub is too long to branch (%d)", seenDisp); return; }
    jnz2[1] = (uint8_t)seenDisp;
    const uint8_t zero[] = { 0x31,0xC0 };
    p = EmitBytes(p, zero, 2);
    p = EmitBytes(p, jmpq, sizeof jmpq);
    p = EmitBytes(p, &back2, 8);
    FlushInstructionCache(GetCurrentProcess(), page, 512);
    const bool pc = PatchRel32(counter, 8, page);
    const bool ps = PatchRel32(seen, 5, page + 256);
    FileLog("[GL-NPC] peer-kill blame %s (counter exe+0x8218B4 %s, seen-check exe+0x821B6E %s)", (pc && ps) ? "hooked" : "PARTIAL", pc ? "hooked" : "FAILED", ps ? "hooked" : "FAILED");
}
}

void NpcSyncOnClearScene_Closets();
void NpcSeqClear();
void NpcOrderClear();
void NpcTensionClear();
void NpcDumpRootClear();
void NpcSyncOnClearScene() {
    ClearPeerBlame(); NpcPoseClear(); g_PoseCheckAt = 0;
    { std::lock_guard<std::mutex> guard(g_ContMu); g_ContTx.clear(); g_ContRx.clear(); g_Conts.clear(); }
    NpcSyncOnClearScene_Closets(); NpcSeqClear(); NpcOrderClear(); NpcTensionClear(); NpcDumpRootClear();
    std::lock_guard<std::mutex> l(g_Mu);
    { std::lock_guard<std::mutex> lw(g_WkMu); g_Wk.clear(); g_WkSent.clear(); g_WkRx.clear(); g_PeerHeroMs = 0; }
    { std::lock_guard<std::mutex> lo(g_NpcOwnMu); g_NpcOwn.clear(); issued.clear(); failAt.clear(); ownerRefresh.clear(); walkSeq.clear(); ownerSeq.clear(); epochs.clear(); g_Word.clear(); g_HuntMs[0] = g_HuntMs[1] = 0; }
    g_PeerLive.store(0, std::memory_order_release);
    { std::lock_guard<std::mutex> ll(g_LocoMu); g_LocoByAnim.clear(); } g_LocoByKey.clear();
    for (auto& kv : g_St) {
        if (kv.second.poseKin && kv.second.a) { HoldBodies(kv.second.a, 1); kv.second.poseKin = false; }
        if (kv.second.dumpSeq) NpcSeqRelease(kv.second.dumpSeq);
    }
    g_St.clear(); g_Pending.clear(); g_PoseRx.clear(); g_Baselined = false; g_PacOk = g_AliveOk = true; g_LastScan = 0; g_DiagTotal = 0;
    snprintf(g_Status, sizeof g_Status, "idle");
}
uint64_t NpcSyncActorKey(const void* a) { if (a) for (const auto& [k, s] : g_St) if (s.a == a) return k; return 0; }
uint64_t NpcSyncKeyOf(const ZEntityRef& who) { if (who) for (const auto& [k, s] : g_St) if (s.ref == who) return k; return 0; }
bool NpcSyncActorRef(uint64_t key, ZEntityRef& out) { const auto s = g_St.find(key); if (s == g_St.end() || !s->second.a) return false; out = s->second.ref; return (bool)out; }
bool NpcSyncPeerAt(float at[3]) { return ReadPeer(at); }
bool NpcSyncShown(const ZEntityRef& who) { if (who) for (const auto& [k, t] : g_Twin) if (const auto s = g_St.find(k); s != g_St.end() && s->second.ref == who) return true; return false; }
bool NpcSyncSent(const ZEntityRef& who) { if (who) for (const uint64_t k : g_Streamed) if (const auto s = g_St.find(k); s != g_St.end() && s->second.ref == who) return true; return false; }
bool NpcSyncLetGo(const ZEntityRef& who, bool weapons) {
    if (who) for (const auto& [k, t] : g_Twin) if (const auto s = g_St.find(k); s != g_St.end() && s->second.ref == who && s->second.a == t.a) { bool alive = false; return ReadAlive(t.a, alive) && alive && EmptyHands(t.a, weapons); }
    return false;
}
static bool PlaceOf(const ZEntityRef& ref, float m[16]) {
    __try { ZEntityRef r = ref; auto* sp = r ? r.QueryInterface<ZSpatialEntity>() : nullptr; if (!sp) return false; const SMatrix w = sp->GetObjectToWorldMatrix(); std::memcpy(m, &w, 64); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void NpcSyncList(std::vector<NpcInfo>& out) {
    out.clear(); const uint64_t ms = GetTickCount64();
    for (const auto& [k, s] : g_St) {
        if (!s.a || ms - s.seenMs > 2000) continue; NpcInfo i{}; if (!PlaceOf(s.ref, i.m)) continue;
        i.key = k; i.actor = s.a; i.state = s.state; i.mode = (int8_t)AiMode(s.a); i.shown = NpcSyncShown(s.a); i.guard = IsGuard(s.a); i.tension = ReadTension(s.a); Name(s.a, i.name, sizeof i.name); out.push_back(i);
    }
}
void* NpcSyncDownActor(uint64_t key, uint64_t* ref) {
    const auto s = g_St.find(key); if (s == g_St.end() || !s->second.a || !s->second.known || GetTickCount64() - s->second.seenMs > 1000) return nullptr;
    bool alive = true; if (s->second.state == kUp || !ReadAlive(s->second.a, alive) || (s->second.state == kDead && alive)) return nullptr;
    if (ref) std::memcpy(ref, &s->second.ref, 8); return s->second.a;
}
const char* NpcSyncStatus() { return g_Status; }

void NpcSyncOnPacket(const uint8_t* body, size_t len) {
    if (len < sizeof(NpcStatePayload)) return;
    NpcStatePayload p; std::memcpy(&p, body, sizeof(p));
    ++g_Rx;
    std::lock_guard<std::mutex> l(g_Mu);
    g_Pending.push_back({ p, GetTickCount64() }); if (p.State == 1 || p.State == 2) g_HitUntil = GetTickCount64() + 700;
}

void NpcSyncOnEntityNoLock(void* refPtr);
namespace {
const uint32_t kClVtRva = 0x1e09570_rva, kClVt2Rva = 0x1e09608_rva, kClEnterSlot = 10, kClExitSlot = 11, kClEnterRva = 0x502e20_rva, kClExitRva = 0x502f50_rva,
                   kClTypeId = 0x463ef58_rva , kFnSeek = 0x13f7470_rva, kClThr = 0x1fc226c_rva, kClDt = 0x1fc21a8_rva, kHeroList = 0x316a990_rva, kHeroMgr = 0x31a1410_rva, kHeroTypeId = 0x4633618_rva;
constexpr uint8_t kSigSeek[10] = { 0x40,0x53,0x48,0x83,0xec,0x20,0xf3,0x0f,0x59,0x0d }, kSigEnter[10] = { 0x40,0x57,0x48,0x83,0xec,0x30,0x48,0x89,0x5c,0x24 }, kSigExit[10] = { 0x41,0x54,0x48,0x83,0xec,0x40,0x48,0x89,0x5c,0x24 };
struct ClRec { void* comp; uint64_t key; };
struct ClMsg { uint8_t kind; uint64_t key; float peek; uint64_t atMs; float look = 0; };
std::vector<ClRec> g_Closets; std::vector<ClMsg> g_ClTx, g_ClRx; std::mutex g_ClMu;
using ClFn = void(*)(void*); ClFn o_ClEnter = nullptr, o_ClExit = nullptr;
std::atomic<void*> g_ClCur{ nullptr };
bool g_ClReplay = false, g_ClOk = false, g_ClTried = false;
void* g_ClRxComp = nullptr; float g_ClRxTgt = 0, g_ClRxCur = 0; uint64_t g_ClRxAt = 0, g_ClTxAt = 0; float g_ClTxLast = -1, g_ClTxLookLast = -1, g_ClRxLookTgt = 0, g_ClRxLookCur = 0; int g_ClLogN = 0; uint64_t g_ClDriveAt = 0;
const uint32_t kClVt3Rva = 0x1e0a3b0_rva, kCeEnterRva = 0x4fa720_rva, kCeExitRva = 0x4fa950_rva, kCeDriveRva = 0x4fb270_rva, kCeInRva = 0x4faa90_rva, kCeOutRva = 0x4faaf0_rva;
bool PatchSlot(uint32_t rva, uint32_t want, void* hook, void** orig);
using CeInFn = void(*)(void*, char); CeInFn o_CeIn = nullptr; ClFn o_CeOut = nullptr; std::atomic<void*> g_CeMine{ nullptr };
void CeTell(void* t, uint8_t kind) { if (g_CeMine.load() != t) return; if (kind == 5) g_CeMine = nullptr; std::lock_guard<std::mutex> l(g_ClMu); g_ClTx.push_back({ kind, (uint64_t)t, 0, GetTickCount64() }); }
void H_CeIn(void* t, char b) { o_CeIn(t, b); CeTell(t, 4); }
void H_CeOut(void* t) { o_CeOut(t); CeTell(t, 5); }
struct CeGuest { void* c = nullptr; uint64_t in = 0, out = 0, left = 0; bool inside = false; }; std::vector<CeGuest> g_CeGuest;
CeGuest& GuestOf(void* c) { for (CeGuest& g : g_CeGuest) if (g.c == c) return g; g_CeGuest.push_back({ c }); return g_CeGuest.back(); }
inline bool IsCe(void* c) { __try { return c && *(void**)c == ExeBase() + kClVt3Rva; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool g_CeOk = false, g_CeTried = false;
bool CeVerify() {
    if (g_CeTried) return g_CeOk; g_CeTried = true;
    __try { void** vt = (void**)(ExeBase() + kClVt3Rva); g_CeOk = vt[10] == ExeBase() + kCeEnterRva && vt[11] == ExeBase() + kCeExitRva; } __except (EXCEPTION_EXECUTE_HANDLER) { g_CeOk = false; }
    FileLog("[GL-NPC] crate (ZClosetEntity) replay %s", g_CeOk ? "verified (vtable slots 10/11)" : "UNAVAILABLE (vtable slots moved)");
    return g_CeOk;
}
bool ClosetVerify() {
    if (g_ClTried) return g_ClOk;
    g_ClTried = true; bool ok = ContainerVerify();
    __try {
        auto chk = [&](uint32_t rva, const uint8_t* b) { const bool m = std::memcmp(ExeBase() + rva, b, 10) == 0 || GhostTrace::OriginalMatches(rva, b, 10); if (!m) { ok = false; FileLog("[GL-NPC] closet: exe+0x%X prologue MISMATCH", rva); } };
        chk(kFnSeek, kSigSeek); chk(kClEnterRva, kSigEnter); chk(kClExitRva, kSigExit);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    g_ClOk = ok; FileLog("[GL-NPC] closet replay %s", ok ? "verified" : "UNAVAILABLE");
    return ok;
}
int ScanClosetsInner() {
    int found = 0; uint32_t seen = 0;
    __try {
        if (!Globals::EntityManager) return -2;
        auto& inf = Globals::EntityManager->m_Entities.m_info; if (!inf.m_pBuckets || !inf.m_pNodes) return -2;
        for (uint32_t i = 0; i < inf.m_nBuckets; ++i) {
            uint32_t idx = inf.m_pBuckets[i];
            while (idx != UINT32_MAX) {
                auto& n = inf.m_pNodes[idx]; ++seen; ZEntityRef& ref = n.m_data.second;
                if (*(void**)&ref) { const size_t before = g_Closets.size(); NpcSyncOnEntityNoLock(&ref); if (g_Closets.size() > before) ++found; }
                idx = (uint32_t)n.m_iNext;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-NPC] closet scan FAULT after %u entities", seen); }
    FileLog("[GL-NPC] closet scan: %u entities walked, %d new closets, %zu registered", seen, found, g_Closets.size());
    return found;
}
int ScanClosets(uint64_t ms) {
    static uint64_t lastScan = 0; if (ms - lastScan < 3000) return -1; lastScan = ms;
    std::lock_guard<std::mutex> l(g_ClMu); return ScanClosetsInner();
}void* FindClosetByKey(uint64_t key) { std::lock_guard<std::mutex> l(g_ClMu); for (const ClRec& r : g_Closets) if (r.key == key) return r.comp; return nullptr; }
uint64_t ClosetKeyOf(void* t) {
    for (int pass = 0; pass < 2; ++pass) {
        { std::lock_guard<std::mutex> l(g_ClMu); for (const ClRec& r : g_Closets) if (r.comp == t) return r.key; }
        if (pass == 0) ScanClosets(GetTickCount64());
    }
    __try { if (*(void**)((uint8_t*)t + 8) == ExeBase() + kClVt2Rva) return EntityKeyOfObj((uint8_t*)t + 8); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return 0;
}
uint8_t* HeroCtl() {
    __try {
        uint8_t* B = ExeBase(); const uint64_t cnt = *(uint64_t*)(B + kHeroList + 0x10); void** begin; void** end;
        if ((cnt >> 62) & 1) { begin = (void**)(B + kHeroList); end = begin + (cnt & 0xff); } else { begin = *(void***)(B + kHeroList); end = *(void***)(B + kHeroList + 8); }
        for (void** p = begin; p != end; ++p) {
            uint8_t* obj = (uint8_t*)*p; if (!obj) continue; uint8_t* l7 = *(uint8_t**)(obj + 0x50); bool match = (l7 == nullptr);
            if (!match) {
                void* mgr = *(void**)(*(uint8_t**)(B + kHeroMgr) + 8); void** vt = *(void***)mgr; uint8_t tmp[16] = {};
                const uint64_t* id = ((const uint64_t*(*)(void*, void*))vt[400 / 8])(mgr, tmp); match = id && *id == *(uint64_t*)(l7 + 0x58);
            }
            if (!match) continue;
            void* c = *(void**)(obj + 0xa8); if (!c) return nullptr;
            using IfaceFn = void*(*)(void*, const void*); return (uint8_t*)((IfaceFn)(B + kFnIface))(c, B + kHeroTypeId);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return nullptr;
}
void DescribeHeroes(uint64_t ms) {
    static uint64_t last = 0; static int runs = 0; if (runs >= 10 || ms - last < 15000) return; last = ms; ++runs;
    uint8_t* B = ExeBase(); using IfaceFn = void*(*)(void*, const void*); uint8_t* local = HeroCtl();
    auto dump = [&](const char* tag, int i, uint8_t* comp) {
        __try {
            if (!comp) { FileLog("[GL-AVATAR] %s %d: no hero component", tag, i); return; }
            uint8_t* vt = *(uint8_t**)comp; uint8_t* cur = *(uint8_t**)(comp + 0xAA0); int type = cur ? *(int*)(cur + 0x28) : -1;
            FileLog("[GL-AVATAR] %s %d: hero component %p vtable exe+0x%llX local=%d movement type %d class exe+0x%llX", tag, i, comp, (unsigned long long)(vt - B), comp == local ? 1 : 0, type,
                    cur ? (unsigned long long)(*(uint8_t**)cur - B) : 0ull);
        } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-AVATAR] %s %d: fault reading hero component %p", tag, i, comp); }
    };
    __try {
        const uint64_t cnt = *(uint64_t*)(B + kHeroList + 0x10); void** begin; void** end;
        if ((cnt >> 62) & 1) { begin = (void**)(B + kHeroList); end = begin + (cnt & 0xff); } else { begin = *(void***)(B + kHeroList); end = *(void***)(B + kHeroList + 8); }
        int i = 0;
        for (void** p = begin; p != end && i < 8; ++p, ++i) {
            uint8_t* obj = (uint8_t*)*p; if (!obj) { FileLog("[GL-AVATAR] list %d: null", i); continue; }
            void* ent = *(void**)(obj + 0xa8); uint8_t* comp = ent ? (uint8_t*)((IfaceFn)(B + kFnIface))(ent, B + kHeroTypeId) : nullptr;
            FileLog("[GL-AVATAR] list %d: entry %p netplayer %p entity %p", i, obj, *(void**)(obj + 0x50), ent); dump("list", i, comp);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-AVATAR] hero list walk faulted"); }
    __try {
        uint64_t w[2] = {};
        if (GhostTrace::GhostCharacter(&w[0], &w[1]) && w[0]) {
            uint8_t* comp = (uint8_t*)((IfaceFn)(B + kFnIface))((void*)w[0], B + kHeroTypeId);
            FileLog("[GL-AVATAR] ghost character entity %p iface %p", (void*)w[0], (void*)w[1]); dump("ghost", 0, comp);
        } else FileLog("[GL-AVATAR] ghost character argument not captured yet");
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-AVATAR] ghost character query faulted"); }
}
float ReadPeek() {
    __try { uint8_t* h = HeroCtl(); if (!h) return -1; uint8_t* m = *(uint8_t**)(h + 0x13b0); if (!m) return -1; uint8_t* s = *(uint8_t**)(m + 0x2e8); return s ? *(float*)(s + 0x310) : -1; } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
void ClosetSeek(void* comp, float peek) {
    __try {
        uint8_t* b = (uint8_t*)comp; uint8_t* a = *(uint8_t**)(b + 0x80); if (!a) return;
        using F1 = void(*)(void*); using F2 = void(*)(void*, int); using F3 = void(*)(void*, int*); using FS = void(*)(void*, float);
        const float thr = *(float*)(ExeBase() + kClThr), dt = *(float*)(ExeBase() + kClDt); float t;
        const bool inited = ((a[0x150] >> 1) & 1) != 0;
        if (peek <= thr) { if (!inited) return; t = 0; }
        else {
            if (!inited) { ((F2)(ExeBase() + kFnAnimA))(a, 0); int five = 5; ((F3)(ExeBase() + kFnAnimB))(*(uint8_t**)(b + 0x80) + 0x158, &five); ((F1)(ExeBase() + kFnAnimC))(*(void**)(b + 0x80)); a = *(uint8_t**)(b + 0x80); }
            t = (float)(*(int64_t*)(a + 0xa0)) * dt * peek;
        }
        ((FS)(ExeBase() + kFnSeek))(a, t);
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_ClOk = false; FileLog("[GL-NPC] closet seek FAULT -> disabled"); }
}
void H_ClEnter(void* t) { o_ClEnter(t); if (g_ClReplay) return; g_ClCur = t; std::lock_guard<std::mutex> l(g_ClMu); g_ClTx.push_back({ 1, (uint64_t)t, 0, GetTickCount64() }); }
void H_ClExit(void* t) { o_ClExit(t); if (g_ClReplay) return; if (g_ClCur == t) g_ClCur = nullptr; std::lock_guard<std::mutex> l(g_ClMu); g_ClTx.push_back({ 2, (uint64_t)t, 0, GetTickCount64() }); }
const uint32_t kHideMoveVt = 0x1e43130_rva;
void ClosetPoll(uint64_t ms) {
    static bool s_in = false; static uint64_t s_lastLog = 0;
    bool inHide = false; uint8_t* mv = nullptr;
    __try { uint8_t* h = HeroCtl(); if (h) { mv = *(uint8_t**)(h + 0xAA0); inHide = mv && *(uint8_t**)mv == ExeBase() + kHideMoveVt; } } __except (EXCEPTION_EXECUTE_HANDLER) { inHide = false; }
    if (inHide == s_in) return;
    s_in = inHide;
    if (inHide) {
        void* comp = nullptr; uint64_t key = 0;
        __try {
            uint8_t* ent = *(uint8_t**)(mv + 0x58); uint8_t* ic = *(uint8_t**)(mv + 0x60);
            if (ent) key = EntityKey(ZEntityRef((ZEntityType**)ent));
            if (ic && *(void**)ic == ExeBase() + kClVt2Rva) comp = ic - 8;
            else if (ic && (*(void**)ic == ExeBase() + kClVtRva || *(void**)ic == ExeBase() + kClVt3Rva)) comp = ic;
            if (ms - s_lastLog > 500) { s_lastLog = ms; FileLog("[GL-NPC] hero enters a hiding spot: entity=%p iface=%p vt=exe+0x%llX comp=%p key=%016llx", ent, ic, ic ? (unsigned long long)(*(uint8_t**)ic - ExeBase()) : 0ull, comp, (unsigned long long)key); }
        } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-NPC] hero enters a hiding spot: movement read FAULT"); }
        if (!comp || !key) return;
        { std::lock_guard<std::mutex> l(g_ClMu);
          bool have = false; for (ClRec& r : g_Closets) if (r.key == key) { r.comp = comp; have = true; }
          if (!have) g_Closets.push_back({ comp, key });
          if (g_ClCur.load() == comp) return;
          g_ClCur = comp; g_ClTx.push_back({ 1, (uint64_t)comp, 0, ms }); }
    } else {
        void* cur = g_ClCur.load(); if (!cur) return;
        FileLog("[GL-NPC] hero leaves the hiding spot");
        g_ClCur = nullptr; std::lock_guard<std::mutex> l(g_ClMu); g_ClTx.push_back({ 2, (uint64_t)cur, 0, ms });
    }
}
float ReadLook(void* comp) {
    __try {
        uint8_t* h = HeroCtl(); if (!h) return 0; uint8_t* m = *(uint8_t**)(h + 0x13b0); if (!m) return 0; uint8_t* s = *(uint8_t**)(m + 0x2e8); if (!s) return 0;
        const bool a = *((uint8_t*)comp + 0x24) == 0; const float d = *(float*)(s + (a ? 0x218 : 0x214)); if (d == 0.f) return 0;
        return *(float*)(s + (a ? 0x350 : 0x34c)) / d;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
void CeDrive(void* c, float dt, float peek, float look) {
    uint8_t* s = nullptr; float s34c = 0, s350 = 0; bool patched = false;
    __try {
        uint8_t* h = HeroCtl(); if (h) { uint8_t* m = *(uint8_t**)(h + 0x13b0); if (m) s = *(uint8_t**)(m + 0x2e8); }
        if (s) { s34c = *(float*)(s + 0x34c); s350 = *(float*)(s + 0x350);
                 if (*((uint8_t*)c + 0x24) == 0) *(float*)(s + 0x350) = look * *(float*)(s + 0x218); else *(float*)(s + 0x34c) = look * *(float*)(s + 0x214); patched = true; }
        ((void(*)(void*, float, char, float))(ExeBase() + kCeDriveRva))(c, dt, 1, peek);
        { static int s_last = -9, s_n = 0; const int st = *(int*)((uint8_t*)c + 0xbc); if (st != s_last && s_n < 80) { ++s_n; FileLog("[GL-NPC] crate lid state %d -> %d (peek %.3f look %.3f, +0xB9=%u)", s_last, st, peek, look, (unsigned)*((uint8_t*)c + 0xb9)); } s_last = st; }
    } __except (EXCEPTION_EXECUTE_HANDLER) { g_CeOk = false; FileLog("[GL-NPC] crate lid drive FAULT -> disabled"); }
    __try { if (patched && s) { *(float*)(s + 0x34c) = s34c; *(float*)(s + 0x350) = s350; } } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void CeCall(void* c, uint32_t rva) { __try { ((void(*)(void*))(ExeBase() + rva))(c); } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-NPC] crate replay exe+0x%X FAULT", rva); } }
std::atomic<bool> g_ClLeaving{ false };
const char* ClosetWord(uint8_t kind) { return kind == 1 ? "enter" : kind == 2 ? "exit" : kind == 4 ? "inside" : kind == 5 ? "out again" : "look"; }
void CeFinish(CeGuest& g, bool in, const char* how) {
    __try { if (in) ((CeInFn)(ExeBase() + kCeInRva))(g.c, 0); else ((ClFn)(ExeBase() + kCeOutRva))(g.c); } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-NPC] closet: the end of the %s animation could not be told", in ? "enter" : "exit"); return; }
    FileLog("[GL-NPC] closet: the other player is %s (%s)", in ? "inside" : "out again, it is free", how);
}
void GuestStep(uint64_t ms) {
    for (CeGuest& g : g_CeGuest) {
        if (!g.c || !IsCe(g.c)) continue;
        if (g.inside && !g_PeerLive.load()) { g.inside = false; g.in = 0; g.left = ms; g.out = ms + 1500; g_ClRxComp = nullptr; CeCall(g.c, kCeExitRva); FileLog("[GL-NPC] closet: the other player is gone, door opened"); }
        if (g.in && ms >= g.in) { g.in = 0; CeFinish(g, true, "no word from the other game"); }
        if (g.out && ms >= g.out) { g.out = 0; CeFinish(g, false, "no word from the other game"); }
    }
}
void ClosetStep(uint64_t ms, const NpcSendFn& send) {
    static bool tried = false;
    if (!tried) { tried = true; const bool a = PatchSlot(0x1e0a410_rva, kCeInRva, (void*)&H_CeIn, (void**)&o_CeIn), b = PatchSlot(0x1e0a418_rva, kCeOutRva, (void*)&H_CeOut, (void**)&o_CeOut); FileLog("[GL-NPC] closet: inside %s, out again %s", a ? "ready" : "OFF", b ? "ready" : "OFF"); }
    if (g_ClLeaving.exchange(false)) if (void* cur = g_ClCur.exchange(nullptr)) {
        FileLog("[GL-NPC] hero starts to leave the hiding spot"); std::lock_guard<std::mutex> l(g_ClMu); g_ClTx.push_back({ 2, (uint64_t)cur, 0, ms });
    }
    ClosetPoll(ms);
    std::vector<ClMsg> tx, rx; { std::lock_guard<std::mutex> l(g_ClMu); tx.swap(g_ClTx); rx.swap(g_ClRx); }
    for (ClMsg& m : tx) {
        void* t = (void*)m.key; const uint64_t k = ClosetKeyOf(t); if (m.kind == 1 && IsCe(t)) g_CeMine = t; if (!k) { FileLog("[GL-NPC] closet %s: key unresolved for %p", m.kind == 1 ? "enter" : "exit", t); continue; }
        NpcClosetPayload p{}; p.Key = k; p.Kind = m.kind; p.Seq = ++g_Seq; FileLog("[GL-NPC] tx closet %s key=%016llx (%s)", ClosetWord(m.kind), (unsigned long long)k, IsCe(t) ? "ZClosetEntity" : "ZHM5Closet");
        send(PacketType::NpcCloset, &p, sizeof p, true); g_ClTxLast = -1; g_ClTxLookLast = -1;
    }
    if (void* cur = g_ClCur.load()) {
        const float pk = ReadPeek(); const float lk = IsCe(cur) ? ReadLook(cur) : 0.f;
        if (pk >= 0 && (std::fabs(pk - g_ClTxLast) > 0.004f || std::fabs(lk - g_ClTxLookLast) > 0.004f || ms - g_ClTxAt > 250)) {
            const uint64_t k = ClosetKeyOf(cur);
            { static int s_n = 0; static uint64_t s_at = 0; if (s_n < 60 && ms - s_at > 500) { s_at = ms; ++s_n; FileLog("[GL-NPC] crate tx peek %.3f look %.3f", pk, lk); } }
            if (k) { NpcClosetPayload p{}; p.Key = k; p.Kind = 3; p.Peek = pk; p.Look = lk; p.Seq = ++g_Seq; send(PacketType::NpcCloset, &p, sizeof p, false); g_ClTxLast = pk; g_ClTxLookLast = lk; g_ClTxAt = ms; }
        }
    }
    for (const ClMsg& m : rx) {
        void* c = FindClosetByKey(m.key);
        if (!c) { ScanClosets(ms); c = FindClosetByKey(m.key); }
        if (!c) { FileLog("[GL-NPC] rx closet kind %u: closet %016llx NOT registered (%zu known)", m.kind, (unsigned long long)m.key, g_Closets.size()); continue; }
        const bool ce = IsCe(c);
        if (ce ? !CeVerify() : !ClosetVerify()) continue;
        if (c == g_ClCur.load()) continue;
        CeGuest* g = ce ? &GuestOf(c) : nullptr;
        if (g && m.kind == 1) { if (g->out) { g->out = 0; CeFinish(*g, false, "in again"); } g->inside = true; g->left = 0; g->in = ms + 3000; }
        if (g && m.kind == 2) { g->inside = false; g->in = 0; g->left = ms; g->out = ms + 5000; }
        if (g && m.kind == 4 && g->in) { g->in = 0; CeFinish(*g, true, "told"); }
        if (g && m.kind == 5 && g->out) { g->out = 0; CeFinish(*g, false, "told"); }
        if (g && m.kind == 3 && g->left) continue;
        if (m.kind == 1) {
            g_ClReplay = true; if (ce) CeCall(c, kCeEnterRva); else __try { o_ClEnter(c); } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-NPC] closet enter replay FAULT"); } g_ClReplay = false;
            g_ClRxComp = c; g_ClRxTgt = g_ClRxCur = 0; g_ClRxLookTgt = g_ClRxLookCur = 0; g_ClRxAt = ms; g_ClDriveAt = ms; ++g_Applied; FileLog("[GL-NPC] rx closet enter -> replayed (%s)", ce ? "ZClosetEntity" : "ZHM5Closet");
        } else if (m.kind == 2) {
            g_ClRxComp = nullptr; if (!ce) ClosetSeek(c, 0);
            g_ClReplay = true; if (ce) CeCall(c, kCeExitRva); else __try { o_ClExit(c); } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-NPC] closet exit replay FAULT"); } g_ClReplay = false;
            ++g_Applied; FileLog("[GL-NPC] rx closet exit -> replayed (%s)", ce ? "ZClosetEntity" : "ZHM5Closet");
        } else if (m.kind == 3) { if (g_ClRxComp != c) { g_ClRxComp = c; g_ClDriveAt = ms; } g_ClRxTgt = m.peek; g_ClRxLookTgt = m.look; g_ClRxAt = ms; }
    }
    GuestStep(ms);
    if (g_ClRxComp) {
        if (ms - g_ClRxAt > 3000) g_ClRxComp = nullptr;
        else if (IsCe(g_ClRxComp)) {
            if (g_CeOk) { g_ClRxCur += (g_ClRxTgt - g_ClRxCur) * 0.4f; g_ClRxLookCur += (g_ClRxLookTgt - g_ClRxLookCur) * 0.4f;
                          if (std::fabs(g_ClRxTgt - g_ClRxCur) < 0.01f) g_ClRxCur = g_ClRxTgt; if (std::fabs(g_ClRxLookTgt - g_ClRxLookCur) < 0.01f) g_ClRxLookCur = g_ClRxLookTgt;
                          float dt = (float)(ms - g_ClDriveAt) / 1000.f; if (dt < 0.001f) dt = 0.001f; if (dt > 0.1f) dt = 0.1f; g_ClDriveAt = ms; CeDrive(g_ClRxComp, dt, g_ClRxCur, g_ClRxLookCur); }
        } else if (g_ClOk) { g_ClRxCur += (g_ClRxTgt - g_ClRxCur) * 0.4f; ClosetSeek(g_ClRxComp, g_ClRxCur); }
    }
}void InstallClosetHooks() {
    __try {
        void** vt = (void**)(ExeBase() + kClVtRva);
        if (vt[kClEnterSlot] != (void*)(ExeBase() + kClEnterRva) || vt[kClExitSlot] != (void*)(ExeBase() + kClExitRva)) { FileLog("[GL-NPC] closet hooks: vtable slots are not 0x%X/0x%X -> closet replay unavailable", kClEnterRva, kClExitRva); return; }
        DWORD old; if (!VirtualProtect(&vt[kClEnterSlot], 16, PAGE_READWRITE, &old)) return;
        o_ClEnter = (ClFn)vt[kClEnterSlot]; o_ClExit = (ClFn)vt[kClExitSlot]; vt[kClEnterSlot] = (void*)&H_ClEnter; vt[kClExitSlot] = (void*)&H_ClExit; VirtualProtect(&vt[kClEnterSlot], 16, old, &old);
        FileLog("[GL-NPC] closet hooks installed (ZHM5Closet slots %u/%u)", kClEnterSlot, kClExitSlot);
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-NPC] closet hooks install FAULT"); }
}
}
void NpcSyncOnEntity(void* refPtr) {
    if (!refPtr) return;
    std::lock_guard<std::mutex> l(g_ClMu); NpcSyncOnEntityNoLock(refPtr);
}
namespace {
struct SitCount { char name[72]; uint32_t n; };
SitCount g_Sit[48]; int g_SitN = 0; uint32_t g_SitTotal = 0;
void SituationProbe(void* refPtr) {
    __try {
        void* obj = *(void**)refPtr; if (!obj) return;
        char rn[96]; rn[0] = 0; HeroTrace::RttiName((const uint8_t*)obj - 8, rn, sizeof(rn));
        if (!rn[0] || !std::strstr(rn, "Situation") || std::strstr(rn, "Member")) return;
        ++g_SitTotal; int i = 0; for (; i < g_SitN; ++i) if (!std::strcmp(g_Sit[i].name, rn)) break;
        if (i == g_SitN) { if (g_SitN >= 48) return; std::strncpy(g_Sit[g_SitN].name, rn, sizeof(g_Sit[0].name) - 1); g_Sit[g_SitN].name[sizeof(g_Sit[0].name) - 1] = 0; g_Sit[g_SitN].n = 0; ++g_SitN; }
        const uint32_t n = ++g_Sit[i].n;
        if (n <= 30 || (n & 15) == 0) FileLog("[GL-SIT] situation entity activated: %s #%u key=%016llx (total %u)", rn, n, (unsigned long long)EntityKey(*(ZEntityRef*)refPtr), g_SitTotal);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
}
void NpcSyncOnActivated(void* refPtr) { SituationProbe(refPtr); }
void NpcSyncOnEntityNoLock(void* refPtr) {
    __try {
        void* obj = *(void**)refPtr; if (!obj) return;
        using IfaceFn = void*(*)(void*, const void*);
        uint8_t* comp = (uint8_t*)((IfaceFn)(ExeBase() + kFnIface))(obj, ExeBase() + kClTypeId); if (!comp) return;
        void* vt = *(void**)comp;
        if (vt == ExeBase() + kClVt2Rva) comp -= 8;
        else if (vt == ExeBase() + kClVt3Rva) {  }
        else if (vt != ExeBase() + kClVtRva) { if (g_ClLogN++ < 4) FileLog("[GL-NPC] closet iface %p has unexpected vtable %p", comp, vt); return; }
        const uint64_t key = EntityKey(*(ZEntityRef*)refPtr); if (!key) return;
        for (ClRec& r : g_Closets) if (r.key == key) { r.comp = comp; return; }
        g_Closets.push_back({ comp, key }); if (g_ClLogN++ < 12) FileLog("[GL-NPC] closet registered key=%016llx comp=%p (%zu total)", (unsigned long long)key, comp, g_Closets.size());
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void NpcSyncOnCloset(const uint8_t* body, size_t len) {
    if (len < sizeof(NpcClosetPayload)) return;
    NpcClosetPayload p; std::memcpy(&p, body, sizeof p);
    std::lock_guard<std::mutex> l(g_ClMu); g_ClRx.push_back({ p.Kind, p.Key, p.Peek, GetTickCount64(), p.Look });
}
namespace {
const uint32_t kNoise = 0x42e660_rva; constexpr uint8_t kNoisePro[12] = { 0x48,0x8b,0xc4, 0xf3,0x0f,0x11,0x58,0x20, 0x4c,0x89,0x40,0x18 };
using NoiseFn = void(*)(void*, uint8_t*, uint8_t*, float); NoiseFn o_Noise = nullptr;
int WhoHeard(const uint8_t* who, const uint8_t* noise, void* (&out)[64], uint8_t& what, int& kind) {
    __try {
        kind = *(const int*)(noise + 0x34); what = Director::Noise(kind); const uint32_t n = what ? *(const uint32_t*)(who + 0x2000) : 0; if (n > 512) return 0;
        int k = 0; for (uint32_t i = 0; i < n && k < 64; ++i) if (const uint8_t* p = *(const uint8_t* const*)(who + i * 16ull)) if (void* a = *(void* const*)(p + 8)) out[k++] = a;
        return k;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
enum class By { Nobody, Me, Other };
By NoiseBy(const uint8_t* noise) {
    __try {
        const uint64_t src = *(const uint64_t*)(noise + 8); if (!src) return By::Nobody;
        uint64_t ghost = 0; if (!GhostTrace::GhostCharacter(&ghost, nullptr)) ghost = 0;
        auto h = SDK()->GetLocalPlayer(); const uint64_t hero = h && h.m_entityRef ? *(const uint64_t*)&h.m_entityRef : 0;
        if (src == hero) return By::Me; if (ghost && src == ghost) return By::Other;
        ZEntityRef r((ZEntityType**)src); if (auto* item = r.QueryInterface<ZHM5Item>()) { const uint64_t owner = *(const uint64_t*)&item->m_pOwner; if (owner && owner == hero) return By::Me; if (owner && owner == ghost) return By::Other; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return By::Nobody;
}
void H_Noise(void* sensor, uint8_t* who, uint8_t* noise, float radius) {
    if (g_PeerLive.load(std::memory_order_acquire)) {
        void* a[64]; uint8_t what = 0; int kind = 0; const int n = WhoHeard(who, noise, a, what, kind); const By by = n ? NoiseBy(noise) : By::Nobody;
        const uint64_t ms = GetTickCount64(); const bool counts = n && (by == By::Me || (by == By::Nobody && Director::Ours(kind, ms - g_CrimeMs.load(), ms - g_ThrowMs.load())));
        if (counts) { std::lock_guard<std::mutex> l(g_ClaimMu); for (int i = 0; i < n && g_Noise.size() < 512; ++i) g_Noise.push_back({ a[i], what }); }
        static std::atomic<uint32_t> said{ 0 }; if (n && said++ < 60) FileLog("[GL-SEAT] noise of kind %d by %s heard by %d people%s", kind, by == By::Me ? "this player" : by == By::Other ? "the other player" : "something else", n, counts ? "" : ", not counted");
    }
    o_Noise(sensor, who, noise, radius);
}
}
void NpcSyncInstallNoise() {
    o_Noise = (NoiseFn)InstallNearHook(kNoise, kNoisePro, sizeof kNoisePro, (void*)&H_Noise);
    FileLog("[GL-SEAT] noises exe+0x%X %s", kNoise, o_Noise ? "hooked (who hears what decides whose game runs them)" : "prologue MISMATCH (noises do not count)");
}
namespace {
const uint32_t kSndCfg[7] = { 0x3164b20_rva, 0x3164b30_rva, 0x3164b40_rva, 0x3164b50_rva, 0x3164b60_rva, 0x3164b70_rva, 0x3164b80_rva };
const uint32_t kSndEmitRva = 0x68aa40_rva, kSndDtorRva = 0x4ba80_rva, kSndRangeLo = 0x655f80_rva, kSndRangeHi = 0x6d6020_rva;
constexpr uint8_t kSndEmitPrologue[16] = { 0x48,0x8b,0xc4,0x48,0x89,0x58,0x10,0x48,0x89,0x68,0x18,0x48,0x89,0x70,0x20,0x57 };
constexpr uint8_t kSndDtorPrologue[16] = { 0x40,0x53,0x48,0x83,0xec,0x20,0x48,0xb8,0x00,0x00,0x00,0x00,0x00,0x00,0x00,0xc0 };
std::mutex g_SndMu; std::vector<NpcSoundPayload> g_SndTx, g_SndRx;
uint32_t g_SndSeq = 0, g_SndSent = 0, g_SndEmitted = 0, g_SndFail = 0; uint64_t g_SndLast[8] = {};
using SndEmitFn = void*(*)(void*, void*, void*); using SndDtorFn = void(*)(void*);
SndEmitFn g_SndEmit = nullptr; SndDtorFn g_SndDtor = nullptr; bool g_SndTried = false;
bool SndInit() {
    if (g_SndTried) return g_SndEmit != nullptr;
    g_SndTried = true; bool ok = false;
    __try { ok = (std::memcmp(ExeBase() + kSndEmitRva, kSndEmitPrologue, 16) == 0 || NpcHookInstalled(kSndEmitRva)) && std::memcmp(ExeBase() + kSndDtorRva, kSndDtorPrologue, 16) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (ok) { g_SndEmit = (SndEmitFn)(ExeBase() + kSndEmitRva); g_SndDtor = (SndDtorFn)(ExeBase() + kSndDtorRva); }
    FileLog("[GL-NPC] movement sounds: player exe+0x%X %s", kSndEmitRva, ok ? "verified" : "prologue MISMATCH -> silent");
    return ok;
}
uint32_t SndProducerId(void* producer) {
    __try {
        for (uint32_t i = 0; i < 7; ++i) { const uint8_t* g = *(const uint8_t* const*)(ExeBase() + kSndCfg[i]); if (!g) continue;
            for (uint32_t off = 0; off < 0x100; off += 8) if (*(void* const*)(g + off) == producer) return (i << 16) | off; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return 0xFFFFFFFFu;
}
void* SndProducerFromId(uint32_t id) {
    __try {
        for (uint32_t off : kSndCfg) if (!*(void* const*)(ExeBase() + off)) return nullptr;
        const uint32_t i = id >> 16, off = id & 0xFFFF; if (i >= 7 || off >= 0x100) return nullptr;
        return *(void* const*)(*(const uint8_t* const*)(ExeBase() + kSndCfg[i]) + off);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
uint64_t SndRefKey(uint64_t raw) {
    if (!raw) return 0;
    __try { ZEntityRef r; std::memcpy(&r, &raw, 8); return r ? EntityKey(r) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
}
constexpr int kSndRefs[4] = { 0, 4, 6, 7 };
void NpcSyncQueueSound(uintptr_t retAddr, void* producer, const void* ev) {
    const uintptr_t rva = retAddr - (uintptr_t)ExeBase();
    if (rva < kSndRangeLo || rva >= kSndRangeHi || !producer || !ev) return;
    NpcSoundPayload p{}; p.Producer = SndProducerId(producer);
    if (p.Producer == 0xFFFFFFFFu) { ++g_SndFail; return; }
    __try { std::memcpy(p.Raw, ev, sizeof p.Raw); } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    for (int i = 0; i < 4; ++i) { uint64_t raw; std::memcpy(&raw, p.Raw + kSndRefs[i] * 8, 8); p.Ref[i] = SndRefKey(raw); std::memset(p.Raw + kSndRefs[i] * 8, 0, 8); }
    for (int i : { 1, 5 }) std::memset(p.Raw + i * 8, 0, 8);
    const uint64_t ms = GetTickCount64(); const uint32_t slot = (uint32_t)((rva >> 4) & 7);
    std::lock_guard<std::mutex> l(g_SndMu);
    if (ms - g_SndLast[slot] < 150) return; g_SndLast[slot] = ms;
    g_SndTx.push_back(p);
    static bool logged = false; if (!logged) { logged = true; FileLog("[GL-NPC] first hero AI sound event: caller exe+0x%X producer id 0x%X refs %llx/%llx/%llx/%llx", (unsigned)rva, p.Producer, (unsigned long long)p.Ref[0], (unsigned long long)p.Ref[1], (unsigned long long)p.Ref[2], (unsigned long long)p.Ref[3]); }
}
void NpcSyncOnSound(const uint8_t* body, size_t len) {
    if (len < sizeof(NpcSoundPayload)) return;
    NpcSoundPayload p; std::memcpy(&p, body, sizeof p);
    std::lock_guard<std::mutex> l(g_SndMu); if (g_SndRx.size() < 64) g_SndRx.push_back(p);
}
namespace {
void SoundStep(const NpcSendFn& send) {
    std::vector<NpcSoundPayload> tx, rx; { std::lock_guard<std::mutex> l(g_SndMu); tx.swap(g_SndTx); rx.swap(g_SndRx); }
    for (NpcSoundPayload& p : tx) { p.Seq = ++g_SndSeq; send(PacketType::NpcSound, &p, sizeof p, true); ++g_SndSent; }
    if (rx.empty() || !SndInit()) return;
    for (const NpcSoundPayload& p : rx) {
        void* producer = SndProducerFromId(p.Producer); if (!producer) { ++g_SndFail; continue; }
        uint64_t ev[9]; std::memcpy(ev, p.Raw, sizeof ev);
        int found = 0, wanted = 0;
        uint64_t ghost = 0; if (!GhostTrace::GhostCharacter(&ghost, nullptr)) ghost = 0;
        for (int i = 0; i < 4; ++i) { if (!p.Ref[i]) continue; ++wanted; const auto it = g_St.find(p.Ref[i]); if (it != g_St.end()) { std::memcpy(&ev[kSndRefs[i]], &it->second.ref, 8); ++found; } else if (ghost) ev[kSndRefs[i]] = ghost; }
        bool ok = false;
        __try { uint64_t out[3] = { 0, 0, 0x4000000000000000ull }; g_SndEmit(producer, out, ev); g_SndDtor(out); ok = true; } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (ok) ++g_SndEmitted; else ++g_SndFail;
        const float* f = (const float*)((const uint8_t*)ev + 0x10);
        FileLog("[GL-NPC] rx sound of a movement (producer 0x%X, %d of %d refs are people here) at %.1f %.1f %.1f: %s (total emitted %u, failed %u)", p.Producer, found, wanted, f[0], f[1], f[2], ok ? "emitted" : "FAULT", g_SndEmitted, g_SndFail);
    }
}
}
constexpr uint64_t kPeerDragMs = 12000;
bool PeerDragFresh(const St& st, uint64_t ms) { return st.rdrag && ms - st.rdragMs <= kPeerDragMs; }
bool InPeerHands(uint64_t key, const St& st, uint64_t ms) { return PeerDragFresh(st, ms) || (st.state == kUp && (Twin::Within(st.peer.held, ms, Twin::kLookMs) || PeerSequence(key))); }
bool NpcSyncIsPeerDragged(const void* actor) {
    if (!actor) return false;
    const uint64_t ms = GetTickCount64();
    for (const auto& [key, st] : g_St) if (st.a == actor) return InPeerHands(key, st, ms);
    return false;
}
bool NpcSyncIsPeerDraggedRef(uint64_t entityRef) {
    if (!entityRef) return false;
    const uint64_t ms = GetTickCount64();
    for (const auto& kv : g_St) { const St& st = kv.second; uint64_t id = 0; std::memcpy(&id, &st.ref, sizeof id); if (id == entityRef) return InPeerHands(kv.first, st, ms); }
    return false;
}
bool NpcSyncPeerDragNear(float radius) {
    __try {
        auto h = SDK()->GetLocalPlayer(); if (!h || !h.m_entityRef) return false;
        float hp[3]; if (!BodyPos(h.m_entityRef, hp)) return false;
        const uint64_t ms = GetTickCount64();
        for (auto& kv : g_St) {
            const St& st = kv.second; if (!PeerDragFresh(st, ms)) continue;
            float bp[3]; if (!BodyPos(st.ref, bp)) continue;
            const float dx = bp[0] - hp[0], dy = bp[1] - hp[1], dz = bp[2] - hp[2];
            if (dx * dx + dy * dy + dz * dz < radius * radius) return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
namespace {
template<class P> struct WaitingVictim { P packet; uint64_t at; };
template<class P> void DrainVictims(std::vector<WaitingVictim<P>>& queue, std::vector<P>& ready, uint64_t ms) {
    size_t keep = 0;
    for (const auto& w : queue) {
        auto it = g_St.find(w.packet.Victim);
        if (it != g_St.end() && it->second.a && ms - it->second.seenMs <= 1000) ready.push_back(w.packet);
        else if (ms <= w.at + 1500) queue[keep++] = w;
        else FileLog("[GL-NPC] victim %016llx activation timed out", (unsigned long long)w.packet.Victim);
    }
    queue.resize(keep);
}
std::mutex g_ActMu; std::vector<NpcActPayload> g_ActTx; std::vector<WaitingVictim<NpcActPayload>> g_ActRx; uint32_t g_ActSeq = 0, g_ActSent = 0, g_ActApplied = 0, g_ActMiss = 0; struct ActStamp { NpcActPayload event; uint64_t ms; }; std::unordered_map<uint64_t,ActStamp> g_ActLast;
}
static bool MoveCaller(uintptr_t rva) { return (rva >= 0x655f80_rva && rva < 0x6d6020_rva) || (rva >= 0x75bc80_rva && rva < 0x75f030_rva); }
static bool HideOrDumpCaller(uintptr_t rva) { return (rva >= 0x66fee0_rva && rva < 0x674690_rva) || (rva >= 0x674cb0_rva && rva < 0x6759b0_rva); }
static bool FightOverCaller(uintptr_t rva) { return rva >= 0x3febe0_rva && rva < 0x3fef00_rva; }
static uint32_t ActCaller(uintptr_t rva, bool over) { return ExeKnown() ? (uint32_t)rva : over ? 0x3febe0u : 0u; }
static bool FightOver(const NpcActPayload& p) { return p.Caller >= 0x3febe0u && p.Caller < 0x3fef00u; }
void NpcSyncQueueAct(uintptr_t retAddr, void* victim, uint32_t p2, uint32_t p3, uint32_t p6, uint8_t p7, uint32_t p8, uint32_t p9) {
    const uintptr_t rva = retAddr - (uintptr_t)ExeBase();
    const bool over = FightOverCaller(rva);
    if ((!over && !MoveCaller(rva)) || HideOrDumpCaller(rva)) return;
    NpcSyncTouched(victim, true, "this player struck or grabbed it", p2 == 0xCC000001u);
    const uint64_t key = EntityKeyOfObj(victim); if (!key) return;
    NpcActPayload p{}; p.Victim = key; p.P2 = p2; p.P3 = p3; p.P6 = p6; p.P7 = p7; p.P8 = p8; p.P9 = p9; p.Caller = ActCaller(rva, over);
    const uint64_t ms = GetTickCount64();
    std::lock_guard<std::mutex> l(g_ActMu);
    auto& prev = g_ActLast[key];
    if (ms - prev.ms < 100 && !std::memcmp(&prev.event,&p,sizeof p)) return;
    prev = {p,ms};
    g_ActTx.push_back(p);
}
namespace {
struct SeqStart { uint64_t key; uint8_t* h; uint8_t* mv; char a[128], b[128]; uint8_t p6, p8; float p7; uint32_t caller; uint64_t atMs; };
struct SeqAct { uint8_t* h; uint8_t* mv; float mat[16]; float blend = -1.f; uint64_t lastMs, startMs; bool diag = false; };
struct SeqHeld { void* h; uint64_t ms; bool diag = false; float mat[16] = {}, delta[3] = {}; bool haveMat = false, finished = false, diagEnd = false; uint64_t finMs = 0, endMs = 0; };
constexpr uint64_t kSeqEaseMs = 350;
bool SeqPlace(SeqHeld& s, uint64_t ms);
std::mutex g_SeqMu; std::vector<SeqStart> g_SeqPend; std::vector<uint64_t> g_SeqEndTx; std::vector<WaitingVictim<NpcSeqPayload>> g_SeqRx; std::vector<NpcSeqPayload> g_SeqBeat;
std::unordered_map<uint64_t, uint64_t> g_BeatAt;
std::unordered_map<uint64_t, uint64_t> g_CCHeld;
std::unordered_map<uint64_t, SeqAct> g_SeqAct; std::unordered_map<uint64_t, SeqHeld> g_SeqHeld;
bool PeerSequence(uint64_t key) { return g_SeqHeld.count(key) || g_CCHeld.count(key); }
uint32_t g_SeqSeq = 0, g_SeqSent = 0, g_SeqApplied = 0, g_SeqMiss = 0, g_SeqDropped = 0;
bool SeqMoveCaller(uintptr_t rva) { return MoveCaller(rva) && !HideOrDumpCaller(rva); }
bool ReadZStr(const void* z, char* out, size_t cap) {
    __try {
        const uint32_t l = *(const uint32_t*)z;
        const uint32_t n = l & 0x3FFFFFFFu; const char* p = *(const char* const*)((const uint8_t*)z + 8);
        if (!p || n == 0 || n >= cap) return false;
        for (uint32_t i = 0; i < n; ++i) { if ((uint8_t)p[i] < 0x20 || (uint8_t)p[i] > 0x7e) return false; out[i] = p[i]; }
        out[n] = 0; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool SeqReadMat(const uint8_t* h, float* m) {
    __try { std::memcpy(m, h + 0x60, 64); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    bool nz = false; for (int i = 0; i < 16; ++i) { if (!std::isfinite(m[i]) || std::fabs(m[i]) > 1e6f) return false; if (m[i] != 0.f) nz = true; }
    return nz;
}
bool SeqWriteMat(void* h, const float* m) {
    __try { std::memcpy((uint8_t*)h + 0x60, m, 64); *((uint8_t*)h + 0x50) = 0; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
}
namespace {
bool SeqPlace(SeqHeld& s, uint64_t ms) {
    if (!s.haveMat) return false;
    float m[16]; std::memcpy(m, s.mat, 64); const uint64_t t = ms - s.ms;
    if (t < kSeqEaseMs) { const float x = t / (float)kSeqEaseMs, left = 1.f - x * x * (3.f - 2.f * x); for (int i = 0; i < 3; ++i) m[12 + i] += s.delta[i] * left; }
    return SeqWriteMat(s.h, m);
}
}
void SeqDiag(const char* side, const uint8_t* h) {
    __try { const float* t0 = (const float*)(h + 0x60); const float* t1 = (const float*)(h + 0xA0);
        FileLog("[GL-NPC] seq diag %s: net %p state %d vars %u/%u flags %u/%u blend %.2f/%.2f seq+0x60 t=(%.2f,%.2f,%.2f) seq+0xA0 t=(%.2f,%.2f,%.2f) +0x18 %p", side, *(void* const*)(h + 0x28), *(const int*)(h + 0x124), *(const uint32_t*)(h + 0x34), *(const uint32_t*)(h + 0x48), (unsigned)h[0x50], (unsigned)h[0x51], *(const float*)(h + 0x54), *(const float*)(h + 0x58), t0[12], t0[13], t0[14], t1[12], t1[13], t1[14], *(void* const*)(h + 0x18));
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-NPC] seq diag %s: unreadable", side); }
}
void NpcSeqClear() {
    { std::lock_guard<std::mutex> guard(g_ActMu); g_ActLast.clear(); g_ActTx.clear(); g_ActRx.clear(); }
    std::lock_guard<std::mutex> l(g_SeqMu); g_SeqPend.clear(); g_SeqEndTx.clear(); g_SeqRx.clear(); g_SeqBeat.clear(); g_BeatAt.clear(); g_SeqAct.clear(); g_SeqHeld.clear(); g_CCHeld.clear(); }
void NpcSyncSeqStarting(uintptr_t retAddr, void* victim) { if (SeqMoveCaller(retAddr - (uintptr_t)ExeBase())) NpcSyncTouched(victim, true, "this player grabbed it", true); }
void NpcSyncQueueSeqStart(uintptr_t retAddr, void* victim, void** handlePtr, const void* nameA, const void* nameB, uint8_t p6, float p7, uint8_t p8) {
    if (!SeqMoveCaller(retAddr - (uintptr_t)ExeBase())) return;
    SeqStart s{}; s.key = EntityKeyOfObj(victim); if (!s.key) return;
    __try { s.h = (uint8_t*)*handlePtr; } __except (EXCEPTION_EXECUTE_HANDLER) { s.h = nullptr; }
    if (!ReadZStr(nameA, s.a, sizeof s.a) || !ReadZStr(nameB, s.b, sizeof s.b)) { if (++g_SeqDropped <= 10) FileLog("[GL-NPC] victim animation from exe+0x%llX: animation path not readable (interned / long) -> not synced", (unsigned long long)(retAddr - (uintptr_t)ExeBase())); return; }
    for (const char* bad : { "Container", "Drag", "Dump", "Carry", "Closet", "Hide" }) if (std::strstr(s.a, bad) || std::strstr(s.b, bad)) return;
    __try { uint8_t* hc = HeroCtl(); s.mv = hc ? *(uint8_t**)(hc + 0xAA0) : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { s.mv = nullptr; }
    s.p6 = p6; s.p7 = p7; s.p8 = p8; s.caller = (uint32_t)(retAddr - (uintptr_t)ExeBase()); s.atMs = GetTickCount64();
    std::lock_guard<std::mutex> l(g_SeqMu); if (g_SeqPend.size() < 16) g_SeqPend.push_back(s);
}
bool NpcSyncBlockHeroHide(void* hero, uintptr_t retAddr) {
    const uintptr_t rva = retAddr - (uintptr_t)ExeBase();
    if (rva < 0x4fa950_rva || rva >= 0x4fc9e0_rva) return false;
    bool inHide = false;
    __try { uint8_t* mv = *(uint8_t**)((uint8_t*)hero + 0xAA0); inHide = mv && *(uint8_t**)mv == ExeBase() + kHideMoveVt; } __except (EXCEPTION_EXECUTE_HANDLER) { inHide = true; }
    if (inHide) return false;
    static uint32_t s_N = 0; if (s_N++ < 5) FileLog("[GL-NPC] closet code tried to hide a hero that is not in the closet (caller exe+0x%llX): refused, both players stay visible", (unsigned long long)rva);
    return true;
}void NpcSyncQueueSeqEnd(uintptr_t retAddr, void* victim) {
    if (!SeqMoveCaller(retAddr - (uintptr_t)ExeBase())) return;
    const uint64_t key = EntityKeyOfObj(victim); if (!key) return;
    std::lock_guard<std::mutex> l(g_SeqMu); if (g_SeqEndTx.size() < 16) g_SeqEndTx.push_back(key);
}
void NpcSyncQueueSeqBeat(void* victim, const char* eventName, const char* endName) {
    if (!victim || !eventName || !eventName[0]) return;
    const uint64_t key = EntityKeyOfObj(victim); if (!key) return;
    const uint64_t ms = GetTickCount64();
    NpcSeqPayload p{}; p.Victim = key; p.Kind = 4;
    std::strncpy(p.A, eventName, sizeof p.A - 1);
    if (endName && endName[0]) std::strncpy(p.B, endName, sizeof p.B - 1);
    std::lock_guard<std::mutex> l(g_SeqMu);
    const auto it = g_BeatAt.find(key);
    if (it != g_BeatAt.end() && ms - it->second < 500) return;
    g_BeatAt[key] = ms;
    if (g_SeqBeat.size() < 16) g_SeqBeat.push_back(p);
}
void NpcSyncOnSeq(const uint8_t* body, size_t len) {
    if (len < sizeof(NpcSeqPayload)) return;
    NpcSeqPayload p; std::memcpy(&p, body, sizeof p); p.A[sizeof p.A - 1] = 0; p.B[sizeof p.B - 1] = 0;
    std::lock_guard<std::mutex> l(g_SeqMu); if (g_SeqRx.size() < 256) g_SeqRx.push_back({p,GetTickCount64()});
}
namespace {
void SeqStep(uint64_t ms, const NpcSendFn& send) {
    std::vector<SeqStart> st; std::vector<uint64_t> en; std::vector<NpcSeqPayload> rx, beats;
    { std::lock_guard<std::mutex> l(g_SeqMu);
      std::vector<SeqStart> keep; for (const SeqStart& s : g_SeqPend) { if (ms - s.atMs >= 30) st.push_back(s); else keep.push_back(s); } g_SeqPend.swap(keep);
      std::vector<uint64_t> keepE; for (uint64_t k : g_SeqEndTx) { bool wait = false; for (const SeqStart& s : g_SeqPend) if (s.key == k) wait = true; (wait ? keepE : en).push_back(k); } g_SeqEndTx.swap(keepE);
      DrainVictims(g_SeqRx,rx,ms); beats.swap(g_SeqBeat); }
    for (const NpcSeqPayload& b : beats) {
        NpcSeqPayload p = b; p.Seq = ++g_SeqSeq; send(PacketType::NpcSeq, &p, sizeof p, true);
        auto it = g_St.find(p.Victim); char nm[64] = "?"; if (it != g_St.end() && it->second.a) Name(it->second.a, nm, sizeof nm);
        FileLog("[GL-NPC] tx struggle finish '%s': '%s' + '%s'", nm, p.A, p.B[0] ? p.B : "(no direction)");
    }
    for (const SeqStart& s : st) {
        NpcSeqPayload p{}; p.Victim = s.key; p.Kind = 0; p.P6 = s.p6; p.P8 = s.p8; p.P7 = s.p7; p.Caller = s.caller; p.Seq = ++g_SeqSeq;
        std::memcpy(p.A, s.a, sizeof p.A - 1); std::memcpy(p.B, s.b, sizeof p.B - 1);
        SeqAct act{}; act.h = s.h; act.mv = s.mv; act.lastMs = act.startMs = ms;
        { auto v = g_St.find(s.key); if (v == g_St.end() || !BodyPos(v->second.ref, p.From)) p.From[0] = p.From[1] = p.From[2] = 0.f; }
        if (s.h && SeqReadMat(s.h, act.mat)) { p.HasMat = 1; std::memcpy(p.Mat, act.mat, 64); }
        send(PacketType::NpcSeq, &p, sizeof p, true); ++g_SeqSent;
        if (s.h) g_SeqAct[s.key] = act; else g_SeqAct.erase(s.key);
        if (g_SeqSent <= 30) { uint64_t vt = 0; __try { if (s.h) vt = *(uint64_t*)s.h; } __except (EXCEPTION_EXECUTE_HANDLER) {}
            auto it = g_St.find(s.key); char nm[64] = "?"; if (it != g_St.end() && it->second.a) Name(it->second.a, nm, sizeof nm);
            FileLog("[GL-NPC] tx victim animation '%s': caller exe+0x%X '%s' + '%s' blend=%u %.2f p8=%u matrix %s (sequence vtable exe+0x%llX)", nm, s.caller, s.a, s.b, (unsigned)s.p6, s.p7, (unsigned)s.p8, p.HasMat ? "read" : "MISSING", (unsigned long long)(vt ? vt - (uint64_t)ExeBase() : 0)); }
    }
    for (auto& [key, act] : g_SeqAct) {
        NpcPoseWatch(key, Pose::kTouched, 600);
        if (!act.diag && act.h && ms - act.startMs > 700) { act.diag = true; SeqDiag("sender", act.h); }
        if (ms - act.lastMs < 33) continue; act.lastMs = ms;
        float m[16]; if (!SeqReadMat(act.h, m)) continue;
        float d = 0.f; for (int i = 0; i < 16; ++i) d = std::max(d, std::fabs(m[i] - act.mat[i])); if (d < 0.01f) continue;
        std::memcpy(act.mat, m, 64);
        NpcSeqPayload p{}; p.Victim = key; p.Kind = 2; p.HasMat = 1; p.Seq = ++g_SeqSeq; std::memcpy(p.Mat, m, 64); send(PacketType::NpcSeq, &p, sizeof p, true);
    }
    for (auto& [key, act] : g_SeqAct) {
        if (!act.mv) continue;
        float b = -1.f;
        __try { if (*(uint8_t**)act.mv != ExeBase() + 0x1e3c950_rva) continue; b = *(float*)(act.mv + 0x8fac); } __except (EXCEPTION_EXECUTE_HANDLER) { continue; }
        if (!std::isfinite(b)) continue;
        if (b < 0.f) b = 0.f; if (b > 1.f) b = 1.f;
        if (act.blend >= 0.f && std::fabs(b - act.blend) < 0.04f) continue;
        act.blend = b;
        NpcSeqPayload p{}; p.Victim = key; p.Kind = 3; p.P7 = b; p.Seq = ++g_SeqSeq; send(PacketType::NpcSeq, &p, sizeof p, true);
    }
    { uint8_t* cur = nullptr; __try { uint8_t* hc = HeroCtl(); cur = hc ? *(uint8_t**)(hc + 0xAA0) : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) {}
      for (auto& [key, act] : g_SeqAct) if (act.mv && cur != act.mv && ms - act.startMs > 200) en.push_back(key); }
    for (uint64_t k : en) {
        NpcSeqPayload p{}; p.Victim = k; p.Kind = 1; p.Seq = ++g_SeqSeq; send(PacketType::NpcSeq, &p, sizeof p, true); g_SeqAct.erase(k);
        if (g_SeqSent <= 60) FileLog("[GL-NPC] tx victim animation end key=%016llx", (unsigned long long)k);
    }
    for (auto it = g_SeqAct.begin(); it != g_SeqAct.end();) { if (ms - it->second.startMs > 120000) it = g_SeqAct.erase(it); else ++it; }
    for (const NpcSeqPayload& p : rx) {
        auto it = g_St.find(p.Victim);
        if (it == g_St.end() || !it->second.a) { ++g_SeqMiss; if (g_SeqMiss <= 10) FileLog("[GL-NPC] rx victim animation: victim %016llx not known here", (unsigned long long)p.Victim); continue; }
        if (g_Twin.count(p.Victim)) { if (p.Kind == 4 && (std::strstr(p.A, "Kill") || std::strstr(p.B, "Kill"))) MarkPeerBlame(it->second.a); continue; }
        char nm[64]; Name(it->second.a, nm, sizeof nm);
        auto held = g_SeqHeld.find(p.Victim);
        if (p.Kind == 0) {
            g_Wk.erase(p.Victim); issued.erase(p.Victim);
            if (held != g_SeqHeld.end()) { NpcSeqRelease(held->second.h); g_SeqHeld.erase(held); }
            float was[3]; const bool haveWas = BodyPos(it->second.ref, was);
            void* h = NpcCallSeqStart(it->second.a, p.A, p.B, p.P6, p.P7, p.P8);
            SeqHeld sh{}; sh.h = h; sh.ms = ms; float gap = 0.f;
            if (h && p.HasMat) { std::memcpy(sh.mat, p.Mat, 64); sh.haveMat = true;
                if (haveWas && (p.From[0] != 0.f || p.From[1] != 0.f || p.From[2] != 0.f)) { gap = Dist3(was, p.From); if (gap < 6.f) for (int i = 0; i < 3; ++i) sh.delta[i] = was[i] - p.From[i]; } }
            const bool mat = h && SeqPlace(sh, ms); if (h) NpcCallSeqPost(it->second.a);
            if (h) { g_SeqHeld[p.Victim] = sh; ++g_SeqApplied; it->second.reactRxMs = ms; }
            if (h) FileLog("[GL-NPC] '%s' stood %.2f m from the other copy when it was grabbed: %s", nm, gap, gap < 6.f ? "eased in" : "too far, placed at once");
            FileLog("[GL-NPC] rx victim animation '%s': caller exe+0x%X '%s' + '%s' -> %s, placement %s", nm, p.Caller, p.A, p.B, h ? "started" : "FAULT / unavailable", mat ? "written" : "not written");
        } else if (p.Kind == 2) {
            if (held != g_SeqHeld.end() && p.HasMat) { std::memcpy(held->second.mat, p.Mat, 64); held->second.haveMat = true; SeqPlace(held->second, ms); }
        } else if (p.Kind == 3) {
            const bool ok = NpcCallStruggleBlend(it->second.a, p.P7);
            if (ok) it->second.reactRxMs = ms;
            static uint32_t s_Bl = 0; if (s_Bl++ < 8) FileLog("[GL-NPC] rx struggle blend '%s' %.2f -> %s", nm, p.P7, ok ? "applied" : "FAULT");
        } else if (p.Kind == 4) {
            if (std::strstr(p.A, "Kill") || std::strstr(p.B, "Kill")) MarkPeerBlame(it->second.a);
            bool fired = false, thrown = false;
            if (held != g_SeqHeld.end() && held->second.h) {
                if (p.A[0]) fired = NpcCallSeqEvent(held->second.h, p.A);
                if (p.B[0]) thrown = NpcCallSeqEvent(held->second.h, p.B);
                NpcCallSeqFinish(it->second.a); held->second.finished = true; held->second.finMs = ms;
            }
            it->second.reactRxMs = ms;
            FileLog("[GL-NPC] rx struggle finish '%s': '%s' %s, direction '%s' %s", nm, p.A, fired ? "fired" : "not fired", p.B[0] ? p.B : "(none)", thrown ? "fired" : (p.B[0] ? "not fired" : "none"));
        } else if (held != g_SeqHeld.end() && held->second.finished && it->second.state == kUp) {
            held->second.endMs = ms;
        } else if (held != g_SeqHeld.end()) {
            const bool ok = NpcCallSeqEnd(it->second.a); NpcSeqRelease(held->second.h); g_SeqHeld.erase(held);
            FileLog("[GL-NPC] rx victim animation end '%s' -> %s", nm, ok ? "released" : "FAULT");
        }
    }
    for (auto it = g_SeqHeld.begin(); it != g_SeqHeld.end();) {
        SeqHeld& hd = it->second; auto s = g_St.find(it->first); const bool there = s != g_St.end() && s->second.a && ms - s->second.seenMs < 1000;
        if (there && hd.haveMat && ms - hd.ms < kSeqEaseMs + 50) SeqPlace(hd, ms);
        if (there && hd.finished && !hd.diagEnd && ms - hd.finMs > 400) { hd.diagEnd = true; SeqDiag("receiver, 0.4 s after the finish", (const uint8_t*)hd.h); }
        if (hd.endMs && (!there || s->second.state != kUp || ms - hd.endMs > 1000)) {
            if (there) NpcCallSeqEnd(s->second.a); NpcSeqRelease(hd.h);
            FileLog("[GL-NPC] strangle pose ends %llu ms after the other player let go: %s", (unsigned long long)(ms - hd.endMs), !there ? "NPC gone" : s->second.state != kUp ? "knocked out" : "no knockout arrived"); it = g_SeqHeld.erase(it); continue; }
        ++it;
    }
    for (auto& [k, hd] : g_SeqHeld) if (!hd.diag && hd.h && ms - hd.ms > 700) { hd.diag = true; SeqDiag("receiver", (const uint8_t*)hd.h); }
    for (auto it = g_SeqHeld.begin(); it != g_SeqHeld.end();) {
        if (ms - it->second.ms > 45000) { auto s = g_St.find(it->first); if (s != g_St.end() && s->second.a) NpcCallSeqEnd(s->second.a); NpcSeqRelease(it->second.h); FileLog("[GL-NPC] victim animation held 45 s without an end -> released"); it = g_SeqHeld.erase(it); } else ++it;
    }
}
}
void NpcSyncOnAct(const uint8_t* body, size_t len) {
    if (len < sizeof(NpcActPayload)) return;
    NpcActPayload p; std::memcpy(&p, body, sizeof p);
    std::lock_guard<std::mutex> l(g_ActMu); if (g_ActRx.size() < 256) g_ActRx.push_back({p,GetTickCount64()});
}
namespace {
void CCHold(uint64_t key, bool on) { auto s = g_St.find(key); if (s == g_St.end() || !s->second.a || !TwinReady() || g_Twin.count(key)) return; if (AiMode(s->second.a) == (on ? 0 : 1)) PauseAi(s->second.a, on); }
void ActStep(uint64_t ms, const NpcSendFn& send) {
    for (auto& h : g_CCHeld) { auto s = g_St.find(h.first);
        if (s != g_St.end() && Twin::Within(s->second.peer.touch, ms, Twin::kTouchMs)) h.second = ms;
        if (s != g_St.end() && s->second.state == kUp && ms - s->second.seenMs < 400) CCHold(h.first, true); }
    std::vector<NpcActPayload> tx, rx; { std::lock_guard<std::mutex> l(g_ActMu); tx.swap(g_ActTx); DrainVictims(g_ActRx,rx,ms); }
    for (auto h = g_CCHeld.begin(); h != g_CCHeld.end();) {
        auto s = g_St.find(h->first); const bool gone = s == g_St.end() || !s->second.a;
        if (g_SeqAct.count(h->first)) { if (!gone) CCHold(h->first, false); FileLog("[GL-NPC] fist fight hold dropped: this player's takedown is playing"); h = g_CCHeld.erase(h); continue; }
        if (gone || ms - h->second > 12000 || (s->second.state != kUp && ms - h->second > 1500)) { if (!gone) CCHold(h->first, false); if (!gone && s->second.state == kUp) NpcCallSeqEnd(s->second.a); FileLog("[GL-NPC] fist fight hold released (%s)", gone ? "victim gone" : "timeout/KO"); h = g_CCHeld.erase(h); } else ++h;
    }
    for (NpcActPayload& p : tx) { p.Seq = ++g_ActSeq; if (FightOver(p)) { NpcPoseUnwatch(p.Victim, Pose::kTouched); NpcPoseWatch(p.Victim, Pose::kTouched, 1500); }
        else NpcPoseWatch(p.Victim, Pose::kTouched, p.P2 == 0xCC000001u ? 15000 : 3500);
        send(PacketType::NpcAct, &p, sizeof p, true); ++g_ActSent;
        auto it = g_St.find(p.Victim); char nm[64] = "?"; if (it != g_St.end() && it->second.a) Name(it->second.a, nm, sizeof nm);
        if (g_ActSent <= 40) FileLog("[GL-NPC] tx victim reaction '%s': caller exe+0x%X p2=%u p3=%u p6=%u p7=%u p8=0x%X p9=%u", nm, p.Caller, p.P2, p.P3, p.P6, (unsigned)p.P7, p.P8, p.P9); }
    for (const NpcActPayload& p : rx) {
        auto it = g_St.find(p.Victim);
        if (it == g_St.end() || !it->second.a || ms - it->second.seenMs > 1000) { ++g_ActMiss; if (g_ActMiss <= 10) FileLog("[GL-NPC] rx victim reaction: victim %016llx not known here", (unsigned long long)p.Victim); continue; }
        if (g_Twin.count(p.Victim)) continue;
        char nm[64]; Name(it->second.a, nm, sizeof nm);
        if (InFight(it->second.a) || Twin::Within(it->second.me.held, ms, Twin::kLookMs)) { static uint32_t n = 0; if (n++ < 30) FileLog("[GL-NPC] rx reaction p2=0x%X on '%s' not taken: this player is fighting them", p.P2, nm); continue; }
        if (g_SeqAct.count(p.Victim)) { static uint32_t n = 0; if (n++ < 30) FileLog("[GL-NPC] rx victim reaction on '%s' not applied: this player is taking them down (p2=0x%X)", nm, p.P2); continue; }
        const bool ok = NpcCallVictimAct(it->second.a, p); if (ok) {
            ++g_ActApplied;
            if (ms >= it->second.bumpUntil) it->second.reactRxMs = ms;
        }
        if (ok && p.P2 == 0xCC000001u) { g_CCHeld[p.Victim] = ms; FileLog("[GL-NPC] rx fist fight start on '%s' (controlled, close-combat states)", nm); }
        else if (ok && (p.P2 == 0xCC000002u || p.P2 == 0xCC000003u)) { static uint32_t s_Fl = 0; if (s_Fl++ < 30) FileLog("[GL-NPC] rx punch flinch on '%s' (request 0x%X)", nm, p.P2 == 0xCC000002u ? 0xA9 : 0xAA); }
        else if (ok && FightOver(p) && g_CCHeld.erase(p.Victim)) { CCHold(p.Victim, false); NpcCallSeqEnd(it->second.a); FileLog("[GL-NPC] rx fist fight end on '%s' (released)", nm); }
        if (g_ActApplied + g_ActMiss <= 60) FileLog("[GL-NPC] rx victim reaction '%s': caller exe+0x%X p2=%u p3=%u p8=0x%X -> %s", nm, p.Caller, p.P2, p.P3, p.P8, ok ? "applied" : "FAULT / unavailable");
    }
}
}void NpcSyncOnClearScene_Closets() { g_Lift.clear(); std::lock_guard<std::mutex> l(g_ClMu); g_Closets.clear(); g_ClTx.clear(); g_ClRx.clear(); g_ClCur = nullptr; g_ClRxComp = nullptr; g_CeMine = nullptr; g_CeGuest.clear(); }
void NpcSyncInstallContainerRegistry() {
    InstallClosetHooks();
    void** slot = (void**)(ExeBase() + kContVtRva + kContInitSlot * 8);
    __try {
        if (*slot != (void*)(ExeBase() + kContInitRva)) { FileLog("[GL-NPC] container registry: vtable slot %u is not exe+0x%X -> container replay unavailable", kContInitSlot, kContInitRva); return; }
        DWORD old; if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return;
        o_ContInit = (ContInitFn)*slot; *slot = (void*)&H_ContInit; VirtualProtect(slot, 8, old, &old);
        FileLog("[GL-NPC] container registry installed (ZHM5BodyContainer init slot %u)", kContInitSlot);
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-NPC] container registry install FAULT"); }
}
void NpcSyncQueueContainer(int kind, void* mv) {
    uint64_t ck = 0, ak = 0;
    __try {
        uint8_t* m = (uint8_t*)mv; void* c = *(void**)(m + 0x6d0); void* a = *(void**)(m + 0x50);
        if (!c || !a) return;
        ck = EntityKeyOfObj(c); ak = EntityKeyOfObj(a);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (!ck || !ak) return;
    std::lock_guard<std::mutex> l(g_ContMu); g_ContTx.push_back({ (uint8_t)kind, ck, ak, GetTickCount64() });
}
void NpcSyncOnContainer(const uint8_t* body, size_t len) {
    if (len < sizeof(NpcContainerPayload)) return;
    NpcContainerPayload p; std::memcpy(&p, body, sizeof p);
    std::lock_guard<std::mutex> l(g_ContMu); g_ContRx.push_back({ p.Kind, p.ContainerKey, p.ActorKey, GetTickCount64(), p.Shown });
}
namespace {
bool DumpSeqLive(void* h) { __try { return h && *(int*)((uint8_t*)h + 0x124) >= 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool CopyAlias(const uint8_t* e, char* o, int cap) {
    const uint32_t hdr = *(const uint32_t*)e; const char* p = *(const char* const*)(e + 8);
    if (!p || (hdr & 0xC0000000u) != 0x80000000u) return false;
    const uint32_t n = hdr & 0x3fffffffu; if (n == 0 || n >= (uint32_t)cap) return false;
    std::memcpy(o, p, n); o[n] = 0; return o[0] != 0;
}
bool DumpClipNames(void* container, char* a, int ac, char* b, int bc, int* kindOut) {
    __try {
        const int kind = *(int*)((uint8_t*)container + 0x7c);
        const int alt = *(int*)((uint8_t*)container + 0x110) != 0 ? 1 : 0;
        if (kind < 0 || kind > 4) return false;
        if (kindOut) *kindOut = kind;
        const uint8_t* e = ExeBase() + 0x236cf70_rva + (kind * 2 + alt) * 0x20;
        return CopyAlias(e, a, ac) && CopyAlias(e + 0x10, b, bc);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
int StartContainerCarry(void* actor, void* container, void** seqOut) {
    if (!actor || !container) return 0;
    char na[160] = {}, nb[160] = {}; int kind = -1;
    const bool named = DumpClipNames(container, na, (int)sizeof na, nb, (int)sizeof nb, &kind);
    uint64_t cref = 0;
    __try { ZEntityRef cr; EntityOf(container, cr); cref = *(uint64_t*)&cr; } __except (EXCEPTION_EXECUTE_HANDLER) { cref = 0; }
    const bool prepped = NpcCallDumpBodyPrep(actor, container, cref);
    void* h = NpcCallSeqStart(actor, named ? na : "DumpBodyInContainer", named ? nb : "MR_Controlled_DumpBodyInContainer_DumpBodyInContainer", 1, 0.f, 0);
    if (h && !DumpSeqLive(h)) { NpcSeqRelease(h); NpcCallSeqEnd(actor); h = nullptr; }
    if (!h) h = NpcCallSeqStart(actor, "RootNode|FullBody|SpecialKills|Hitman01_SpecialKillsRef|DumpBodyInContainer|DumpBodyInContainer", "MR_Controlled_DumpBodyInContainer_DumpBodyInContainer", 1, 0.f, 0);
    if (!DumpSeqLive(h)) { if (h) { NpcSeqRelease(h); NpcCallSeqEnd(actor); } FileLog("[GL-NPC] dump clip unavailable (kind %d, ragdoll released %s)", kind, prepped ? "yes" : "no"); return 0; }
    bool linked = false;
    __try {
        ZEntityRef ar, cr; EntityOf(actor, ar); EntityOf(container, cr);
        auto* sp = ar ? ar.QueryInterface<ZSpatialEntity>() : nullptr;
        if (sp) { const SMatrix m = sp->GetObjectToWorldMatrix(); static_assert(sizeof(SMatrix) == 64, "sequence placement is one SMatrix"); std::memcpy((uint8_t*)h + 0x60, &m, 64); }
        *((uint8_t*)h + 0x50) = 0; *(float*)((uint8_t*)h + 0x54) = 1.f;
        uint8_t* comp = *(uint8_t**)((uint8_t*)actor + 0x508);
        if (!comp) { uint8_t* sub = (uint8_t*)actor + 0x2e8; comp = (uint8_t*)(*(void*(**)(void*))(*(uint8_t**)sub + 0xa0))(sub); }
        if (comp) {
            *(uint64_t*)(comp + 0xb8) = *(uint64_t*)&cr; *(uint64_t*)(comp + 0xc0) = (uint64_t)container;
            uint8_t* n1 = *(uint8_t**)(comp + 0x10); uint8_t* net = n1 ? *(uint8_t**)(n1 + 0x10) : nullptr;
            if (net) { ((void(*)(void*, int))(ExeBase() + 0x3b0030_rva))(net, 0); linked = true; }
        }
        uint8_t* sub = (uint8_t*)actor + 0x2e8;
        uint8_t* kn = (uint8_t*)(*(void*(**)(void*))(*(uint8_t**)sub + 0xa0))(sub);
        if (kn) { uint8_t* n1 = *(uint8_t**)(kn + 0x10); uint8_t* net = n1 ? *(uint8_t**)(n1 + 0x10) : nullptr; if (net) ((void(*)(void*, int, float))(ExeBase() + 0x3b01a0_rva))(net, 0x28, *(float*)(ExeBase() + 0x1fc2f20_rva)); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { linked = false; }
    if (seqOut) *seqOut = h; else NpcSeqRelease(h);
    FileLog("[GL-NPC] dump clip '%s' on the body (kind %d, ragdoll released %s, container linked %s)", named ? na : "DumpBodyInContainer", kind, prepped ? "yes" : "no", linked ? "yes" : "no");
    return 1;
}
void ContainerStep(uint64_t ms, const NpcSendFn& send) {
    std::vector<ContMsg> tx, rx; { std::lock_guard<std::mutex> l(g_ContMu); tx.swap(g_ContTx); rx.swap(g_ContRx); }
    for (const ContMsg& m : tx) {
        NpcContainerPayload p{}; p.ContainerKey = m.ck; p.ActorKey = m.ak; p.Kind = m.kind; p.Seq = ++g_Seq;
        auto ai = g_St.find(m.ak); if (m.kind == kContOpen && ai != g_St.end()) { p.Shown = CalibFreeze(m.ak, ai->second) ? 1 : 2; if (p.Shown == 2) LiftBegin(m.ak, ms); } else LiftEnd(m.ak);
        FileLog("[GL-NPC] tx container %s container=%016llx body=%016llx%s", m.kind == kContOpen ? "open" : "dump", (unsigned long long)m.ck, (unsigned long long)m.ak, p.Shown == 2 ? ", the lift goes out as a whole pose" : "");
        send(PacketType::NpcContainer, &p, sizeof p, true);
        if (ai != g_St.end() && m.kind == kContOpen) { St& cs = ai->second; if (CalibFreeze(m.ak, cs)) { cs.carryUntil = ms + 9000; FileLog("[GL-NPC] carry: streaming the animated skeleton of body=%016llx until the container dump", (unsigned long long)m.ak); } else cs.carryUntil = 0; }
        if (ai != g_St.end() && m.kind == kContDump) { ai->second.carryUntil = 0; g_Calib.erase(m.ak); }
        if (ai != g_St.end()) { ai->second.contUntil = ms + (m.kind == kContOpen ? 12000 : 3500);  }
    }
    std::vector<ContMsg> keep;
    for (const ContMsg& m : rx) {
        auto it = g_St.find(m.ak);
        void* c = FindContainer(m.ck);
        const bool bodyReady = it != g_St.end() && it->second.a && ms - it->second.seenMs <= 1000 && it->second.state != kUp;
        if (!c || (m.kind == kContDump && !bodyReady)) {
            if (ms - m.atMs < kPendingTtlMs) keep.push_back(m); else FileLog("[GL-NPC] rx container %s dropped: container %s, body %s", m.kind == kContOpen ? "open" : "dump", c ? "found" : "NOT found", bodyReady ? "ready" : "not ready");
            continue;
        }
        if (m.kind == kContOpen) {
            const int r = OpenContainer(c); ++g_Applied;
            if (r != 0) FileLog("[GL-NPC] rx container open -> %s", r > 0 ? "opening" : "UNAVAILABLE");
            auto bi = g_St.find(m.ak);
            const bool ready = bi != g_St.end() && bi->second.a && ms - bi->second.seenMs <= 1000 && bi->second.state != kUp;
            if (!ready) { if (ms - m.atMs < kPendingTtlMs) keep.push_back(m); else FileLog("[GL-NPC] rx container open: lid handled, the body was never ready"); continue; }
            St& bs = bi->second;
            if (bs.carryGot) { bs.rdrag = false; bs.tp = bs.tpHold = false; bs.pull = false; bs.carryWait = 0; continue; }
            if (m.shown) {
                if (m.shown == 2) { bs.rdrag = false; bs.tp = bs.tpHold = false; bs.pull = false; bs.carryWait = 0; bs.poseActive = false; FileLog("[GL-NPC] rx container open: the lift comes as a whole pose"); }
                continue;
            }
            if (ms - m.atMs < 150) { keep.push_back(m); continue; }
            if (!bs.carryAnim) {
                float cp[3] = {}; if (ContainerPos(c, cp)) std::memcpy(bs.tpPos, cp, 12);
                if (bs.poseKin) { HoldBodies(bs.a, 1); bs.poseKin = false; }
                bs.rdrag = false; bs.tp = false; bs.tpHold = false;
                bs.pull = false; bs.carryGot = false; bs.poseActive = false;
                void* seq = nullptr;
                if (StartContainerCarry(bs.a, c, &seq)) { bs.carryAnim = true; bs.dumpSeq = seq; bs.dumpRootN = 0; bs.carryWait = 0; FileLog("[GL-NPC] rx container open: DumpBodyInContainer playing on the body"); }
                else { bs.carryWait = ms + 1000; FileLog("[GL-NPC] rx container open: dump animation unavailable, arc fallback after 1 s, container at (%.2f,%.2f,%.2f)", cp[0], cp[1], cp[2]); }
            }
            continue;
        }
        St& st = it->second; char nm[64]; Name(st.a, nm, sizeof nm); Events().TheirBody(nm);
        const int o = OpenContainer(c);
        auto h = SDK()->GetLocalPlayer(); const uint64_t he = (h && h.m_entityRef) ? *(const uint64_t*)&h.m_entityRef : 0;
        const int r = DumpIntoContainer(c, st.a, he); ++g_Applied;
        bool animNear = false;
        const bool rooted = st.dumpRootN > 0;
        if (st.carryAnim) {
            NpcCallSeqEnd(st.a);
            if (st.dumpSeq) { NpcSeqRelease(st.dumpSeq); st.dumpSeq = nullptr; }
            __try { const float dur = *(float*)(ExeBase() + 0x1fc2f20_rva); ((void(*)(void*, int, float, float, void*))(ExeBase() + 0x15d770_rva))(st.a, 0, dur, dur, nullptr); } __except (EXCEPTION_EXECUTE_HANDLER) {}
            st.carryAnim = false; st.poseActive = false; st.poseUntil = 0; st.carryGot = false; st.carryWait = 0;
            float bp[3] = {}, cp0[3] = {};
            if (BodyPos(st.ref, bp) && ContainerPos(c, cp0)) { animNear = std::fabs(bp[0] - cp0[0]) < 1.2f && std::fabs(bp[1] - cp0[1]) < 1.2f && std::fabs(bp[2] - cp0[2]) < 1.5f; FileLog("[GL-NPC] rx container dump: animation ended at (%.2f,%.2f,%.2f), container (%.2f,%.2f,%.2f) -> %s", bp[0], bp[1], bp[2], cp0[0], cp0[1], cp0[2], animNear ? "near the crate" : "away from the crate"); }
        }
        const bool carried = st.carryGot && st.poseN > 0; const float end[3] = { st.poseTgt[0][9], st.poseTgt[0][10], st.poseTgt[0][11] };
        if (rooted) FileLog("[GL-NPC] rx container dump: received %u roots, final position checked independently", st.dumpRootN);
        st.pull=false; st.rdrag=false; st.poseActive=false; st.carryWait=0;
        st.dumpRootN = 0;
        { float cp[3] = {}; st.carryGot = false; st.poseUntil = 0;    if (ContainerPos(c, cp)) { if (!st.tp) st.tpFrom = false; st.tp = true; st.tpHold = true; st.tpDur = 0; st.tpUntil = ms + 2500; std::memcpy(st.tpPos, cp, 12); st.pull = false;
            const bool inside = carried && std::fabs(end[0] - cp[0]) < 0.9f && std::fabs(end[1] - cp[1]) < 0.9f && std::fabs(end[2] - cp[2]) < 1.0f;
            if (inside) { st.tpPos[0] = end[0]; st.tpPos[1] = end[1]; st.tpPos[2] = end[2] - 0.35f; }
            else if (st.poseKin) { HoldBodies(st.a, 1); st.poseKin = false; }
            FileLog("[GL-NPC] rx container dump: container (%.2f,%.2f,%.2f), carried body ended at (%.2f,%.2f,%.2f) -> %s", cp[0], cp[1], cp[2], end[0], end[1], end[2], inside ? "kept there" : "body teleport"); } else FileLog("[GL-NPC] rx container dump: container has no world position -> no teleport"); }
        int32_t life = 0, kind = 0; uint64_t fl = 0; if (ReadDiag(st.a, life, kind, fl)) { st.hid = (fl & kHiddenMask) != 0; st.flags = fl; }
        if (!st.hid && SetBodyHidden(st.a,true)>0 && ReadDiag(st.a,life,kind,fl)) {
            st.hid=(fl & kHiddenMask)!=0; st.flags=fl;
        }
        FileLog("[GL-NPC] rx container dump '%s': open %d, dump handler %s, body hidden flag now %d", nm, o, r > 0 ? "ok" : (r == 0 ? "FAULT" : "UNAVAILABLE"), (int)st.hid);
    }
    if (!keep.empty()) { std::lock_guard<std::mutex> l(g_ContMu); g_ContRx.insert(g_ContRx.end(), keep.begin(), keep.end()); }
}
}
void NpcSyncOnPose(const uint8_t* body, size_t len) {
    if (len < sizeof(NpcPoseHeader)) return;
    NpcPoseHeader h; std::memcpy(&h, body, sizeof h);
    if (h.Count == 0 || h.Count > kMaxPoseBodies || len < sizeof h + (size_t)h.Count * 48) return;
    std::lock_guard<std::mutex> l(g_Mu);
    PoseRx& r = g_PoseRx[h.Key];
    if (!r.data.empty() && ((const NpcPoseHeader*)r.data.data())->Final && !h.Final) return;
    r.data.assign(body, body + sizeof h + (size_t)h.Count * 48); r.atMs = GetTickCount64();
}

void ProbeHeroes(uint64_t ms) {
    static uint64_t last = 0; static int runs = 0; if (true || runs >= 6 || ms - last < 20000) return; last = ms; ++runs;
    int found = 0; uint32_t seen = 0;
    __try {
        if (!Globals::EntityManager) return;
        auto& inf = Globals::EntityManager->m_Entities.m_info; if (!inf.m_pBuckets || !inf.m_pNodes) return;
        uint8_t* B = ExeBase(); using IfaceFn = void*(*)(void*, const void*);
        for (uint32_t i = 0; i < inf.m_nBuckets; ++i) {
            uint32_t idx = inf.m_pBuckets[i];
            while (idx != UINT32_MAX) {
                auto& n = inf.m_pNodes[idx]; ++seen; ZEntityRef& ref = n.m_data.second; void* obj = *(void**)&ref;
                if (obj) {
                    __try {
                        uint8_t* c = (uint8_t*)((IfaceFn)(B + kFnIface))(obj, B + kHeroTypeId);
                        if (c) {
                            uint8_t* cur = *(uint8_t**)(c + 0xAA0); uint8_t* mv0 = *(uint8_t**)(c + 0xAA8); uint8_t* vt = *(uint8_t**)c;
                            FileLog("[GL-AVATAR] hero component %p key=%016llx vtable exe+0x%llX movement now %s exe+0x%llX, array[0]=%p, local=%d",
                                    c, (unsigned long long)EntityKey(ref), vt ? (unsigned long long)(vt - B) : 0ull, cur ? "vtable" : "NULL", (cur && *(uint8_t**)cur) ? (unsigned long long)(*(uint8_t**)cur - B) : 0ull, mv0, c == HeroCtl() ? 1 : 0);
                            ++found;
                        }
                    } __except (EXCEPTION_EXECUTE_HANDLER) {}
                }
                idx = (uint32_t)n.m_iNext;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-AVATAR] probe FAULT after %u entities", seen); }
    FileLog("[GL-AVATAR] probe #%d: %u entities walked, %d hero components", runs, seen, found);
}
void MovePoll(uint64_t ms) {
    static uint8_t* lastVt = nullptr; static int lastType = -2; static uint32_t n = 0; static uint64_t lastMs = 0;
    if (n >= 300 || ms - lastMs < 33) return; lastMs = ms;
    __try {
        uint8_t* h = HeroCtl(); if (!h) return; uint8_t* cur = *(uint8_t**)(h + 0xAA0); if (!cur) return;
        uint8_t* vt = *(uint8_t**)cur; int type = *(int*)(cur + 0x28);
        if (vt == lastVt && type == lastType) return;
        uint8_t* B = ExeBase(); FileLog("[GL-MOVE] hero movement now type %d vtable exe+0x%llX (was type %d exe+0x%llX)", type, (unsigned long long)(vt - B), lastType, lastVt ? (unsigned long long)(lastVt - B) : 0ull);
        lastVt = vt; lastType = type; ++n;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
namespace {
const uint32_t kMoveToVtRva = 0x1d858c8_rva, kMoveToCtorRva = 0x7945d0_rva, kAllocHolderRva = 0x39050_rva, kMoveToSize = 0x80, kMoveToTypeId = 0x5f;
struct OrdRaw { void* actor = nullptr; bool moveTo = false; uint8_t params[0x28] = {}; uint32_t typeId = 0; char cls[64] = {}; };
std::mutex g_OrdMu;
struct OrdMember { void* member; uint64_t seenMs; };
std::unordered_map<void*, OrdMember> g_OrdMembers;
std::unordered_map<void*, void*> g_OwnMembers;
std::vector<NpcOrderPayload> g_OrdTx; std::vector<void*> g_OrdTxActor; std::vector<NpcOrderPayload> g_OrdRx;
std::atomic<bool> g_OrdAuth{ false };
uint32_t g_OrdMoveSeen = 0, g_OrdNoKey = 0;
uint32_t g_OrdSeen = 0, g_OrdSent = 0, g_OrdApplied = 0, g_OrdSkipped = 0, g_OrdFailed = 0, g_OrdSeq = 0, g_OrdYield = 0; int g_OrdClsLogged = 0;
struct OrdCls { char name[64]; uint32_t n; }; OrdCls g_OrdCls[40]; int g_OrdClsN = 0;
bool ReadOrderSeh(void* member, void* order, uint32_t, OrdRaw& o) {
    __try {
        o.actor = *(void**)((uint8_t*)member + 0x88); if (!o.actor) return false;
        o.moveTo = *(void**)order == ExeBase() + kMoveToVtRva;
        o.typeId = *(uint32_t*)((uint8_t*)order + 0x14);
        if (o.moveTo) std::memcpy(o.params, (uint8_t*)order + 0x50, sizeof o.params);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void* BuildMoveTo(void* actor, const uint8_t* params) {
    __try {
        uint8_t* base = ExeBase();
        using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t); using CtorFn = void*(*)(void*, void*, void**);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        void* mem = fn(al, kMoveToSize, &z, 0); if (!mem) return nullptr;
        std::memset(mem, 0, kMoveToSize);
        void* ref = actor; ((CtorFn)(base + kMoveToCtorRva))(mem, nullptr, &ref);
        if (*(void**)mem != base + kMoveToVtRva || *(uint32_t*)((uint8_t*)mem + 0x14) != kMoveToTypeId) return nullptr;
        std::memcpy((uint8_t*)mem + 0x50, params, 0x28);
        return mem;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
bool MemberOwnsActor(void* member, void* actor) { __try { return *(void**)((uint8_t*)member + 0x88) == actor; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void ReleaseOrder(void* order) { __try { int* rc = (int*)((uint8_t*)order + 0x10); if (*rc > 1) --*rc; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
const uint32_t kApprVt = 0x1d85608_rva, kCombVt = 0x1d85628_rva, kFleeVt = 0x1d85808_rva, kAgitVt = 0x1d85668_rva, kMoveVt = 0x1d858c8_rva, kHelpVt = 0x1d857e8_rva, kFaceVt = 0x1d85868_rva, kActVt = 0x1d85648_rva, kGenVt = 0x1d857c8_rva, kSitVt = 0x1d75a50_rva, kFindRecRva = 0x11892d0_rva, kRecMgrRva = 0x31b8b80_rva;
const uint32_t kSitNameRva = 0x46365a8_rva, kSitSlot0Rva = 0x12ea80_rva;
const uint32_t kSenVt = 0x1d858a8_rva, kSenNameRva = 0x463fb70_rva, kSenSlot0Rva = 0x295e70_rva, kSenIfaceRva = 0x4637250_rva;
const uint32_t kRepVt = 0x1d85888_rva, kRepNameRva = 0x463fb88_rva, kRepSlot0Rva = 0x295ee0_rva;
const uint32_t kGpVt = 0x1d85788_rva, kGpNameRva = 0x463fbe8_rva, kGpSlot0Rva = 0x296070_rva, kGpIfaceRva = 0x4647e30_rva;
const uint32_t kJumpVt = 0x1d857a8_rva, kJumpNameRva = 0x463fc00_rva, kJumpSlot0Rva = 0x296010_rva;
const uint32_t kFormVt = 0x1d85828_rva, kFormNameRva = 0x463fc48_rva;
const uint32_t kEscVt = 0x1d85848_rva, kEscNameRva = 0x463fca8_rva, kEscSlot0Rva = 0x2961c0_rva, kEscPushRva = 0x84ba0_rva;
const uint32_t kFaceCtorRva = 0x793ef0_rva, kActCtorRva = 0x793720_rva, kGenCtorRva = 0x794290_rva, kActorMgrRva = 0x30eafd8_rva, kAiClockRva = 0x3c28d08_rva;
const uint32_t kMemberCtorRva = 0x142ec0_rva, kMemberSize = 0xA0, kMoveToNameRva = 0x463fbd0_rva;
struct AlertTx { void* actor; NpcAlertPayload p; };
struct AlertRx { NpcAlertPayload p; uint64_t deadline; };
std::vector<AlertTx> g_AlTx; std::vector<AlertRx> g_AlRx;
struct AlStamp { uint64_t ms; int cls; };
std::unordered_map<void*, AlStamp> g_AlLocal;
std::unordered_map<void*, AlStamp> g_AlEcho;
int64_t g_DistStamp = 0; float g_DistPos[3] = {};
uint32_t g_AlMembers = 0, g_AlSeen = 0, g_AlSent = 0, g_AlApplied = 0, g_AlFailed = 0, g_AlSkLocal = 0, g_AlSkMember = 0, g_AlSkRec = 0, g_AlSkDown = 0, g_AlSeq = 0, g_AlRx0 = 0;
int AlertClass(void* order) {
    __try {
        void* vt = *(void**)order; uint8_t* b = ExeBase();
        if (vt == b + kApprVt) return 1; if (vt == b + kCombVt) return 2; if (vt == b + kFleeVt) return 3; if (vt == b + kAgitVt) return 4; if (vt == b + kMoveVt) return 5; if (vt == b + kHelpVt) return 6; if (vt == b + kFaceVt) return 7; if (vt == b + kActVt) return 8; if (vt == b + kGenVt) return 9; if (vt == b + kSitVt) return 10; if (vt == b + kSenVt) return 11; if (vt == b + kRepVt) return 12; if (vt == b + kGpVt) return 13; if (vt == b + kJumpVt) return 14; if (vt == b + kFormVt) return 15; if (vt == b + kEscVt) return 16;
        return 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
constexpr uint32_t kNames = 0x463fb70, kNamesSize = 0x200, kNameStep = 0x18;
uint32_t NameOut(uint64_t name) { const uint64_t at = name - (uint64_t)(ExeBase() + kSenNameRva); return at < kNamesSize && at % kNameStep == 0 ? kNames + (uint32_t)at : 0; }
void* NameIn(uint32_t name) { const uint32_t at = name - kNames; return at < kNamesSize && at % kNameStep == 0 ? ExeBase() + kSenNameRva + at : ExeBase() + kMoveToNameRva; }
bool ReadAlertSeh(void* order, uint32_t flag, int cls, NpcAlertPayload& p) {
    __try {
        const uint8_t* o = (const uint8_t*)order;
        if (cls == 9) {
            const uint32_t tid = *(const uint32_t*)(o + 0x14); if (tid == 0 || tid > 0x400) return false;
            std::memset(p.Raw, 0, sizeof p.Raw); p.Cls = 9; p.Flag = flag; p.TypeId = tid; p.Pos[0] = p.Pos[1] = p.Pos[2] = p.Pos[3] = 0; p.Pad[0] = p.Pad[1] = p.Pad[2] = 0;
            p.NameRva = NameOut(*(const uint64_t*)(o + 0x18));
            return true;
        }
        if (cls == 8) {
            std::memset(p.Raw, 0, sizeof p.Raw);
            const uint32_t hdr = *(const uint32_t*)(o + 0x50); const char* s = *(const char* const*)(o + 0x58); const uint32_t len = hdr & 0x3fffffffu;
            if (!s || len == 0 || len > 96) return false;
            for (uint32_t i = 0; i < len; ++i) { const unsigned char c = (unsigned char)s[i]; if (c < 0x20 || c > 0x7e) return false; }
            std::memcpy(p.Raw, s, len);
            const float rad = *(const float*)(o + 0x70); if (!std::isfinite(rad) || rad < 0.f || rad > 1000.f) return false;
            p.Cls = 8; p.Flag = flag; p.TypeId = *(const uint32_t*)(o + 0x14); p.Pos[0] = rad; p.Pos[1] = p.Pos[2] = p.Pos[3] = 0;
            p.Pad[0] = o[0x90]; p.Pad[1] = o[0x91]; p.Pad[2] = o[0x92];
            p.NameRva = NameOut(*(const uint64_t*)(o + 0x18));
            return true;
        }
        if (cls == 7) {
            std::memset(p.Raw, 0, sizeof p.Raw); std::memcpy(p.Raw, o, 0x70);
            const float h = *(const float*)(o + 0x54); if (!std::isfinite(h)) return false;
            p.Cls = 7; p.Flag = flag; p.TypeId = *(const uint32_t*)(o + 0x14); p.Pos[0] = h; p.Pos[1] = p.Pos[2] = p.Pos[3] = 0; p.Pad[0] = 0;
            p.NameRva = NameOut(*(const uint64_t*)(o + 0x18));
            uint8_t* base = ExeBase(); uint8_t* mgr = *(uint8_t**)(base + kActorMgrRva);
            if (mgr && mgr[0x80]) {
                const int64_t clock = *(const int64_t*)(base + kAiClockRva), stamp = *(const int64_t*)(mgr + 0x98);
                const float* d = (const float*)(mgr + 0x70);
                const bool own = g_DistStamp != 0 && stamp == g_DistStamp && std::fabs(d[0] - g_DistPos[0]) < 0.05f && std::fabs(d[1] - g_DistPos[1]) < 0.05f && std::fabs(d[2] - g_DistPos[2]) < 0.05f;
                if (!own && clock >= stamp && clock - stamp < 0x200000 && std::isfinite(d[0]) && std::isfinite(d[1]) && std::isfinite(d[2]) && std::fabs(d[0]) < 1.0e6f && std::fabs(d[1]) < 1.0e6f && std::fabs(d[2]) < 1.0e6f) {
                    p.Pos[1] = d[0]; p.Pos[2] = d[1]; p.Pos[3] = d[2]; p.Pad[0] = 1;
                }
            }
            return true;
        }
        if (cls == 10) {
            if (*(const uint32_t*)(o + 0x14) != 0x3d) return false;
            const uint8_t* rec = *(const uint8_t* const*)(o + 0x40); if (!rec) return false;
            const float* rp = (const float*)(rec + 0x10);
            if (!std::isfinite(rp[0]) || !std::isfinite(rp[1]) || !std::isfinite(rp[2]) || !std::isfinite(rp[3])) return false;
            if (std::fabs(rp[0]) > 1.0e6f || std::fabs(rp[1]) > 1.0e6f || std::fabs(rp[2]) > 1.0e6f) return false;
            std::memset(p.Raw, 0, sizeof p.Raw);
            p.Cls = 10; p.Flag = flag; p.TypeId = 0x3d; p.Pos[0] = rp[0]; p.Pos[1] = rp[1]; p.Pos[2] = rp[2]; p.Pos[3] = rp[3]; p.Pad[0] = p.Pad[1] = p.Pad[2] = 0;
            p.NameRva = NameOut(*(const uint64_t*)(o + 0x18));
            return true;
        }
        if (cls == 11) {
            const uint32_t type = *(const uint32_t*)(o + 0x14); if (type == 0 || type > 0x400) return false;
            void* target = *(void**)(o + 0x50); uint64_t tk = 0;
            if (target) { tk = EntityKeyOfObj(target); if (!tk) return false; }
            std::memset(p.Raw, 0, sizeof p.Raw); std::memcpy(p.Raw, &tk, 8);
            p.Cls = 11; p.Flag = flag; p.TypeId = type; p.Pos[0] = p.Pos[1] = p.Pos[2] = p.Pos[3] = 0; p.Pad[0] = p.Pad[1] = p.Pad[2] = 0;
            p.NameRva = NameOut(*(const uint64_t*)(o + 0x18));
            return true;
        }
        if (cls == 12) {
            if (*(const uint32_t*)(o + 0x14) != 0x46) return false;
            const float* rp = (const float*)(o + 0x30);
            if (!std::isfinite(rp[0]) || !std::isfinite(rp[1]) || !std::isfinite(rp[2]) || !std::isfinite(rp[3])) return false;
            if (std::fabs(rp[0]) > 1.0e6f || std::fabs(rp[1]) > 1.0e6f || std::fabs(rp[2]) > 1.0e6f) return false;
            std::memset(p.Raw, 0, sizeof p.Raw);
            p.Cls = 12; p.Flag = flag; p.TypeId = 0x46; p.Pos[0] = rp[0]; p.Pos[1] = rp[1]; p.Pos[2] = rp[2]; p.Pos[3] = rp[3];
            p.Pad[0] = o[0x50]; p.Pad[1] = o[0x51]; p.Pad[2] = 0;
            p.NameRva = NameOut(*(const uint64_t*)(o + 0x18));
            return true;
        }
        if (cls == 13) {
            if (*(const uint32_t*)(o + 0x14) != 0x4e) return false;
            void* post = *(void**)(o + 0x50); uint64_t tk = 0;
            if (post) { tk = EntityKeyOfObj(post); if (!tk) return false; }
            std::memset(p.Raw, 0, sizeof p.Raw); std::memcpy(p.Raw, &tk, 8);
            p.Cls = 13; p.Flag = flag; p.TypeId = 0x4e; p.Pos[0] = p.Pos[1] = p.Pos[2] = p.Pos[3] = 0; p.Pad[0] = o[0x60]; p.Pad[1] = p.Pad[2] = 0;
            p.NameRva = NameOut(*(const uint64_t*)(o + 0x18));
            return true;
        }
        if (cls == 14) {
            if (*(const uint32_t*)(o + 0x14) != 0x60) return false;
            const float* rp = (const float*)(o + 0x60);
            if (!std::isfinite(rp[0]) || !std::isfinite(rp[1]) || !std::isfinite(rp[2]) || !std::isfinite(rp[3])) return false;
            if (std::fabs(rp[0]) > 1.0e6f || std::fabs(rp[1]) > 1.0e6f || std::fabs(rp[2]) > 1.0e6f) return false;
            std::memset(p.Raw, 0, sizeof p.Raw);
            p.Cls = 14; p.Flag = flag; p.TypeId = 0x60; p.Pos[0] = rp[0]; p.Pos[1] = rp[1]; p.Pos[2] = rp[2]; p.Pos[3] = rp[3]; p.Pad[0] = p.Pad[1] = p.Pad[2] = 0;
            p.NameRva = NameOut(*(const uint64_t*)(o + 0x18));
            return true;
        }
        if (cls == 15) {
            if (*(const uint32_t*)(o + 0x14) != 0x61) return false;
            const float* rp = (const float*)(o + 0x50);
            if (!std::isfinite(rp[0]) || !std::isfinite(rp[1]) || !std::isfinite(rp[2]) || !std::isfinite(rp[3])) return false;
            if (std::fabs(rp[0]) > 1.0e6f || std::fabs(rp[1]) > 1.0e6f || std::fabs(rp[2]) > 1.0e6f) return false;
            std::memset(p.Raw, 0, sizeof p.Raw); std::memcpy(p.Raw, o + 0x60, 8);
            p.Cls = 15; p.Flag = flag; p.TypeId = 0x61; p.Pos[0] = rp[0]; p.Pos[1] = rp[1]; p.Pos[2] = rp[2]; p.Pos[3] = rp[3]; p.Pad[0] = p.Pad[1] = p.Pad[2] = 0;
            p.NameRva = NameOut(*(const uint64_t*)(o + 0x18));
            return true;
        }
        if (cls == 16) {
            if (*(const uint32_t*)(o + 0x14) != 0x72) return false;
            const float* dest = (const float*)(o + 0x30);
            if (!std::isfinite(dest[0]) || !std::isfinite(dest[1]) || !std::isfinite(dest[2]) || !std::isfinite(dest[3])) return false;
            if (std::fabs(dest[0]) > 1.0e6f || std::fabs(dest[1]) > 1.0e6f || std::fabs(dest[2]) > 1.0e6f) return false;
            const uint64_t flags = *(const uint64_t*)(o + 0x60);
            const bool inl = ((flags >> 62) & 1) != 0;
            const uint8_t* data = nullptr; uint32_t n = 0;
            if (!inl) {
                const uint8_t* bgn = *(const uint8_t* const*)(o + 0x50); const uint8_t* end = *(const uint8_t* const*)(o + 0x58);
                if (bgn && end >= bgn) { n = (uint32_t)((end - bgn) / 16); data = bgn; }
            } else { n = (uint32_t)(flags & 0xff); data = o + 0x50; }
            std::memset(p.Raw, 0, sizeof p.Raw);
            uint8_t extras = 0; bool fit = n <= 9;
            if (fit && n > 1) {
                for (uint32_t i = 1; i < n; ++i) {
                    const float* w = (const float*)(data + i * 16);
                    if (!std::isfinite(w[0]) || !std::isfinite(w[1]) || !std::isfinite(w[2]) || !std::isfinite(w[3])) { fit = false; break; }
                    if (std::fabs(w[0]) > 1.0e6f || std::fabs(w[1]) > 1.0e6f || std::fabs(w[2]) > 1.0e6f) { fit = false; break; }
                    std::memcpy(p.Raw + extras * 16, w, 16); ++extras;
                }
            }
            if (!fit) { std::memset(p.Raw, 0, sizeof p.Raw); extras = 0; }
            p.Cls = 16; p.Flag = flag; p.TypeId = 0x72; p.Pos[0] = dest[0]; p.Pos[1] = dest[1]; p.Pos[2] = dest[2]; p.Pos[3] = dest[3]; p.Pad[0] = extras; p.Pad[1] = fit ? 0 : 1; p.Pad[2] = (!fit && n <= 64) ? (uint8_t)n : 0;
            p.NameRva = NameOut(*(const uint64_t*)(o + 0x18));
            return true;
        }
        std::memcpy(p.Raw, o, 0x80);
        const uint8_t* rec = *(const uint8_t* const*)(o + 0x40); if (!rec) return false;
        std::memcpy(p.Pos, rec + 0x10, 16); p.Cls = (uint8_t)cls; p.Flag = flag; p.TypeId = *(const uint32_t*)(o + 0x14);
        p.NameRva = NameOut(*(const uint64_t*)(o + 0x18));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool FindRecordSeh(const float* pos, void** rec, uint16_t* idx, float* d) {
    __try {
        using FindFn = void*(*)(void*, void*, const float*); alignas(16) uint64_t out[2] = {}; alignas(16) float q[4] = { pos[0], pos[1], pos[2], 1.0f };
        ((FindFn)(ExeBase() + kFindRecRva))(ExeBase() + kRecMgrRva, out, q);
        const uint8_t* r = (const uint8_t*)out[0]; if (!r) return false;
        *rec = (void*)r; *idx = *(const uint16_t*)((const uint8_t*)out + 8);
        const float* rp = (const float*)(r + 0x10); const float dx = rp[0] - pos[0], dy = rp[1] - pos[1], dz = rp[2] - pos[2]; *d = std::sqrt(dx * dx + dy * dy + dz * dz);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool FindRepositionSeh(const float* pos, void** rec, uint16_t* idx, float* d) {
    __try {
        const uint8_t* fnp = ExeBase() + 0x1189520_rva;
        if (std::memcmp(fnp, "\x48\x8b\xc4\x4c\x89\x40\x18\x48", 8) != 0) return FindRecordSeh(pos, rec, idx, d);
        using FindFn = void*(*)(void*, void*, const float*); alignas(16) uint64_t out[2] = {}; alignas(16) float q[4] = { pos[0], pos[1], pos[2], pos[3] };
        ((FindFn)fnp)(ExeBase() + kRecMgrRva, out, q);
        const uint8_t* r = (const uint8_t*)out[0]; if (!r) return FindRecordSeh(pos, rec, idx, d);
        *rec = (void*)r; *idx = *(const uint16_t*)((const uint8_t*)out + 8);
        const float* rp = (const float*)(r + 0x10); const float dx = rp[0] - pos[0], dy = rp[1] - pos[1], dz = rp[2] - pos[2]; *d = std::sqrt(dx * dx + dy * dy + dz * dz);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void* BuildAlertOrder(const NpcAlertPayload& p, void* rec, uint16_t idx) {
    __try {
        uint8_t* base = ExeBase(); using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        uint8_t* m = (uint8_t*)fn(al, 0x80, &z, 0); if (!m) return nullptr;
        std::memcpy(m, p.Raw, 0x80);
        const uint32_t vts[7] = { 0, kApprVt, kCombVt, kFleeVt, kAgitVt, kMoveVt, kHelpVt }; if (p.Cls < 1 || p.Cls > 6) return nullptr;
        *(void**)m = base + vts[p.Cls]; *(uint32_t*)(m + 0x10) = 1; *(uint32_t*)(m + 0x14) = p.TypeId;
        *(void**)(m + 0x18) = NameIn(p.NameRva);
        std::memset(m + 0x20, 0, 8); std::memset(m + 0x29, 0, 7);
        const uint8_t* rp = (const uint8_t*)rec;
        if (p.Cls == 1) std::memset(m + 0x50, 0, 0x30);
        else if (p.Cls == 2) std::memset(m + 0x60, 0, 0x20);
        else if (p.Cls == 3) std::memset(m + 0x68, 0, 0x18);
        else if (p.Cls == 6) std::memset(m + 0x58, 0, 0x18);
        *(void**)(m + 0x40) = rec; *(uint16_t*)(m + 0x48) = idx; *(uint16_t*)(m + 0x4a) = 0xffff;
        if (p.Cls == 1) { std::memcpy(m + 0x30, rp + 0x10, 16); }
        else if (p.Cls == 2) { std::memset(m + 0x30, 0, 16); std::memcpy(m + 0x50, rp + 0x10, 16); }
        else if (p.Cls == 3) { std::memcpy(m + 0x30, rp + 0x10, 16); *(void**)(m + 0x50) = rec; *(uint16_t*)(m + 0x58) = idx; *(uint16_t*)(m + 0x5a) = 0xffff; }
        else if (p.Cls == 4) { std::memset(m + 0x30, 0, 16); std::memset(m + 0x50, 0, 16); }
        else if (p.Cls == 6) { std::memcpy(m + 0x30, rp + 0x10, 16); *(uint32_t*)(m + 0x50) = 0x14; }
        return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
bool WriteDistract(float x, float y, float z) {
    __try {
        uint8_t* base = ExeBase(); uint8_t* mgr = *(uint8_t**)(base + kActorMgrRva); if (!mgr) return false;
        float* d = (float*)(mgr + 0x70); d[0] = x; d[1] = y; d[2] = z; d[3] = 1.f;
        const int64_t clock = *(int64_t*)(base + kAiClockRva);
        mgr[0x80] = 1; *(int64_t*)(mgr + 0x98) = clock; g_DistStamp = clock; g_DistPos[0] = x; g_DistPos[1] = y; g_DistPos[2] = z;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void* BuildFaceOrder(const NpcAlertPayload& p) {
    __try {
        uint8_t* base = ExeBase();
        if (std::memcmp(base + kFaceCtorRva, "\x48\x8D\x05", 3) != 0) return nullptr;
        using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        using CtorFn = void*(*)(void*, void*, void**, float, uint8_t, uint8_t, uint8_t, void*);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        void* mem = fn(al, 0x70, &z, 0); if (!mem) return nullptr;
        void* ctx = nullptr; uint8_t* mgr = *(uint8_t**)(base + kActorMgrRva);
        if (mgr) {
            ctx = *(void**)(mgr + 0x40);
            if (ctx) { const int rc = *(const int*)((uint8_t*)ctx + 0x1f0); if (rc < 1 || rc > 1000000) ctx = nullptr; }
        }
        const float heading = *(const float*)(p.Raw + 0x54);
        void* made = ((CtorFn)(base + kFaceCtorRva))(mem, nullptr, &ctx, heading, p.Raw[0x50], p.Raw[0x52], p.Raw[0x53], nullptr);
        if (!made || *(void**)made != base + kFaceVt || *(uint32_t*)((uint8_t*)made + 0x14) != 0x5c) return nullptr;
        ((uint8_t*)made)[0x51] = p.Raw[0x51]; *(uint32_t*)((uint8_t*)made + 0x58) = *(const uint32_t*)(p.Raw + 0x58);
        return made;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
bool SameActName(const uint8_t* a, const uint8_t* b) {
    for (int i = 0; i < 96; ++i) { if (a[i] != b[i]) return false; if (!a[i]) return i > 0; }
    return false;
}
void* BuildActOrder(const NpcAlertPayload& p) {
    __try {
        uint8_t* base = ExeBase();
        if (std::memcmp(base + kActCtorRva, "\x48\x89\x5C\x24\x08\x57\x48\x83\xEC\x30", 10) != 0) return nullptr;
        uint32_t len = 0; for (; len < 96 && p.Raw[len]; ++len) { const unsigned char c = p.Raw[len]; if (c < 0x20 || c > 0x7e) return nullptr; }
        if (!len || p.Raw[len]) return nullptr;
        using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        using CtorFn = void*(*)(void*, void*, void**, float, void*, uint8_t);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        void* mem = fn(al, 0xA0, &z, 0); if (!mem) return nullptr;
        alignas(8) uint8_t zs[16] = {}; *(uint32_t*)zs = 0x40000000u | len; *(const void**)(zs + 8) = p.Raw;
        void* ctx = nullptr;
        void* made = ((CtorFn)(base + kActCtorRva))(mem, zs, &ctx, p.Pos[0], nullptr, p.Pad[0]);
        if (!made || *(void**)made != base + kActVt || *(uint32_t*)((uint8_t*)made + 0x14) != 0x3b) return nullptr;
        ((uint8_t*)made)[0x91] = p.Pad[1]; ((uint8_t*)made)[0x92] = p.Pad[2];
        return made;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void* BuildGenericOrder(const NpcAlertPayload& p) {
    __try {
        uint8_t* base = ExeBase();
        if (p.TypeId == 0 || p.TypeId > 0x400) return nullptr;
        if (std::memcmp(base + kGenCtorRva, "\x48\x8D\x05", 3) != 0) return nullptr;
        using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        using CtorFn = void*(*)(void*, uint32_t, void**);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        void* mem = fn(al, 0x50, &z, 0); if (!mem) return nullptr;
        std::memset(mem, 0, 0x50);
        void* ctx = nullptr;
        void* made = ((CtorFn)(base + kGenCtorRva))(mem, p.TypeId, &ctx);
        if (!made || *(void**)made != base + kGenVt || *(uint32_t*)((uint8_t*)made + 0x14) != p.TypeId) return nullptr;
        return made;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void* BuildSituationOrder(void* rec, uint16_t idx) {
    __try {
        if (!rec) return nullptr;
        uint8_t* base = ExeBase();
        if (*(void**)(base + kSitVt) != base + kSitSlot0Rva) return nullptr;
        const float* rp = (const float*)((const uint8_t*)rec + 0x10);
        if (!std::isfinite(rp[0]) || !std::isfinite(rp[1]) || !std::isfinite(rp[2]) || !std::isfinite(rp[3])) return nullptr;
        using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        uint8_t* m = (uint8_t*)fn(al, 0x50, &z, 0); if (!m) return nullptr;
        std::memset(m, 0, 0x50);
        *(void**)m = base + kSitVt; *(uint32_t*)(m + 0x10) = 1; *(uint32_t*)(m + 0x14) = 0x3d; *(void**)(m + 0x18) = base + kSitNameRva;
        m[0x28] = 1; std::memcpy(m + 0x30, rp, 16);
        *(void**)(m + 0x40) = rec; *(uint16_t*)(m + 0x48) = idx; *(uint16_t*)(m + 0x4a) = 0xffff;
        return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void* FindEntityObj(uint64_t key) {
    if (!key || !Globals::EntityManager) return nullptr;
    __try {
        auto& inf = Globals::EntityManager->m_Entities.m_info; if (!inf.m_pBuckets || !inf.m_pNodes) return nullptr;
        for (uint32_t i = 0; i < inf.m_nBuckets; ++i) {
            uint32_t idx = inf.m_pBuckets[i];
            while (idx != UINT32_MAX) {
                auto& n = inf.m_pNodes[idx]; ZEntityRef& ref = n.m_data.second;
                if (ref && EntityKey(ref) == key) return ref.GetEntity();
                idx = (uint32_t)n.m_iNext;
            }
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
    return nullptr;
}
void* BuildSentryOrder(const NpcAlertPayload& p) {
    __try {
        uint8_t* base = ExeBase();
        if (p.TypeId == 0 || p.TypeId > 0x400) return nullptr;
        if (*(void**)(base + kSenVt) != base + kSenSlot0Rva) return nullptr;
        uint64_t tk = 0; std::memcpy(&tk, p.Raw, 8);
        void* ent = nullptr; void* iface = nullptr;
        if (tk) {
            ent = FindEntityObj(tk); if (!ent) return nullptr;
            using IfaceFn = void*(*)(void*, const void*);
            iface = ((IfaceFn)(base + kFnIface))(ent, base + kSenIfaceRva);
        }
        using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        uint8_t* m = (uint8_t*)fn(al, 0x60, &z, 0); if (!m) return nullptr;
        std::memset(m, 0, 0x60);
        *(void**)m = base + kSenVt; *(uint32_t*)(m + 0x10) = 1; *(uint32_t*)(m + 0x14) = p.TypeId; *(void**)(m + 0x18) = base + kSenNameRva;
        *(uint32_t*)(m + 0x48) = 0xffffffffu;
        *(void**)(m + 0x50) = ent; *(void**)(m + 0x58) = iface;
        return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void* BuildRepositionOrder(void* rec, uint16_t idx, const float* pos, uint16_t flags) {
    __try {
        if (!rec || !pos) return nullptr;
        uint8_t* base = ExeBase();
        if (*(void**)(base + kRepVt) != base + kRepSlot0Rva) return nullptr;
        if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]) || !std::isfinite(pos[3])) return nullptr;
        using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        uint8_t* m = (uint8_t*)fn(al, 0x60, &z, 0); if (!m) return nullptr;
        std::memset(m, 0, 0x60);
        *(void**)m = base + kRepVt; *(uint32_t*)(m + 0x10) = 1; *(uint32_t*)(m + 0x14) = 0x46; *(void**)(m + 0x18) = base + kRepNameRva;
        m[0x28] = 1; std::memcpy(m + 0x30, pos, 16);
        *(void**)(m + 0x40) = rec; *(uint16_t*)(m + 0x48) = idx; *(uint16_t*)(m + 0x4a) = 0xffff; *(uint16_t*)(m + 0x50) = flags;
        return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void* BuildGuardPointOrder(const NpcAlertPayload& p) {
    __try {
        uint8_t* base = ExeBase();
        if (*(void**)(base + kGpVt) != base + kGpSlot0Rva) return nullptr;
        uint64_t tk = 0; std::memcpy(&tk, p.Raw, 8);
        void* ent = nullptr; void* iface = nullptr;
        if (tk) {
            ent = FindEntityObj(tk); if (!ent) return nullptr;
            using IfaceFn = void*(*)(void*, const void*);
            iface = ((IfaceFn)(base + kFnIface))(ent, base + kGpIfaceRva);
        }
        using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        uint8_t* m = (uint8_t*)fn(al, 0x70, &z, 0); if (!m) return nullptr;
        std::memset(m, 0, 0x70);
        *(void**)m = base + kGpVt; *(uint32_t*)(m + 0x10) = 1; *(uint32_t*)(m + 0x14) = 0x4e; *(void**)(m + 0x18) = base + kGpNameRva;
        *(uint32_t*)(m + 0x48) = 0xffffffffu;
        *(void**)(m + 0x50) = ent; *(void**)(m + 0x58) = iface; m[0x60] = p.Pad[0];
        return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void* BuildJumpOrder(const float* pos) {
    __try {
        if (!pos) return nullptr;
        uint8_t* base = ExeBase();
        if (*(void**)(base + kJumpVt) != base + kJumpSlot0Rva) return nullptr;
        if (!std::isfinite(pos[0]) || !std::isfinite(pos[1]) || !std::isfinite(pos[2]) || !std::isfinite(pos[3])) return nullptr;
        using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        uint8_t* m = (uint8_t*)fn(al, 0x70, &z, 0); if (!m) return nullptr;
        std::memset(m, 0, 0x70);
        *(void**)m = base + kJumpVt; *(uint32_t*)(m + 0x10) = 1; *(uint32_t*)(m + 0x14) = 0x60; *(void**)(m + 0x18) = base + kJumpNameRva;
        *(uint32_t*)(m + 0x48) = 0xffffffffu;
        std::memcpy(m + 0x60, pos, 16);
        return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void* BuildFormationOrder(const NpcAlertPayload& p) {
    __try {
        uint8_t* base = ExeBase();
        if (*(void**)(base + kFormVt) != base + kJumpSlot0Rva) return nullptr;
        if (!std::isfinite(p.Pos[0]) || !std::isfinite(p.Pos[1]) || !std::isfinite(p.Pos[2]) || !std::isfinite(p.Pos[3])) return nullptr;
        using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        uint8_t* m = (uint8_t*)fn(al, 0x70, &z, 0); if (!m) return nullptr;
        std::memset(m, 0, 0x70);
        *(void**)m = base + kFormVt; *(uint32_t*)(m + 0x10) = 1; *(uint32_t*)(m + 0x14) = 0x61; *(void**)(m + 0x18) = base + kFormNameRva;
        *(uint32_t*)(m + 0x48) = 0xffffffffu;
        std::memcpy(m + 0x50, p.Pos, 16); std::memcpy(m + 0x60, p.Raw, 8);
        return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void* BuildEscortOrder(const NpcAlertPayload& p, void* rec, uint16_t idx) {
    __try {
        if (!rec) return nullptr;
        uint8_t* base = ExeBase();
        if (*(void**)(base + kEscVt) != base + kEscSlot0Rva) return nullptr;
        if (!std::isfinite(p.Pos[0]) || !std::isfinite(p.Pos[1]) || !std::isfinite(p.Pos[2]) || !std::isfinite(p.Pos[3])) return nullptr;
        const uint8_t extras = p.Pad[0] > 8 ? 8 : p.Pad[0];
        using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        uint8_t* m = (uint8_t*)fn(al, 0x70, &z, 0); if (!m) return nullptr;
        std::memset(m, 0, 0x70);
        *(void**)m = base + kEscVt; *(uint32_t*)(m + 0x10) = 1; *(uint32_t*)(m + 0x14) = 0x72; *(void**)(m + 0x18) = base + kEscNameRva;
        m[0x28] = 1; std::memcpy(m + 0x30, p.Pos, 16);
        *(void**)(m + 0x40) = rec; *(uint16_t*)(m + 0x48) = idx; *(uint16_t*)(m + 0x4a) = 0xffff;
        if (std::memcmp(base + kEscPushRva, "\x40\x53\x57\x48\x83\xec\x48", 7) != 0) {
            using Dtor = void*(*)(void*, uint64_t); ((Dtor)(base + kEscSlot0Rva))(m, 1); return nullptr;
        }
        using PushFn = void*(*)(void*, const void*);
        alignas(16) float wp[4];
        std::memcpy(wp, p.Pos, 16); ((PushFn)(base + kEscPushRva))(m + 0x50, wp);
        for (uint8_t i = 0; i < extras; ++i) { std::memcpy(wp, p.Raw + i * 16, 16); ((PushFn)(base + kEscPushRva))(m + 0x50, wp); }
        return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
bool MemberAliveSeh(void* member, void* actor) {
    __try {
        if (*(void**)((uint8_t*)member + 0x88) != actor) return false; if (*(int*)((uint8_t*)member + 8) <= 0) return false;
        char rn[96] = {}; HeroTrace::RttiName(member, rn, sizeof rn); return std::strstr(rn, "Member") != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void* MakeMemberSeh(void* actor) {
    __try {
        uint8_t* base = ExeBase(); using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        using CtorFn = void*(*)(void*, void*, void*, int, void*);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        uint8_t* m = (uint8_t*)fn(al, kMemberSize, &z, 0); if (!m) return nullptr;
        std::memset(m, 0, kMemberSize);
        uint64_t sit[2] = {}; uint64_t pair[2] = { 0, (uint64_t)actor }; void* aref = actor;
        ((CtorFn)(base + kMemberCtorRva))(m, sit, pair, 0, &aref);
        if (!MemberAliveSeh(m, actor)) return nullptr;
        return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void* PlaceMember(void* actor) {
    __try {
        const uint8_t* s = *(uint8_t* const*)((const uint8_t*)actor + 0x1300); if (!s) return nullptr;
        const uint8_t* l = *(uint8_t* const*)(s + 0x20); if (!l) return nullptr;
        const uint32_t n = *(const uint32_t*)(l + 0x1038); if (n > 512) return nullptr;
        for (uint32_t i = 0; i < n; ++i) { uint8_t* m = *(uint8_t* const*)(l + 0x38 + (size_t)i * 8); if (m && *(void* const*)(m + 0x88) == actor) return m; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return nullptr;
}
bool NeedsPlace(int cls) { return cls == 1 || cls == 5 || cls == 6 || cls == 8 || cls == 14 || cls == 15; }
void* EnsureMember(void* actor, uint64_t ms) {
    void* member = PlaceMember(actor); if (member) return member;
    { std::lock_guard<std::mutex> l(g_OrdMu); auto m = g_OrdMembers.find(actor); if (m != g_OrdMembers.end() && ms - m->second.seenMs <= 45000) member = m->second.member; }
    if (member && MemberAliveSeh(member, actor)) return member;
    member = MakeMemberSeh(actor);
    if (member) { std::lock_guard<std::mutex> l(g_OrdMu); g_OrdMembers[actor] = { member, ms }; g_OwnMembers[actor] = member; ++g_AlMembers; static uint32_t n = 0; if (n++ < 12) FileLog("[GL-ALERT] built a standalone situation member for actor %p so a replayed order has somewhere to go", actor); }
    return member;
}
void* BuildWalkOrder(const float pos[3], void* rec, uint16_t idx) {
    __try {
        uint8_t* base = ExeBase(); using HolderFn = void*(*)(); using AllocFn = void*(*)(void*, size_t, uint16_t*, uint64_t);
        void* holder = ((HolderFn)(base + kAllocHolderRva))(); if (!holder) return nullptr;
        void* al = *(void**)((uint8_t*)holder + 0x10); if (!al) return nullptr;
        AllocFn fn = (AllocFn)(*(void***)al)[7]; uint16_t z = 0;
        uint8_t* m = (uint8_t*)fn(al, 0x80, &z, 0); if (!m) return nullptr;
        std::memset(m, 0, 0x80);
        *(void**)m = base + kMoveVt; *(uint32_t*)(m + 0x10) = 1; *(uint32_t*)(m + 0x14) = kMoveToTypeId; *(void**)(m + 0x18) = base + kMoveToNameRva;
        *(uint8_t*)(m + 0x28) = 1; float* p = (float*)(m + 0x30); p[0] = pos[0]; p[1] = pos[1]; p[2] = pos[2]; p[3] = 1.f;
        *(void**)(m + 0x40) = rec; *(uint16_t*)(m + 0x48) = idx; *(uint16_t*)(m + 0x4a) = 0xffff;
        *(uint32_t*)(m + 0x64) = 0x40800000; *(uint32_t*)(m + 0x68) = 3; *(uint32_t*)(m + 0x6c) = 3;
        return m;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
uint32_t g_AlTwo = 0, g_NoPlace = 0;
std::atomic<int> g_TwinMax{ Twin::kMaxSent }; int g_TwinOk = -1;
std::atomic<bool> g_PeerDown{ false };
bool IsHost() { return g_OrdAuth.load(); }
bool RunsHere(uint64_t, const St& st, uint64_t) { return g_OrdAuth ? st.seat.side == 0 : st.mine; }
bool ShownSoon(uint64_t key, const St& st) { PoseView v; return g_Twin.count(key) || (!RunsHere(key, st, 0) && NpcPoseSee(key, v) && v.ready); }
void OrderStep(uint64_t ms, const NpcSendFn& send) {
    std::vector<NpcOrderPayload> tx, rx; std::vector<void*> txa;
    { static uint64_t nextStat = 0; static uint32_t lastSeen = 0, lastYield = 0; if (ms >= nextStat && (g_OrdSeen != lastSeen || g_OrdYield != lastYield)) { nextStat = ms + 20000; lastSeen = g_OrdSeen; lastYield = g_OrdYield; std::lock_guard<std::mutex> l(g_OrdMu);
        FileLog("[GL-ORD] stats auth=%d: orders seen %u (MoveTo %u) | sent %u nokey %u | rx applied %u failed %u skipped %u | yielded %u | classes:", (int)g_OrdAuth.load(), g_OrdSeen, g_OrdMoveSeen, g_OrdSent, g_OrdNoKey, g_OrdApplied, g_OrdFailed, g_OrdSkipped, g_OrdYield);
        for (int c = 0; c < g_OrdClsN; ++c) FileLog("[GL-ORD]   %s x%u", g_OrdCls[c].name[0] ? g_OrdCls[c].name : "?", g_OrdCls[c].n); } }
    { std::lock_guard<std::mutex> l(g_OrdMu); tx.swap(g_OrdTx); txa.swap(g_OrdTxActor); rx.swap(g_OrdRx); }
    if (!tx.empty()) {
        static std::unordered_map<uint64_t, std::pair<NpcOrderPayload, uint64_t>> last;
        for (size_t i = 0; i < tx.size(); ++i) {
            uint64_t key = 0; for (const auto& kv : g_St) if (kv.second.a == txa[i]) { key = kv.first; break; }
            if (!key) { ++g_OrdNoKey; if (g_OrdNoKey <= 8) FileLog("[GL-ORD] MoveTo order for actor %p: no NPC with that ZActor pointer in the scan (%zu known)", txa[i], g_St.size()); continue; }
            NpcOrderPayload& p = tx[i]; p.Key = key;
            auto it = last.find(key);
            if (it != last.end() && std::memcmp(it->second.first.Params, p.Params, sizeof p.Params) == 0 && ms - it->second.second < 3000) continue;
            last[key] = { p, ms };
            p.Seq = ++g_OrdSeq; send(PacketType::NpcOrder, &p, sizeof p, true); ++g_OrdSent;
            if (g_OrdSent <= 30) { const float* f = (const float*)p.Params; char nm[64] = "?"; auto s = g_St.find(key); if (s != g_St.end() && s->second.a) Name(s->second.a, nm, sizeof nm);
                FileLog("[GL-ORD] tx MoveTo '%s' key=%016llx target (%.2f %.2f %.2f %.2f) f=(%.2f %.2f %.2f) flag=%u (sent %u)", nm, (unsigned long long)key, f[0], f[1], f[2], f[3], f[4], f[5], f[6], p.Flag, g_OrdSent); }
        }
    }
    const bool poses = g_TwinMax.load() > 0 && TwinReady(); if (poses) rx.clear();
    for (const NpcOrderPayload& p : rx) {
        auto it = g_St.find(p.Key); char nm[64] = "?";
        if (it == g_St.end() || !it->second.a || ms - it->second.seenMs > 1500 || it->second.state != kUp) { ++g_OrdSkipped; if (g_OrdSkipped <= 12) FileLog("[GL-ORD] rx MoveTo for %016llx skipped: actor unknown / down here", (unsigned long long)p.Key); continue; }
        void* actor = it->second.a; Name(it->second.a, nm, sizeof nm);
        void* member = nullptr; { std::lock_guard<std::mutex> l(g_OrdMu); auto m = g_OrdMembers.find(actor); if (m != g_OrdMembers.end() && ms - m->second.seenMs <= 5000) member = m->second.member; }
        { char mr[96] = {}; if (member) HeroTrace::RttiName(member, mr, sizeof mr); if (member && !mr[0]) member = nullptr; else if (member && g_OrdApplied < 3) FileLog("[GL-ORD] member class %s", mr); }
        member = PlaceMember(actor);
        if (!member || !MemberOwnsActor(member, actor)) { ++g_OrdSkipped; if (g_OrdSkipped <= 12) FileLog("[GL-ORD] rx MoveTo for '%s': no fresh SetOrder member here yet (skipped %u)", nm, g_OrdSkipped); continue; }
        void* order = BuildMoveTo(actor, p.Params);
        if (!order) { ++g_OrdFailed; FileLog("[GL-ORD] rx MoveTo for '%s': order construction failed (ctor check) (failed %u)", nm, g_OrdFailed); continue; }
        const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
        if (ok) ++g_OrdApplied; else ++g_OrdFailed;
        if (g_OrdApplied + g_OrdFailed <= 30 || (g_OrdApplied & 63) == 0) { const float* f = (const float*)p.Params;
            FileLog("[GL-ORD] rx MoveTo '%s' target (%.2f %.2f %.2f) -> SetOrder %s (applied %u, failed %u, skipped %u)", nm, f[0], f[1], f[2], ok ? "ok" : "FAULT", g_OrdApplied, g_OrdFailed, g_OrdSkipped); }
    }
    std::vector<AlertTx> atx; std::vector<AlertRx> arx;
    { std::lock_guard<std::mutex> l(g_OrdMu); atx.swap(g_AlTx); arx.swap(g_AlRx); }
    { static uint64_t nextStat = 0; static uint32_t lastKey = 0; const uint32_t k = g_AlSeen + g_AlSent + g_AlApplied + g_AlFailed + g_AlSkLocal + g_AlSkMember + g_AlSkRec + g_AlSkDown;
      if (ms >= nextStat && k != lastKey) { nextStat = ms + 20000; lastKey = k;
        FileLog("[GL-ALERT] stats: members built %u | local reaction orders %u | sent %u | rx %u: applied %u failed %u | skipped: local order wins %u, no member %u, no record %u, actor down/unknown %u", g_AlMembers, g_AlSeen, g_AlSent, g_AlRx0, g_AlApplied, g_AlFailed, g_AlSkLocal, g_AlSkMember, g_AlSkRec, g_AlSkDown); } }
    {
        static std::unordered_map<uint64_t, std::pair<NpcAlertPayload, uint64_t>> lastA; static const char* cn[17] = { "?", "Approach", "Combat", "Flee", "Agitated", "MoveTo", "GetHelp", "Face", "Act", "Generic", "Situation", "Sentry", "Reposition", "GuardPoint", "Jump", "Formation", "Escort" };
        for (AlertTx& a : atx) {
            uint64_t key = 0; for (const auto& kv : g_St) if (kv.second.a == a.actor) { key = kv.first; break; }
            if (!key) { ++g_AlSkDown; continue; }
            NpcAlertPayload& p = a.p; p.Key = key;
            auto& actorState=g_St.at(key);
            if (g_Twin.count(key) || (PeerOwnsNpc(key) && Guard::Fresh(actorState.peer.hunt, ms))) continue;
            if (Guard::Reaction(p.Cls) && RunsHere(key, actorState, ms)) Twin::Note(actorState.me, Twin::kAlert, ms);
            if (!RunsHere(key, actorState, ms)) { if (++g_AlTwo <= 12) FileLog("[GL-ALERT] %s of key=%016llx not sent: the other copy decides for this NPC", cn[p.Cls < 17 ? p.Cls : 0], (unsigned long long)key); continue; }
            if (p.Cls==2) { Twin::Note(actorState.me, Twin::kAlert, ms); actorState.combatUntil=ms+6500; }
            if (poses && !Guard::Reaction(p.Cls) && p.Cls != 2 && !(p.Cls == 7 && p.Pad[0])) continue;
            if (NpcPolicy::combatPriority(p.Cls) && ms<actorState.combatUntil) continue;
            if ((p.Cls==5 || p.Cls==9) && PeerOwnsNpc(key)) continue;
            if (p.Cls==9) {
                static std::unordered_map<uint64_t,uint64_t> pulses;
                const uint64_t pulse=key^(uint64_t(p.TypeId)*0x9e3779b97f4a7c15ull);
                if (pulses.size()>8192) pulses.clear();
                if (ms-pulses[pulse]<1200) continue;
                pulses[pulse]=ms;
            }
            auto it = lastA.find(key);
            const uint64_t hold = (p.Cls == 7 || p.Cls == 8 || p.Cls == 9 || p.Cls == 11 || p.Cls == 13 || p.Cls == 15) ? 800 : 2500;
            if (it != lastA.end() && it->second.first.Cls == p.Cls && ms - it->second.second < hold) {
                if (p.Cls == 8) { if (SameActName(it->second.first.Raw, p.Raw)) continue; }
                else if (p.Cls == 9) { if (it->second.first.TypeId == p.TypeId) continue; }
                else if (p.Cls == 11) { if (it->second.first.TypeId == p.TypeId && std::memcmp(it->second.first.Raw, p.Raw, 8) == 0) continue; }
                else if (p.Cls == 13) { if (std::memcmp(it->second.first.Raw, p.Raw, 8) == 0 && it->second.first.Pad[0] == p.Pad[0]) continue; }
                else if (p.Cls == 15) { const float* o = it->second.first.Pos; const float dx = o[0] - p.Pos[0], dy = o[1] - p.Pos[1], dz = o[2] - p.Pos[2]; if (std::memcmp(it->second.first.Raw, p.Raw, 8) == 0 && dx * dx + dy * dy + dz * dz < 0.01f) continue; }
                else { const float* o = it->second.first.Pos; const float dx = o[0] - p.Pos[0], dy = o[1] - p.Pos[1], dz = o[2] - p.Pos[2]; if (dx * dx + dy * dy + dz * dz < 4.0f) continue; }
            }
            lastA[key] = { p, ms }; p.Seq = ++g_AlSeq; send(PacketType::NpcAlert, &p, sizeof p, true); ++g_AlSent;
            if (g_AlSent <= 40 || (g_AlSent & 31) == 0) { char nm[64] = "?"; auto s = g_St.find(key); if (s != g_St.end() && s->second.a) Name(s->second.a, nm, sizeof nm);
                if (p.Cls == 7) FileLog("[GL-ALERT] tx Face '%s' key=%016llx heading %.2f%s (%.2f %.2f %.2f) (sent %u)", nm, (unsigned long long)key, p.Pos[0], p.Pad[0] ? " distraction" : "", p.Pos[1], p.Pos[2], p.Pos[3], g_AlSent);
                else if (p.Cls == 8) FileLog("[GL-ALERT] tx Act '%s' key=%016llx act \"%s\" radius %.2f (sent %u)", nm, (unsigned long long)key, (const char*)p.Raw, p.Pos[0], g_AlSent);
                else if (p.Cls == 9) FileLog("[GL-ALERT] tx Generic '%s' key=%016llx type 0x%x (sent %u)", nm, (unsigned long long)key, p.TypeId, g_AlSent);
                else if (p.Cls == 10) FileLog("[GL-ALERT] tx Situation '%s' key=%016llx pos (%.2f %.2f %.2f) (sent %u)", nm, (unsigned long long)key, p.Pos[0], p.Pos[1], p.Pos[2], g_AlSent);
                else if (p.Cls == 11) { uint64_t tk = 0; std::memcpy(&tk, p.Raw, 8); FileLog("[GL-ALERT] tx Sentry '%s' key=%016llx type 0x%x target %016llx (sent %u)", nm, (unsigned long long)key, p.TypeId, (unsigned long long)tk, g_AlSent); }
                else if (p.Cls == 12) FileLog("[GL-ALERT] tx Reposition '%s' key=%016llx pos (%.2f %.2f %.2f) (sent %u)", nm, (unsigned long long)key, p.Pos[0], p.Pos[1], p.Pos[2], g_AlSent);
                else if (p.Cls == 13) { uint64_t tk = 0; std::memcpy(&tk, p.Raw, 8); FileLog("[GL-ALERT] tx GuardPoint '%s' key=%016llx target %016llx flag %u (sent %u)", nm, (unsigned long long)key, (unsigned long long)tk, p.Pad[0], g_AlSent); }
                else if (p.Cls == 14) FileLog("[GL-ALERT] tx Jump '%s' key=%016llx pos (%.2f %.2f %.2f) (sent %u)", nm, (unsigned long long)key, p.Pos[0], p.Pos[1], p.Pos[2], g_AlSent);
                else if (p.Cls == 15) FileLog("[GL-ALERT] tx Formation '%s' key=%016llx offset (%.2f %.2f %.2f) (sent %u)", nm, (unsigned long long)key, p.Pos[0], p.Pos[1], p.Pos[2], g_AlSent);
                else if (p.Cls == 16) {
                    if (p.Pad[1] && p.Pad[2]) FileLog("[GL-ALERT] tx Escort '%s' key=%016llx exit (%.2f %.2f %.2f) list has %u exits, chosen exit only (sent %u)", nm, (unsigned long long)key, p.Pos[0], p.Pos[1], p.Pos[2], p.Pad[2], g_AlSent);
                    else if (p.Pad[1]) FileLog("[GL-ALERT] tx Escort '%s' key=%016llx exit (%.2f %.2f %.2f) list did not fit, chosen exit only (sent %u)", nm, (unsigned long long)key, p.Pos[0], p.Pos[1], p.Pos[2], g_AlSent);
                    else FileLog("[GL-ALERT] tx Escort '%s' key=%016llx exit (%.2f %.2f %.2f) +%u (sent %u)", nm, (unsigned long long)key, p.Pos[0], p.Pos[1], p.Pos[2], p.Pad[0], g_AlSent);
                }
                else FileLog("[GL-ALERT] tx %s '%s' key=%016llx pos (%.2f %.2f %.2f) (sent %u)", cn[p.Cls < 17 ? p.Cls : 0], nm, (unsigned long long)key, p.Pos[0], p.Pos[1], p.Pos[2], g_AlSent); }
        }
        std::vector<AlertRx> keep;
        for (AlertRx& r : arx) {
            const NpcAlertPayload& p = r.p; auto it = g_St.find(p.Key); char nm[64] = "?";
            if (g_SeqAct.count(p.Key) || g_SeqHeld.count(p.Key) || g_CCHeld.count(p.Key)) continue;
            if (it != g_St.end() && ShownSoon(p.Key, it->second)) continue;
            if (p.Cls == 5 && (!PeerOwnsNpc(p.Key) || (it != g_St.end() && (ms < it->second.bumpUntil || AiWakeLeaving(it->second.a))))) continue;
            if ((it == g_St.end() || !it->second.a) && ms < r.deadline) { keep.push_back(r); continue; }
            if (p.Cls == 7 && p.Pad[0]) { const bool held = WriteDistract(p.Pos[1], p.Pos[2], p.Pos[3]); static uint32_t s_D = 0; if (s_D++ < 16) FileLog("[GL-ALERT] distraction point (%.2f %.2f %.2f) %s", p.Pos[1], p.Pos[2], p.Pos[3], held ? "written on this copy" : "NOT written (no actor manager)"); }
            if (it == g_St.end() || !it->second.a || ms - it->second.seenMs > 1500 || it->second.state != kUp) { ++g_AlSkDown; continue; }
St& active=it->second;
            if (p.Cls==2) { active.peer.alert=ms; active.combatUntil=ms+6500; active.remoteMoveUntil=0; }
            if (Guard::DropOrder(p.Cls, Guard::Fresh(active.peer.hunt, ms))) continue;
            if (Guard::Reaction(p.Cls)) active.peer.alert = ms;
            if (RunsHere(p.Key, active, ms)) { if (++g_AlTwo <= 12) FileLog("[GL-ALERT] %s of key=%016llx not taken: this copy decides for this NPC", cn[p.Cls < 17 ? p.Cls : 0], (unsigned long long)p.Key); continue; }
            if (poses) continue;
            if (Guard::Reaction(p.Cls)) active.followUntil = ms + Guard::kAlertMs;
            if (NpcPolicy::combatPriority(p.Cls) && ms<active.combatUntil) continue;
            void* actor = it->second.a; Name(it->second.a, nm, sizeof nm);
            uint64_t localMs = 0; int localCls = 0; void* member = nullptr;
            { std::lock_guard<std::mutex> l(g_OrdMu); auto lo = g_AlLocal.find(actor); if (lo != g_AlLocal.end()) { localMs = lo->second.ms; localCls = lo->second.cls; } }
            const bool localReact = !Guard::Reaction(p.Cls) && ((localCls >= 1 && localCls <= 4) || localCls == 6);
            const bool incomingReact = (p.Cls >= 1 && p.Cls <= 4) || p.Cls == 6;
            if (localMs && ms - localMs < 2000 && (localReact || (!incomingReact && localCls != 5)) && !(p.Cls==2 && localCls!=2)) { ++g_AlSkLocal; continue; }
            if (NeedsPlace(p.Cls) && !PlaceMember(actor)) { ++g_NoPlace; continue; }
            member = EnsureMember(actor, ms);
            if (!member || !MemberAliveSeh(member, actor)) { if (ms < r.deadline) keep.push_back(r); else { ++g_AlSkMember; if (g_AlSkMember <= 10) FileLog("[GL-ALERT] rx %s '%s': could not build a situation member for that NPC (8 s) - dropped", cn[p.Cls < 17 ? p.Cls : 0], nm); } continue; }
            if (p.Cls == 7) {
                void* order = BuildFaceOrder(p);
                if (!order) { ++g_AlFailed; FileLog("[GL-ALERT] rx Face '%s': order construction failed", nm); continue; }
                const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
                { std::lock_guard<std::mutex> l(g_OrdMu); if (ok) g_AlEcho[actor] = { ms + 1500, p.Cls }; }
                if (ok) ++g_AlApplied; else ++g_AlFailed;
                if (g_AlApplied + g_AlFailed <= 40 || (g_AlApplied & 31) == 0) FileLog("[GL-ALERT] rx Face '%s' heading %.2f%s -> SetOrder %s (applied %u, failed %u)", nm, *(const float*)(p.Raw + 0x54), p.Pad[0] ? " distraction" : "", ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                continue;
            }
            if (p.Cls == 8) {
                void* order = BuildActOrder(p);
                if (!order) { ++g_AlFailed; FileLog("[GL-ALERT] rx Act '%s' \"%s\": order construction failed", nm, (const char*)p.Raw); continue; }
                const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
                { std::lock_guard<std::mutex> l(g_OrdMu); if (ok) g_AlEcho[actor] = { ms + 1500, p.Cls }; }
                if (ok) ++g_AlApplied; else ++g_AlFailed;
                if (g_AlApplied + g_AlFailed <= 40 || (g_AlApplied & 31) == 0) FileLog("[GL-ALERT] rx Act '%s' \"%s\" radius %.2f -> SetOrder %s (applied %u, failed %u)", nm, (const char*)p.Raw, p.Pos[0], ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                continue;
            }
            if (p.Cls == 9) {
                void* order = BuildGenericOrder(p);
                if (!order) { ++g_AlFailed; FileLog("[GL-ALERT] rx Generic '%s' type 0x%x: order construction failed", nm, p.TypeId); continue; }
                const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
                { std::lock_guard<std::mutex> l(g_OrdMu); if (ok) g_AlEcho[actor] = { ms + 800, p.Cls }; }
                if (ok) ++g_AlApplied; else ++g_AlFailed;
                if (g_AlApplied + g_AlFailed <= 40 || (g_AlApplied & 31) == 0) FileLog("[GL-ALERT] rx Generic '%s' type 0x%x -> SetOrder %s (applied %u, failed %u)", nm, p.TypeId, ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                continue;
            }
            if (p.Cls == 10) {
                void* rec = nullptr; uint16_t idx = 0; float dist = 0;
                if (!FindRecordSeh(p.Pos, &rec, &idx, &dist) || dist > 12.0f) { ++g_AlSkRec; if (g_AlSkRec <= 10) FileLog("[GL-ALERT] rx Situation '%s': no AI record near (%.2f %.2f %.2f) (dist %.1f)", nm, p.Pos[0], p.Pos[1], p.Pos[2], dist); continue; }
                void* order = BuildSituationOrder(rec, idx);
                if (!order) { ++g_AlFailed; FileLog("[GL-ALERT] rx Situation '%s': order construction failed", nm); continue; }
                const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
                { std::lock_guard<std::mutex> l(g_OrdMu); if (ok) g_AlEcho[actor] = { ms + 1500, p.Cls }; }
                if (ok) ++g_AlApplied; else ++g_AlFailed;
                if (g_AlApplied + g_AlFailed <= 40 || (g_AlApplied & 31) == 0) FileLog("[GL-ALERT] rx Situation '%s' -> record idx 0x%X (%.1f m from %.2f %.2f %.2f) -> SetOrder %s (applied %u, failed %u)", nm, idx, dist, p.Pos[0], p.Pos[1], p.Pos[2], ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                continue;
            }
            if (p.Cls == 11) {
                uint64_t tk = 0; std::memcpy(&tk, p.Raw, 8);
                if (tk && !FindEntityObj(tk)) { if (ms < r.deadline) keep.push_back(r); else { ++g_AlSkRec; if (g_AlSkRec <= 10) FileLog("[GL-ALERT] rx Sentry '%s': target %016llx is not an entity on this copy", nm, (unsigned long long)tk); } continue; }
                void* order = BuildSentryOrder(p);
                if (!order) { ++g_AlFailed; FileLog("[GL-ALERT] rx Sentry '%s' type 0x%x: order construction failed", nm, p.TypeId); continue; }
                const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
                { std::lock_guard<std::mutex> l(g_OrdMu); if (ok) g_AlEcho[actor] = { ms + 1500, p.Cls }; }
                if (ok) ++g_AlApplied; else ++g_AlFailed;
                if (g_AlApplied + g_AlFailed <= 40 || (g_AlApplied & 31) == 0) FileLog("[GL-ALERT] rx Sentry '%s' type 0x%x target %016llx -> SetOrder %s (applied %u, failed %u)", nm, p.TypeId, (unsigned long long)tk, ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                continue;
            }
            if (p.Cls == 12) {
                void* rec = nullptr; uint16_t idx = 0; float dist = 0;
                if (!FindRepositionSeh(p.Pos, &rec, &idx, &dist) || dist > 12.0f) { ++g_AlSkRec; if (g_AlSkRec <= 10) FileLog("[GL-ALERT] rx Reposition '%s': no AI record near (%.2f %.2f %.2f) (dist %.1f)", nm, p.Pos[0], p.Pos[1], p.Pos[2], dist); continue; }
                void* order = BuildRepositionOrder(rec, idx, p.Pos, (uint16_t)(p.Pad[0] | (p.Pad[1] << 8)));
                if (!order) { ++g_AlFailed; FileLog("[GL-ALERT] rx Reposition '%s': order construction failed", nm); continue; }
                const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
                { std::lock_guard<std::mutex> l(g_OrdMu); if (ok) g_AlEcho[actor] = { ms + 1500, p.Cls }; }
                if (ok) ++g_AlApplied; else ++g_AlFailed;
                if (g_AlApplied + g_AlFailed <= 40 || (g_AlApplied & 31) == 0) FileLog("[GL-ALERT] rx Reposition '%s' -> record idx 0x%X (%.1f m from %.2f %.2f %.2f) -> SetOrder %s (applied %u, failed %u)", nm, idx, dist, p.Pos[0], p.Pos[1], p.Pos[2], ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                continue;
            }
            if (p.Cls == 13) {
                uint64_t tk = 0; std::memcpy(&tk, p.Raw, 8);
                if (tk && !FindEntityObj(tk)) { if (ms < r.deadline) keep.push_back(r); else { ++g_AlSkRec; if (g_AlSkRec <= 10) FileLog("[GL-ALERT] rx GuardPoint '%s': target %016llx is not an entity on this copy", nm, (unsigned long long)tk); } continue; }
                void* order = BuildGuardPointOrder(p);
                if (!order) { ++g_AlFailed; FileLog("[GL-ALERT] rx GuardPoint '%s': order construction failed", nm); continue; }
                const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
                { std::lock_guard<std::mutex> l(g_OrdMu); if (ok) g_AlEcho[actor] = { ms + 1500, p.Cls }; }
                if (ok) ++g_AlApplied; else ++g_AlFailed;
                if (g_AlApplied + g_AlFailed <= 40 || (g_AlApplied & 31) == 0) FileLog("[GL-ALERT] rx GuardPoint '%s' target %016llx flag %u -> SetOrder %s (applied %u, failed %u)", nm, (unsigned long long)tk, p.Pad[0], ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                continue;
            }
            if (p.Cls == 14) {
                void* order = BuildJumpOrder(p.Pos);
                if (!order) { ++g_AlFailed; FileLog("[GL-ALERT] rx Jump '%s': order construction failed", nm); continue; }
                const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
                { std::lock_guard<std::mutex> l(g_OrdMu); if (ok) g_AlEcho[actor] = { ms + 1500, p.Cls }; }
                if (ok) ++g_AlApplied; else ++g_AlFailed;
                if (g_AlApplied + g_AlFailed <= 40 || (g_AlApplied & 31) == 0) FileLog("[GL-ALERT] rx Jump '%s' -> (%.2f %.2f %.2f) SetOrder %s (applied %u, failed %u)", nm, p.Pos[0], p.Pos[1], p.Pos[2], ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                continue;
            }
            if (p.Cls == 15) {
                void* order = BuildFormationOrder(p);
                if (!order) { ++g_AlFailed; FileLog("[GL-ALERT] rx Formation '%s': order construction failed", nm); continue; }
                const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
                { std::lock_guard<std::mutex> l(g_OrdMu); if (ok) g_AlEcho[actor] = { ms + 1500, p.Cls }; }
                if (ok) ++g_AlApplied; else ++g_AlFailed;
                if (g_AlApplied + g_AlFailed <= 40 || (g_AlApplied & 31) == 0) FileLog("[GL-ALERT] rx Formation '%s' offset (%.2f %.2f %.2f) -> SetOrder %s (applied %u, failed %u)", nm, p.Pos[0], p.Pos[1], p.Pos[2], ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                continue;
            }
            if (p.Cls == 16) {
                void* rec = nullptr; uint16_t idx = 0; float dist = 0;
                if (!FindRecordSeh(p.Pos, &rec, &idx, &dist) || dist > 12.0f) { ++g_AlSkRec; if (g_AlSkRec <= 10) FileLog("[GL-ALERT] rx Escort '%s': no AI record near (%.2f %.2f %.2f) (dist %.1f)", nm, p.Pos[0], p.Pos[1], p.Pos[2], dist); continue; }
                void* order = BuildEscortOrder(p, rec, idx);
                if (!order) { ++g_AlFailed; FileLog("[GL-ALERT] rx Escort '%s': order construction failed", nm); continue; }
                const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
                { std::lock_guard<std::mutex> l(g_OrdMu); if (ok) g_AlEcho[actor] = { ms + 1500, p.Cls }; }
                if (ok) ++g_AlApplied; else ++g_AlFailed;
                if (g_AlApplied + g_AlFailed <= 40 || (g_AlApplied & 31) == 0) {
                    if (p.Pad[1] && p.Pad[2]) FileLog("[GL-ALERT] rx Escort '%s' -> record idx 0x%X (%.1f m from %.2f %.2f %.2f) list has %u exits, chosen exit only -> SetOrder %s (applied %u, failed %u)", nm, idx, dist, p.Pos[0], p.Pos[1], p.Pos[2], p.Pad[2], ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                    else if (p.Pad[1]) FileLog("[GL-ALERT] rx Escort '%s' -> record idx 0x%X (%.1f m from %.2f %.2f %.2f) list did not fit, chosen exit only -> SetOrder %s (applied %u, failed %u)", nm, idx, dist, p.Pos[0], p.Pos[1], p.Pos[2], ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                    else FileLog("[GL-ALERT] rx Escort '%s' -> record idx 0x%X (%.1f m from %.2f %.2f %.2f) +%u -> SetOrder %s (applied %u, failed %u)", nm, idx, dist, p.Pos[0], p.Pos[1], p.Pos[2], p.Pad[0], ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed);
                }
                continue;
            }
            void* rec = nullptr; uint16_t idx = 0; float dist = 0;
            if (!FindRecordSeh(p.Pos, &rec, &idx, &dist) || dist > 12.0f) { ++g_AlSkRec; if (g_AlSkRec <= 10) FileLog("[GL-ALERT] rx %s '%s': no AI record near (%.2f %.2f %.2f) (dist %.1f)", cn[p.Cls < 8 ? p.Cls : 0], nm, p.Pos[0], p.Pos[1], p.Pos[2], dist); continue; }
            void* order = BuildAlertOrder(p, rec, idx);
            if (!order) { ++g_AlFailed; FileLog("[GL-ALERT] rx %s '%s': order construction failed", cn[p.Cls < 7 ? p.Cls : 0], nm); continue; }
            const bool ok = NpcCallSetOrder(member, order, p.Flag); ReleaseOrder(order);
            { std::lock_guard<std::mutex> l(g_OrdMu); if (ok) g_AlEcho[actor] = { ms + 1500, p.Cls }; }
            if (ok) ++g_AlApplied; else ++g_AlFailed;
            if (g_AlApplied + g_AlFailed <= 40 || (g_AlApplied & 31) == 0) { char mr[96] = {}; HeroTrace::RttiName(member, mr, sizeof mr);
                FileLog("[GL-ALERT] rx %s '%s' -> record idx 0x%X (%.1f m from %.2f %.2f %.2f) on member %s: SetOrder %s (applied %u, failed %u)", cn[p.Cls], nm, idx, dist, p.Pos[0], p.Pos[1], p.Pos[2], mr, ok ? "ok" : "FAULT", g_AlApplied, g_AlFailed); }
        }
        if (!keep.empty()) { std::lock_guard<std::mutex> l(g_OrdMu); for (AlertRx& r : keep) if (g_AlRx.size() < 128) g_AlRx.push_back(r); }
    }
}
}
namespace {
int PerceptReadSeh(uint32_t rva, const void** out, int cap) {
    __try {
        const uint8_t* r = ExeBase() + rva; const uint64_t fl = *(const uint64_t*)(r + 0x28); const uint64_t* arr; int n;
        if ((fl >> 62) & 1) { n = (int)(fl & 0xff); arr = (const uint64_t*)(r + 0x18); }
        else { arr = *(const uint64_t* const*)(r + 0x18); n = arr ? (int)((*(const uint64_t*)(r + 0x20) - (uint64_t)arr) >> 3) : 0; }
        if (n > cap) n = cap; for (int i = 0; i < n; ++i) out[i] = (const void*)arr[i];
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
bool PerceptEnabledSeh(const void* e) { __try { return *((const uint8_t*)e + 0xfc) != 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void PerceptProbe(uint64_t ms) {
    static uint64_t next = 0; static int dumps = 0; if (dumps >= 6 || ms < next) return; next = ms + 25000;
    ++dumps; static const uint32_t rvas[2] = { 0x236de40_rva, 0x236dee0_rva };
    for (int rg = 0; rg < 2; ++rg) {
    const void* ents[256]; const int n = PerceptReadSeh(rvas[rg], ents, 256);
    FileLog("[GL-PERC] registry exe+0x%X #%d: %d entries%s", rvas[rg], dumps, n, n < 0 ? " (read faulted)" : "");
    for (int i = 0; i < n && i < 40; ++i) {
        char rn[96] = {}, own[300] = {}; HeroTrace::RttiName(ents[i], rn, sizeof rn); HeroTrace::OwnerDesc((const uint8_t*)ents[i] + 8, own, sizeof own);
        FileLog("[GL-PERC]   [%d] %p %s enabled=%d owner=%s", i, ents[i], rn[0] ? rn : "?", (int)PerceptEnabledSeh(ents[i]), own[0] ? own : "?");
    } }
}
}
void NpcSyncSetAuthority(bool a) { g_OrdAuth = a; }

void NpcOrderClear() { TwinClear(); std::lock_guard<std::mutex> l(g_OrdMu); g_OrdMembers.clear(); g_OwnMembers.clear(); g_OrdTx.clear(); g_OrdTxActor.clear(); g_OrdRx.clear(); g_AlTx.clear(); g_AlRx.clear(); g_AlLocal.clear(); g_AlEcho.clear(); g_DistStamp = 0; }
void NpcSyncQueueOrder(void* member, void* order, uint32_t flag) {
    if (!member || !order) return;
    OrdRaw o; if (!ReadOrderSeh(member, order, flag, o)) return;
    char cls[64] = {}; if (!o.moveTo) { HeroTrace::RttiName(order, cls, sizeof cls); }
    const uint64_t ms = GetTickCount64();
    std::lock_guard<std::mutex> l(g_OrdMu);
    g_OrdMembers[o.actor] = { member, ms }; ++g_OrdSeen; if (o.moveTo) ++g_OrdMoveSeen;
    if (!o.moveTo) {
        int i = 0; for (; i < g_OrdClsN; ++i) if (!std::strcmp(g_OrdCls[i].name, cls)) break;
        if (i == g_OrdClsN && g_OrdClsN < 40) { std::strncpy(g_OrdCls[i].name, cls, 63); g_OrdCls[i].name[63] = 0; g_OrdCls[i].n = 0; ++g_OrdClsN; FileLog("[GL-ORD] new order class seen: %s (type id 0x%x)", cls[0] ? cls : "?", o.typeId); }
        if (i < g_OrdClsN) ++g_OrdCls[i].n;
        { const int ac = AlertClass(order);
          if (ac) { NpcAlertPayload p{}; const bool ok = ReadAlertSeh(order, flag, ac, p);
            if (ac == 7 && (!ok || p.Pos[0] >= 0.f)) {  }
            else { if (ac != 9) g_AlLocal[o.actor] = { ms, ac }; ++g_AlSeen; auto e = g_AlEcho.find(o.actor); const bool echo = e != g_AlEcho.end() && e->second.ms > ms && e->second.cls == ac;
              if (ok && !echo && g_AlTx.size() < 64) g_AlTx.push_back({ o.actor, p }); } } }
        return;
    }
    { 
      g_AlLocal[o.actor] = { ms, 5 };
      if (g_AlTx.size() < 64) { ++g_AlSeen; auto e = g_AlEcho.find(o.actor); const bool echo = e != g_AlEcho.end() && e->second.ms > ms && e->second.cls == 5;
        NpcAlertPayload p{}; if (!echo && ReadAlertSeh(order, flag, 5, p)) g_AlTx.push_back({ o.actor, p }); } }
}
void NpcSyncOnMember(void* member) {
    void* actor = nullptr; __try { actor = *(void**)((uint8_t*)member + 0x88); } __except (EXCEPTION_EXECUTE_HANDLER) { return; }
    if (!actor) return; std::lock_guard<std::mutex> l(g_OrdMu); g_OrdMembers[actor] = { member, GetTickCount64() }; ++g_AlMembers;
}
void NpcSyncOnAlert(const uint8_t* body, size_t len) {
    if (len < sizeof(NpcAlertPayload)) return;
    NpcAlertPayload p; std::memcpy(&p, body, sizeof p);
    std::lock_guard<std::mutex> l(g_OrdMu); ++g_AlRx0; if (g_AlRx.size() < 128) g_AlRx.push_back({ p, GetTickCount64() + 8000 });
}
void NpcSyncOnOrder(const uint8_t* body, size_t len) {
    if (len < sizeof(NpcOrderPayload)) return;
    NpcOrderPayload p; std::memcpy(&p, body, sizeof p);
    std::lock_guard<std::mutex> l(g_OrdMu); if (!g_OrdAuth && g_OrdRx.size() < 256) g_OrdRx.push_back(p);
}
void NpcSyncOnWalk(const uint8_t* body, size_t len) {
    if (len < sizeof(NpcWalkHeader) || len > 2048) return;
    std::lock_guard<std::mutex> l(g_WkMu); if (g_WkRx.size() < 64) g_WkRx.emplace_back(body, body + len);
}
namespace {
bool LocalHeroPos3(float out[3]) {
    __try { auto h = SDK()->GetLocalPlayer(); if (!h || !h.m_entityRef) return false; return BodyPos(h.m_entityRef, out); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool ReadFacing(const ZEntityRef& ref, float rot[4]) {
    __try { ZEntityRef r = ref; auto* sp = r ? r.QueryInterface<ZSpatialEntity>() : nullptr; if (!sp) return false; const SMatrix m = sp->GetObjectToWorldMatrix(); rot[0] = m.XAxis.x; rot[1] = m.XAxis.y; rot[2] = m.YAxis.x; rot[3] = m.YAxis.y; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
float Dist3(const float a[3], const float b[3]) { const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2]; return std::sqrt(x * x + y * y + z * z); }
bool PeerOwnsNpc(uint64_t key) {
    std::lock_guard<std::mutex> l(g_NpcOwnMu);
    auto it = g_NpcOwn.find(key);
    return it == g_NpcOwn.end() ? !g_OrdAuth.load() : it->second == 2;
}
void SetOwner(uint64_t key, bool peer, uint32_t epoch) {
    std::lock_guard<std::mutex> l(g_NpcOwnMu);
    auto& side = g_NpcOwn[key];
    if (side == (peer ? 2 : 1) && epochs[key] == epoch) return;
    epochs[key]=epoch; walkSeq.erase(key);
    auto actor = g_St.find(key);
    if (actor != g_St.end()) actor->second.remoteMoveUntil = 0;
    side = peer ? 2 : 1;
    g_Wk.erase(key); g_WkSent.erase(key); issued.erase(key); failAt.erase(key); g_LocoByKey.erase(key);
}
bool WalkSkip(uint64_t key, const St& st, bool leavingOk = false) {
    if (!st.a || !st.known || st.state != kUp || st.tp || st.drag || st.rdrag || st.pull || st.poseActive) return true;
    if (g_SeqAct.count(key) || g_SeqHeld.count(key) || g_CCHeld.count(key) || (!leavingOk && AiWakeLeaving(st.a))) return true;
    bool alive = true; if (!ReadAlive(st.a, alive) || !alive) return true;
    return false;
}
uint32_t g_WkTx = 0, g_WkRxN = 0, g_WkSnaps = 0, g_WkEased = 0, g_WkReverts = 0, g_WkWrites = 0, g_WkSeq = 0, g_WkLoco = 0, g_WkLocoFail = 0, g_LocoYield = 0, g_LocoOwnWalk = 0, g_LocoInsist = 0;
void SetRemoteTarget(St& st, const float p[3]) { std::memcpy(st.remoteTgt, p, 12); st.remoteTgtSet = true; st.locoRefused = false; }
bool ReadLocoSeh(const void* req, float pos[3], float face[4], uint32_t& speed, uint32_t& mode) {
    if (!req) return false;
    __try {
        const uint8_t* r = (const uint8_t*)req;
        const uint64_t flags = *(const uint64_t*)(r + 0xD8);
        const uint8_t* rec = nullptr; uint32_t count = 0;
        if ((flags >> 62) & 1ull) { count = (uint32_t)(flags & 0xffu); rec = r + 0xC8; }
        else {
            rec = *(const uint8_t* const*)(r + 0xC8);
            const uint8_t* end = *(const uint8_t* const*)(r + 0xD0);
            if (rec && end > rec) count = (uint32_t)((end - rec) / 0x20u);
        }
        if (!count || count > 32 || !rec) return false;
        const float x = *(const float*)rec, y = *(const float*)(rec + 4), z = *(const float*)(rec + 8);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
        if (std::fabs(x) > 1.0e5f || std::fabs(y) > 1.0e5f || std::fabs(z) > 1.0e5f) return false;
        pos[0] = x; pos[1] = y; pos[2] = z;
        speed = *(const uint32_t*)(r + 0xB0); mode = *(const uint32_t*)(r + 0xBC);
        std::memcpy(face, r + 0x110, 16);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void* ActorAnim(void* actor) {
    if (!actor) return nullptr;
    __try { return *(void**)((uint8_t*)actor + 0x10b8); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
void DrainLoco(uint64_t ms) {
    std::vector<LocoCap> got;
    { std::lock_guard<std::mutex> l(g_LocoMu); got.reserve(g_LocoByAnim.size()); for (const auto& kv : g_LocoByAnim) got.push_back(kv.second); g_LocoByAnim.clear(); }
    for (const LocoCap& c : got) {
        uint64_t key = 0;
        for (const auto& kv : g_St) {
            const St& st = kv.second;
            if (!st.a || ms - st.seenMs > 1500) continue;
            if (ActorAnim(st.a) == c.anim) { key = kv.first; break; }
        }
        if (!key) {
            if (ms <= c.ms + 600) {
                std::lock_guard<std::mutex> lock(g_LocoMu);
                if (g_LocoByAnim.size() < 400) g_LocoByAnim.emplace(c.anim,c);
                continue;
            }
            ++g_LocoNoNpc;
            if (g_LocoNoNpc == 400 && g_LocoResolved == 0 && g_St.size() > 4) {
                void* sample = nullptr; for (const auto& kv : g_St) if (kv.second.a) { sample = ActorAnim(kv.second.a); break; }
                FileLog("[GL-WALK] locomotion anim %p matched no NPC (actor+0x10b8 sample %p, known %zu). Walk stays on MoveTo until a command matches an NPC", c.anim, sample, g_St.size());
            }
            continue;
        }
        g_LocoByKey[key] = c;
        if (g_LocoResolved < 8) { char nm[64] = "?"; auto s = g_St.find(key); if (s != g_St.end() && s->second.a) Name(s->second.a, nm, sizeof nm);
            FileLog("[GL-WALK] locomotion command '%s' -> (%.1f %.1f %.1f) speed %u mode %u", nm, c.pos[0], c.pos[1], c.pos[2], c.speed, c.mode); }
        ++g_LocoResolved;
    }
    for (auto it = g_LocoByKey.begin(); it != g_LocoByKey.end(); ) { if (it->second.ms < ms && ms - it->second.ms > 2500) it = g_LocoByKey.erase(it); else ++it; }
}
const uint32_t kLeaveSituation = 0x13d910_rva, kPauseRva = 0x15f740_rva, kCtlEnter = 0x3bb7c0_rva, kCtlLeave = 0x3bb950_rva, kPlace = 0x3bcb70_rva, kStand = 0x3bc2b0_rva, kCeaseFire = 0x3b9470_rva, kDrawGun = 0x154a50_rva, kStowGun = 0x154b80_rva, kEmptyHands = 0x154840_rva;
const uint32_t kLeeVt = 0x1def808_rva , kBodyStates = 0x22d2868_rva, kCutSequence = 0x22d2820_rva, kSchedule = 0x3068ec8_rva; constexpr size_t kActInventory = 0x530;
uint32_t g_SceneOff = 0;
struct TwinStats { uint32_t taken = 0, fault = 0, back = 0, lost = 0, freed = 0, claimTx = 0, claimRx = 0, placed = 0, noSlot = 0, granted = 0, refused = 0; uint64_t backMax = 0; float worst = 0.f; } g_Tw;
std::unordered_map<std::string, uint32_t> g_TwWhy; uint32_t g_SeatWhy[Director::kWhys] = {};
std::mutex g_ShMu; std::vector<NpcShotPayload> g_ShTx, g_ShRx; uint32_t g_ShSent = 0, g_ShFired = 0, g_ShNoTwin = 0, g_ShNoGun = 0;
bool TwinReady() {
    if (g_TwinOk < 0) {
        struct Want { uint32_t rva; const char* name; uint8_t n, b[20]; };
        static const Want w[] = {
            { kPauseRva, "pause", 18, { 0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x44,0x0f,0xb6,0x81,0x7d,0x11,0x00,0x00 } },
            { kCtlEnter, "hold", 16, { 0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x30,0x8b,0xfa,0x48,0x8b,0xd9,0xe8 } },
            { kCtlLeave, "let go", 18, { 0x40,0x57,0x48,0x83,0xec,0x20,0xf6,0x81,0xd1,0x00,0x00,0x00,0x01,0x48,0x8b,0xf9,0x0f,0x84 } },
            { kPlace, "place", 11, { 0x48,0x81,0xec,0xd8,0x00,0x00,0x00,0xf3,0x0f,0x10,0x0d } },
            { kStand, "stand", 20, { 0x48,0x8b,0xc4,0x55,0x53,0x41,0x55,0x48,0x8d,0x68,0xa1,0x48,0x81,0xec,0xd0,0x00,0x00,0x00,0x0f,0x10 } },
            { kCeaseFire, "stop firing", 13, { 0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0x81,0xd8,0x00,0x00,0x00 } },
            { kDrawGun, "draw", 20, { 0x48,0x89,0x5c,0x24,0x18,0x57,0x48,0x83,0xec,0x30,0x48,0x8b,0x01,0x48,0x8b,0xd9,0xff,0x90,0x48,0x01 } },
            { kStowGun, "stow", 9, { 0x40,0x53,0x48,0x83,0xec,0x20,0x48,0x8b,0x05 } },
            { kEmptyHands, "let go of things", 16, { 0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0xf9,0x0f,0xb6,0xda } } };
        g_TwinOk = 1;
        for (const Want& x : w) {
            bool ok = false; __try { ok = !std::memcmp(ExeBase() + x.rva, x.b, x.n); } __except (EXCEPTION_EXECUTE_HANDLER) {}
            if (!ok) { g_TwinOk = 0; FileLog("[GL-TWIN] exe+0x%X (%s): other bytes than expected", x.rva, x.name); }
        }
        FileLog("[GL-TWIN] showing the other game's NPCs: %s, at most %d at once", g_TwinOk ? "ready" : "OFF", g_TwinMax.load());
    }
    return g_TwinOk == 1;
}
int32_t SlotOf(const void* a) { __try { return *(const int32_t*)((const uint8_t*)a + 0x119c); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
uint8_t* BodyOf(const void* a) { return *(uint8_t* const*)((const uint8_t*)a + 0x10b8); }
int AiMode(ZActor* a) {
    __try {
        const uint8_t* p = (const uint8_t*)a; const uint8_t* b = BodyOf(a); const int32_t slot = *(const int32_t*)(p + 0x119c);
        if (!b) return -1; if (b[0xd1] & 1) return 2; if (slot < 0 || slot >= 500) return 3;
        return (p[0x117d] & 0x80) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
bool AiPaused(ZActor* a) { __try { return (((const uint8_t*)a)[0x117d] & 0x80) != 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
int SituationOf(const void* a) { __try { return *(void* const*)((const uint8_t*)a + 0x1300) ? *(const int32_t*)((const uint8_t*)a + 0x1308) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
int LeaveSituation(ZActor* a) {
    static const uint8_t want[] = { 0x40,0x53,0x56,0x41,0x56,0x48,0x83,0xec,0x40,0x4c,0x8b,0xf2,0x48,0x8b,0xf1,0x48,0x8b,0x51,0x20 };
    static const bool ok = !std::memcmp(ExeBase() + kLeaveSituation, want, sizeof want); if (!ok) return -1;
    __try {
        void* s = *(void**)((uint8_t*)a + 0x1300); if (!s) return 0;
        ZEntityRef r; if (!EntityOf(a, r)) return 0; uint64_t ref[2] = { *(uint64_t*)&r, (uint64_t)a };
        return ((uint64_t(*)(void*, void*))(ExeBase() + kLeaveSituation))(s, ref) & 0xff ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; return -2; }
}
bool PauseAi(ZActor* a, bool on) { __try { ((void(*)(void*, uint8_t))(ExeBase() + kPauseRva))(a, on ? 1 : 0); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; return false; } }
uint8_t* NetNode(uint8_t* net, uint32_t id) {
    if (!net || id == 0xffffffffu || id > 0xffff) return nullptr;
    uint8_t* n = (*(uint8_t***)(*(uint8_t**)(net + 0x18) + 0xe0))[id]; if (!n) return nullptr;
    const uint8_t* vt = *(uint8_t**)n; return vt > ExeBase() + 0x1c00000 && vt < ExeBase() + 0x2400000 ? n : nullptr;
}
bool GameHolds(ZActor* a) {
    __try {
        uint8_t* b = BodyOf(a); if (!b || !(b[0xd1] & 1)) return false;
        const uint8_t* host = *(uint8_t**)(b + 0x60); if (host && *(void* const*)(host + 0x18)) return true;
        const uint8_t* n = NetNode(*(uint8_t**)(*(uint8_t**)(b + 0x50) + 8), *(const uint32_t*)(ExeBase() + kBodyStates)); if (!n) return false;
        const uint8_t* d = (const uint8_t*)(*(const uint64_t*)(n + 8) & ~3ull); const uint32_t c = d ? *(const uint32_t*)(d + 0x28) : 0, want = *(const uint32_t*)(n + 0x1c), s = want < c ? want : *(const uint16_t*)(n + 0x18);
        return s < c && *(const uint32_t*)(*(const uint8_t* const*)(d + 0x30) + (size_t)s * 0x20) == *(const uint32_t*)(ExeBase() + kCutSequence);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; return true; }
}
bool InFight(ZActor* a) {
    if (NpcCallFighting(a)) return true;
    __try { const uint8_t* b = BodyOf(a); if (!b || !(b[0xd1] & 1)) return false; const uint8_t* host = *(uint8_t* const*)(b + 0x60); const uint8_t* g = host ? *(uint8_t* const*)(host + 0x18) : nullptr; return g && *(uint8_t* const*)g == ExeBase() + kLeeVt; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool HoldBody(ZActor* a) {
    __try {
        uint8_t* hands = *(uint8_t**)((uint8_t*)a + 0x550); uint32_t was[2] = {};
        if (hands) { std::memcpy(was, hands + 0x20, 8); *(uint32_t*)(hands + 0x20) = 0xffffffffu; *(int32_t*)(hands + 0x24) = 0x7fffffff; }
        ((uint32_t(*)(void*, int))(ExeBase() + kCtlEnter))(BodyOf(a), 0);
        if (hands) std::memcpy(hands + 0x20, was, 8);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; return false; }
}
bool EmptyHands(ZActor* a, bool weapons) { __try { ((void(*)(void*, uint8_t))(ExeBase() + kEmptyHands))((uint8_t*)a + 0x2e8, weapons ? 1 : 0); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; return false; } }
void LetGo(ZActor* a, bool walks) {
    __try {
        uint8_t* b = BodyOf(a); if (!b || !(b[0xd1] & 1)) return;
        ((void(*)(void*))(ExeBase() + kCtlLeave))(b);
        if (walks) { alignas(16) float m[16]; std::memcpy(m, b + 0x1d0, 64); ((void(*)(void*, const float*, char))(ExeBase() + kStand))(b, m, 0); }
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; }
}
bool PutBody(ZActor* a, const float m[16]) {
    __try {
        uint8_t* b = BodyOf(a); ((void(*)(void*, const float*))(ExeBase() + kPlace))(b, m);
        uint8_t* i = (uint8_t*)a + 0x2e8; uint8_t* k = (*(uint8_t*(**)(void*))(*(uint8_t**)i + 0xa0))(i); if (!k) return true;
        if (uint8_t* p = *(uint8_t**)(k + 0x10)) { std::memcpy(p + 0x50, b + 0x1d0, 64); *(int64_t*)(p + 0x90) = *(const int64_t*)(ExeBase() + 0x3c28d08_rva); }
        if (uint8_t* q = *(uint8_t**)(k + 0x18)) std::memcpy(q + 0x1a0, b + 0x1d0, 64);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; return false; }
}
void CeaseFire(ZActor* a) { __try { uint8_t* b = BodyOf(a); if (b && *(void**)(b + 0xd8)) ((void(*)(void*))(ExeBase() + kCeaseFire))(b); } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; } }
bool GunOut(const void* a) {
    __try { const uint8_t* i = a ? *(const uint8_t* const*)((const uint8_t*)a + kActInventory) : nullptr; const void* const* h = i ? *(const void* const* const*)(i + 0x90) : nullptr; return h && *h && *h == *(const void* const*)(i + 0xa0); }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
constexpr size_t kIconNow = 0x1280, kIconForced = 0x1180;
std::atomic<uint8_t> g_IconQuiet[500], g_ShownSlot[500], g_EveryFrame[500]; std::atomic<uint32_t> g_TurnFrames{ 0 }, g_TurnAdded{ 0 }, g_TurnWaited{ 0 };
void MarkShown() {
    uint8_t on[500] = {}; __try { for (const auto& kv : g_Twin) { const int32_t s = *(const int32_t*)((const uint8_t*)kv.second.a + 0x119c); if (s >= 0 && s < 500) on[s] = kv.second.away ? 3 : 1; } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    for (int i = 0; i < 500; ++i) if (g_ShownSlot[i] != on[i]) g_ShownSlot[i] = on[i];
}
std::atomic<uint32_t> g_IconShown{ 0 }, g_IconOff{ 0 };
int IconNow(const void* a) { __try { const int i = *(const int*)((const uint8_t*)a + kIconNow); return i >= 0 && i <= 12 ? i : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
void IconQuiet(const void* a, bool on) { __try { const int32_t s = *(const int32_t*)((const uint8_t*)a + 0x119c); if (s >= 0 && s < 500) g_IconQuiet[s] = on; } __except (EXCEPTION_EXECUTE_HANDLER) {} }
void ShowIcon(TwinLive& t, uint8_t want, uint64_t ms) {
    __try {
        int& forced = *(int*)((uint8_t*)t.a + kIconForced);
        if (t.icon && forced != t.icon) t.icon = 0;
        if (want == t.icon) return;
        if (!t.icon) t.iconWas = forced;
        forced = want ? want : t.iconWas; t.icon = want; t.iconMs = ms; if (want) ++g_IconShown;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; }
}
void EndIcon(TwinLive& t, uint64_t ms) { ShowIcon(t, 0, ms); IconQuiet(t.a, false); }
void ShowGun(ZActor* a, bool out) { __try { ((char(*)(void*))(ExeBase() + (out ? kDrawGun : kStowGun)))((uint8_t*)a + 0x2e8); } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; } }
bool IsGuard(ZActor* a) { __try { auto* o = a->m_rOutfit.m_pInterfaceRef; return o && o->m_eActorType == EActorType::eAT_Guard; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
int ReadTension(void* actor) {
    __try { uint8_t* i = (uint8_t*)actor + 0x2e8; uint8_t* k = (*(uint8_t*(**)(void*))(*(uint8_t**)i + 0xa0))(i); const int t = k ? *(const int*)(k + 0x90) : -1; return t >= 0 && t <= 8 ? t : -1; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
int NpcSenseLocal(ZActor* a) {
    __try {
        uint8_t* itf = (uint8_t*)a + 0x2e8; const uint8_t* vt = *(const uint8_t* const*)itf; const uint8_t* base = ExeBase();
        if (vt < base + 0x1c00000 || vt > base + 0x2400000) return -1;
        const uint8_t* k = ((const uint8_t*(*)(void*))*(void* const*)(vt + 0xa0))(itf); if (!k) return -1;
        const uint8_t* st = *(const uint8_t* const*)(k + 0x48); const uint8_t* tags = *(const uint8_t* const*)(base + 0x30e9660_rva); if (!st || !tags) return -1;
        const uint32_t n = *(const uint32_t*)(st + 0x40); if (n > 16) return -1;
        const int64_t now = *(const int64_t*)(base + 0x3c28d08_rva); int out = 0;
        for (size_t off : { (size_t)0x64, (size_t)0x70 }) { const float f = *(const float*)(k + off); if (std::isfinite(f) && f > 0.f) out |= Director::kGlance; }
        for (uint32_t i = 0; i < n; ++i) {
            const uint32_t* t = (const uint32_t*)(tags + (size_t)*(const uint16_t*)(st + 0x20 + i * 2) * 12);
            if (t[2] != 0xffffffffu && ((int64_t)t[2] << 12) <= now) continue;
            out |= Director::Meaning((int)(t[0] & 0x7fffffff), (float)(int32_t)((uint32_t)(now >> 12) - t[1]) / 256.f, t[2] == 0xffffffffu);
        }
        return out;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
uint8_t* ScheduleOf(const void* a) {
    const int32_t slot = *(const int32_t*)((const uint8_t*)a + 0x119c); if (slot < 0 || slot >= 500) return nullptr;
    uint8_t* s = ExeBase() + kSchedule + (size_t)slot * 0xf8; return *(void* const*)(s + 8) == a ? s : nullptr;
}
bool Busy(ZActor* a) {
    if (Twin::SharedIcon(IconNow(a))) return true;
    __try { const uint8_t* s = ScheduleOf(a); const int* n = s ? *(const int* const*)(s + 0xa0) : nullptr; return n && Director::Unfinished(*n); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void DecideNow(ZActor* a) { __try { if (uint8_t* s = ScheduleOf(a)) s[0x20] = 1; } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; } }
struct BackCheck { uint64_t key; ZActor* a; uint64_t ms; bool game; uint64_t asked = 0; int fresh = 0; }; std::vector<BackCheck> g_Back;
void BackStep(uint64_t ms) {
    for (auto it = g_Back.begin(); it != g_Back.end();) {
        const auto s = g_St.find(it->key); bool alive = true; int has = -1; uint32_t f[6] = {};
        const bool there = s != g_St.end() && s->second.a == it->a && s->second.state == kUp && ms - s->second.seenMs < 1000 && !g_Twin.count(it->key) && !g_CCHeld.count(it->key) && !g_SeqHeld.count(it->key) && ReadAlive(it->a, alive) && alive;
        const int mode = there ? AiMode(it->a) : -1; char nm[64];
        if (it->game && mode == 2) { it->ms = ms; ++it; continue; }
        if (it->game && mode == 1) {
            if (ms - it->ms < 1500) { ++it; continue; }
            PauseAi(it->a, false); DecideNow(it->a); it->game = false; it->ms = ms; ++g_Tw.freed; Name(it->a, nm, sizeof nm); FileLog("[GL-TWIN] '%s' was still paused after the game's own animation ended: AI switched back on", nm); ++it; continue;
        }
        if (mode == 0 || mode == 1)
            __try { if (const uint8_t* q = ScheduleOf(it->a)) { has = *(void* const*)(q + 0xe0) ? 1 : 0; f[0] = q[0x2c]; f[1] = q[0x20]; f[2] = q[0x21]; f[3] = *(const uint32_t*)(q + 0x18); f[4] = *(void* const*)(q + 0x78) != nullptr; f[5] = *(void* const*)(q + 0xa0) != nullptr; } } __except (EXCEPTION_EXECUTE_HANDLER) { has = -1; }
        if (has == 0 && ms - it->ms < 8000) {
            if (ms - std::max(it->ms, it->asked) > 500) { it->asked = ms; if (mode == 0 && it->fresh < 3 && ms - it->ms > 1500u + 2000u * it->fresh) { ++it->fresh; if (PauseAi(it->a, true)) PauseAi(it->a, false); } DecideNow(it->a); }
            ++it; continue;
        }
        if (has == 1) { ++g_Tw.back; g_Tw.backMax = std::max(g_Tw.backMax, ms - it->ms); static uint32_t slow = 0; if (ms - it->ms > 1000 && slow++ < 60) { Name(it->a, nm, sizeof nm); FileLog("[GL-TWIN] '%s' only had something to do again %.1f s after the AI came back", nm, (ms - it->ms) / 1000.0); } }
        else if (has == 0) { ++g_Tw.lost; Name(it->a, nm, sizeof nm); FileLog("[GL-TWIN] '%s' has no behaviour 8 s after it got its AI back: mode %d, flags %X, needs a decision %u/%u, tree %u, next %u, current %u", nm, mode, f[0], f[1], f[2], f[3], f[4], f[5]); }
        it = g_Back.erase(it);
    }
}
void TwinEnd(uint64_t key, const char* why, bool toAi, uint64_t cool) {
    const uint64_t ms = GetTickCount64(); if (cool) g_TwCool[key] = ms + cool;
    const auto it = g_Twin.find(key); if (it == g_Twin.end()) return;
    TwinLive t = it->second; g_Twin.erase(it); NpcPosePlaced(key, false);
    const auto s = g_St.find(key); if (s == g_St.end() || s->second.a != t.a) return;
    EndIcon(t, ms); s->second.mixedMs = ms;
    if (t.shots) CeaseFire(t.a);
    if (GameHolds(t.a)) g_Back.push_back({ key, t.a, ms, true });
    else {
        if (t.held) LetGo(t.a, toAi);
        if (AiMode(t.a) == 1 && PauseAi(t.a, false) && toAi) { DecideNow(t.a); if (t.had) g_Back.push_back({ key, t.a, ms, false }); }
    }
    if (toAi && RunsHere(key, s->second, ms)) NpcPoseWatch(key, Pose::kNear, 1000);
    ++g_TwWhy[why]; g_Tw.worst = std::max(g_Tw.worst, t.worst);
    static uint32_t n = 0; if (n++ < 800) { char nm[64]; Name(t.a, nm, sizeof nm); FileLog("[GL-TWIN] '%s' lives here again: %s (shown %.1f s, moved by something else at most %.2f m, %u shots)", nm, why, (ms - t.startMs) / 1000.0, t.worst, t.shots); }
}
void TwinReleaseAll(const char* why) {
    if (g_Twin.empty()) return;
    const size_t n = TakeSnapshot(); std::vector<uint64_t> live, gone;
    for (auto& [key, t] : g_Twin) { bool ok = false; for (size_t i = 0; i < n && !ok; ++i) ok = g_Snap[i].a == t.a; (ok ? live : gone).push_back(key); }
    for (uint64_t k : gone) { NpcPosePlaced(k, false); g_Twin.erase(k); } for (uint64_t k : live) TwinEnd(k, why, true, 0);
}
bool MayTake(uint64_t key, const St& st, uint64_t ms) {
    if (WalkSkip(key, st, true) || ms - st.seenMs > 400) return false;
    const auto c = g_TwCool.find(key); if (c != g_TwCool.end() && ms < c->second) return false;
    const int m = AiMode(st.a); if (m == 3) ++g_Tw.noSlot; return m == 0;
}
bool HasBehaviour(const void* a) { __try { const uint8_t* q = ScheduleOf(a); return q && *(void* const*)(q + 0xe0); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool ApplyTensionSeh(void* actor, int tension);
void LeaveFight(ZActor* a, const char* when) {
    const int s = SituationOf(a), t = ReadTension(a); const int r = Guard::OwnFight(s) ? LeaveSituation(a) : 0; const bool calm = t >= Guard::kHostile && ApplyTensionSeh(a, Guard::ShownTension(t));
    if (!r && !calm) return;
    static uint32_t n = 0; if (n++ < 400) { char nm[64]; Name(a, nm, sizeof nm); FileLog("[GL-FIGHT] '%s' %s: situation %d %s, now in %d, tension %d -> %d", nm, when, s, r == 1 ? "left" : r ? "NOT left" : "kept", SituationOf(a), t, ReadTension(a)); }
}
bool SamePlace(const float a[16], const float b[16]) { for (int i = 0; i < 15; ++i) if (std::fabs(a[i] - b[i]) > 0.0005f) return false; return true; }
uint8_t PeerDuty(const St& st, uint64_t ms) { return Twin::Within(st.peerDutyMs, ms, Twin::kLookMs) ? st.peerDuty : 0; }
void TwinTake(uint64_t key, St& st, uint64_t ms, uint64_t lastGood, const char* why) {
    const bool had = HasBehaviour(st.a); if (!PauseAi(st.a, true)) return;
    CeaseFire(st.a); LeaveFight(st.a, "runs in the other game"); TwinLive t{}; t.a = st.a; t.had = had; t.startMs = ms; t.lastGood = lastGood; BodyPos(st.ref, t.at); g_Twin[key] = t;
    issued.erase(key); g_Wk.erase(key); st.remoteMoveUntil = 0; NpcPoseUnwatch(key, Pose::kNear); NpcPoseUnwatch(key, Pose::kTouched);
    PoseView v; const float off = NpcPoseSee(key, v) && v.ready ? Dist3(t.at, v.place + 12) : -1.f;
    static uint64_t window = 0; static int said = 0; if (ms - window > 10000) { window = ms; said = 0; }
    ++g_Tw.taken; if (said++ < 25) { char nm[64]; Name(st.a, nm, sizeof nm); FileLog("[GL-TWIN] '%s' is shown from the other game: %s (it stands %.1f m from the real one)", nm, why, off); }
}
void EveryFrame(const uint8_t (&on)[500]) { for (int i = 0; i < 500; ++i) if (g_EveryFrame[i].load(std::memory_order_relaxed) != on[i]) g_EveryFrame[i].store(on[i], std::memory_order_relaxed); }
void StreamStep(uint64_t ms) {
    static uint64_t next = 0; static uint32_t news = 0; if (ms + (NpcPoseNews() != news ? 160 : 0) < next) return; next = ms + 200; news = NpcPoseNews();
    uint8_t turn[500] = {}; float peer[3]; if (g_TwinMax.load() <= 0 || !TwinReady() || !ReadPeer(peer)) { g_Streamed.clear(); EveryFrame(turn); return; }
    std::vector<std::pair<float, uint64_t>> c;
    for (auto& [key, st] : g_St) {
        float at[3]; if (!st.a || !st.known || st.state != kUp || ms - st.seenMs > 400 || g_Twin.count(key) || !RunsHere(key, st, ms) || !BodyPos(st.ref, at)) continue;
        c.push_back({ Dist3(at, peer), key });
    }
    if (c.size() > (size_t)Twin::kMaxSent) { std::nth_element(c.begin(), c.begin() + Twin::kMaxSent, c.end()); c.resize(Twin::kMaxSent); }
    g_Streamed.clear();
    for (auto& [d, key] : c) {
        const St& st = g_St[key]; float at[3]; if (!BodyPos(st.ref, at)) continue; const bool lively = (Twin::Claims(st.me, ms) | Twin::Claims(st.peer, ms)) & (Director::kAfter | Director::kHands | Twin::kAlert);
        const Twin::Need n = NpcPoseNeed(key, at, d, lively); g_Streamed.insert(key); NpcPoseWatch(key, Pose::kNear, 500, n.every, n.off);
        if (n.seen) if (const int32_t slot = SlotOf(st.a); slot >= 0 && slot < 500) turn[slot] = 1;
    }
    EveryFrame(turn);
}
float TwinGap(uint64_t key, const TwinLive& t, uint64_t ms, bool& drawn, std::string* tell);
void TwinStep(uint64_t ms) {
    Perf::Scope perf(Perf::Twin); MarkShown(); BackStep(ms);
    const int maxN = g_TwinMax.load(); if (maxN <= 0) { TwinReleaseAll("switched off"); return; } if (!TwinReady()) return;
    std::vector<std::pair<uint64_t, const char*>> done; std::vector<uint64_t> gone; uint32_t held = 0;
    for (auto& [key, t] : g_Twin) {
        const auto s = g_St.find(key); if (s == g_St.end() || s->second.a != t.a) { gone.push_back(key); continue; }
        St& st = s->second; if (ms < t.due || ms - st.seenMs > 600) continue;
        bool alive = true; if (!ReadAlive(t.a, alive)) continue;
        PoseView v{}; const bool any = NpcPoseSee(key, v), here = RunsHere(key, st, ms), game = GameHolds(t.a) || !AiPaused(t.a); if (any && v.ready) t.lastGood = std::max(t.lastGood, ms); if (any) t.due = ms + Twin::PlaceEvery(v.drawn);
        const Twin::Step step = Twin::Next(t.held, { alive && st.state == kUp, here, game, any && v.ready, v.weight }, t.lastGood, ms);
        if (step == Twin::Step::End) {
            const uint8_t mine = Twin::Claims(st.me, ms);
            done.push_back({ key, !alive || st.state != kUp ? "down" : game ? "the game animates it itself" : !here ? "nothing arrives any more" : mine & (Twin::kTouch | Twin::kHeld) ? "this player has hold of it" : mine & Twin::kHunt ? "it is after this player" : mine & Twin::kCrime ? "it knows of a crime of this player" : mine & Twin::kLook ? "it noticed this player" : "this game runs it now" }); continue;
        }
        if (step == Twin::Step::Enter) { if (!HoldBody(t.a)) { done.push_back({ key, "could not be held" }); continue; } t.held = true; t.fresh = true; NpcPosePlaced(key, true); }
        if (!t.held) continue; ++held;
        t.away = st.away;
        if (Guard::Leaves(SituationOf(t.a), t.sitMs, ms, t.away)) LeaveFight(t.a, "was called into one here");
        float cur[3], other = 0; if (!t.fresh && BodyPos(st.ref, cur)) t.worst = std::max(t.worst, other = Dist3(cur, t.at));
        if (any && v.ready && (t.fresh || other > 0.002f || !SamePlace(t.put, v.place))) { PutBody(t.a, v.place); std::memcpy(t.put, v.place, 64); std::memcpy(t.at, v.place + 12, 12); ++g_Tw.placed; t.fresh = false; }
        if (any && v.ready) {
            const uint8_t icon = v.flags >> 4; ShowIcon(t, icon, ms); IconQuiet(t.a, icon != 1);
            if (t.icon && t.iconMs && ms - t.iconMs > 700) { t.iconMs = 0; if (Twin::SharedIcon(IconNow(t.a)) != t.icon) { static uint32_t n = 0; ++g_IconOff; if (n++ < 40) FileLog("[GL-ICON] %016llx: icon %u was forced, the game shows %d", (unsigned long long)key, t.icon, IconNow(t.a)); } }
        }
        const bool gun = v.flags & Pose::kGunInHand; if (any && v.ready && gun != GunOut(t.a) && ms - t.gunMs > 500) { t.gunMs = ms; ShowGun(t.a, gun); }
    }
    for (uint64_t k : gone) { NpcPosePlaced(k, false); g_Twin.erase(k); }
    for (auto& [k, why] : done) TwinEnd(k, why, std::strcmp(why, "down") != 0, 0);
    static std::vector<uint64_t> keys; NpcPoseKeys(keys);
    for (uint64_t key : keys) {
        if ((int)g_Twin.size() >= maxN) break; if (g_Twin.count(key)) continue;
        const auto s = g_St.find(key); if (s == g_St.end() || !s->second.a || s->second.state != kUp || RunsHere(key, s->second, ms)) continue;
        PoseView v; if (NpcPoseSee(key, v) && v.ready && MayTake(key, s->second, ms)) TwinTake(key, s->second, ms, ms, "near");
    }
    if (g_TwCool.size() > 500) std::erase_if(g_TwCool, [&](const auto& c) { return ms > c.second; });
    static uint64_t log = 0; if (ms - log > 10000) { log = ms;
        std::string why, seat; for (auto& [w, n] : g_TwWhy) why += (why.empty() ? "" : ", ") + std::to_string(n) + "x " + w;
        for (int i = 1; i < Director::kWhys; ++i) if (g_SeatWhy[i]) seat += (seat.empty() ? "" : ", ") + std::to_string(g_SeatWhy[i]) + "x " + Director::Say((Director::Why)i);
        if (const uint32_t f = g_TurnFrames.exchange(0)) FileLog("[GL-TURN] %.1f people a frame were moved for the other player's screen, this game alone would have let them wait up to %u frames", (double)g_TurnAdded.exchange(0) / f, g_TurnWaited.exchange(0));
        if (!seat.empty()) FileLog("[GL-SEAT] changes so far: %s | asked by the client and granted %u, refused %u", seat.c_str(), g_Tw.granted, g_Tw.refused);
        int off = 0; for (auto& [key, t] : g_Twin) { bool drawn = false; std::string how; if (TwinGap(key, t, ms, drawn, nullptr) > 0.5f && drawn && ++off <= 4) { TwinGap(key, t, ms, drawn, &how); FileLog("[GL-TWIN] %016llx is not where it should be: %s", (unsigned long long)key, how.c_str()); } }
        if (off > 4) FileLog("[GL-TWIN] and %d more", off - 4);
        FileLog("[GL-TWIN] shown %zu (held %u), taken %u, sent to the other game %zu | ended: %s | AI back %u (slowest %llu ms), lost %u, waiting %zu, freed %u | moved by something else at most %.2f m, %u kept out of a scene | claims out %u in %u | no AI slot %u, icons %u (not taken %u), faults %u", g_Twin.size(), held, g_Tw.taken, g_Streamed.size(), why.empty() ? "none" : why.c_str(),
            g_Tw.back, (unsigned long long)g_Tw.backMax, g_Tw.lost, g_Back.size(), g_Tw.freed, g_Tw.worst, g_SceneOff, g_Tw.claimTx, g_Tw.claimRx, g_Tw.noSlot, g_IconShown.load(), g_IconOff.load(), g_Tw.fault); g_Tw.worst = 0; }
}
using ScenePlaceFn = void(*)(uint8_t* self, const float* m); ScenePlaceFn o_ScenePlace = nullptr, o_SceneRel = nullptr;
struct Scene { uint64_t ms = 0; bool off = false; }; std::unordered_map<const void*, Scene> g_Scene; std::mutex g_SceneMu;
bool TwinHeld(const void* actor) { if (!AiPaused((ZActor*)actor)) return false; for (const auto& kv : g_Twin) if (kv.second.a == actor) return kv.second.held; return false; }
bool SceneMayMove(uint8_t* self, const float* place) {
    const uint8_t* actor = self - 0x30; const uint64_t ms = GetTickCount64(); const bool ours = GetCurrentThreadId() == g_TickThread.load(), held = ours && TwinHeld(actor);
    std::lock_guard<std::mutex> l(g_SceneMu); const auto it = g_Scene.find(actor); if (it == g_Scene.end() && !held) return true;
    Scene& s = it == g_Scene.end() ? g_Scene[actor] : it->second; if (ms - s.ms > 500) s.off = false; s.ms = ms;
    if (held) { if (!s.off) ++g_SceneOff; s.off = true; return false; }
    if (!s.off) return true;
    float d = 1e9f; __try { const float* at = (const float*)(*(uint8_t* const*)(actor + 0xc0) + 0x60); if (place) d = std::hypot(at[0] - place[0], at[1] - place[1]); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (d < 0.3f) s.off = false; return !s.off;
}
void H_ScenePlace(uint8_t* self, const float* m) { if (SceneMayMove(self, m + 9)) o_ScenePlace(self, m); }
void H_SceneRel(uint8_t* self, const float* m) { if (SceneMayMove(self, nullptr)) o_SceneRel(self, m); }
bool PatchSlot(uint32_t rva, uint32_t want, void* hook, void** orig) {
    __try { void** slot = (void**)(ExeBase() + rva); if (*slot != ExeBase() + want) return false; DWORD old; if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false; *orig = *slot; InterlockedExchangePointer(slot, hook); VirtualProtect(slot, 8, old, &old); return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
struct PlaceRun { uint32_t slot, fn; const char* name; uint32_t at; };
const PlaceRun kPlaceRuns[] = {
    { 0x1e700d0_rva, 0x8a07f0_rva, "move", 0x48 }, { 0x1e6cee0_rva, 0x88b340_rva, "formation", 0x48 }, { 0x1e6c0a0_rva, 0x896d00_rva, "act", 0x48 },
    { 0x1e6c060_rva, 0x897870_rva, "approach", 0x48 }, { 0x1e70110_rva, 0x89b600_rva, "get help", 0x50 }, { 0x1dec0b8_rva, 0x38ca40_rva, "watch", 0x48 } };
constexpr size_t kPlaceRunN = sizeof kPlaceRuns / sizeof kPlaceRuns[0];
using RunFn = int(*)(uint8_t*); RunFn o_PlaceRun[kPlaceRunN] = {};
std::mutex g_LostMu; std::vector<std::pair<void*, uint32_t>> g_Lost;
void NoPlace(void* actor, uint32_t i) { std::lock_guard<std::mutex> l(g_LostMu); if (g_Lost.size() < 64) g_Lost.push_back({ actor, i }); }
template <size_t I> int H_PlaceRun(uint8_t* self) { if (*(void**)(self + kPlaceRuns[I].at)) return o_PlaceRun[I](self); NoPlace(*(void**)(self + 0x10), (uint32_t)I); return 1; }
bool DropOrderSeh(void* member, void* actor) {
    static const uint8_t want[] = { 0x40,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0x41,0x30,0x48,0x8b,0xf9,0x48,0x85,0xc0,0x0f,0x84 };
    __try {
        if (std::memcmp(ExeBase() + 0x143270_rva, want, sizeof want) || *(void**)((uint8_t*)member + 0x88) != actor || !*(void**)((uint8_t*)member + 0x30)) return false;
        ((void(*)(void*))(ExeBase() + 0x143270_rva))(member); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void LostStep() {
    std::vector<std::pair<void*, uint32_t>> lost; { std::lock_guard<std::mutex> l(g_LostMu); if (g_Lost.empty()) return; lost.swap(g_Lost); }
    for (auto& [actor, i] : lost) {
        const bool known = std::any_of(g_St.begin(), g_St.end(), [&, a = actor](const auto& kv) { return kv.second.a == a; }); if (!known) continue;
        void* own = nullptr; { std::lock_guard<std::mutex> l(g_OrdMu); const auto m = g_OwnMembers.find(actor); if (m != g_OwnMembers.end()) own = m->second; }
        const bool off = own && DropOrderSeh(own, actor);
        static uint32_t n = 0; if (n++ < 60) { char nm[64]; Name((ZActor*)actor, nm, sizeof nm); FileLog("[GL-ORD] '%s' was told to %s without a situation: refused, order of this mod %s", nm, kPlaceRuns[i].name, off ? "taken back" : "not found"); }
    }
}
const uint32_t kJoin = 0x13d390_rva; constexpr uint8_t kJoinPro[16] = { 0x44,0x89,0x4c,0x24,0x20,0x4c,0x89,0x44,0x24,0x18,0x53,0x57,0x41,0x54,0x41,0x57 };
using JoinFn = uint64_t(*)(uint8_t*, void* const*, void*, int); JoinFn o_Join = nullptr;
struct Asked { const void* a; int type, reason; bool no; }; std::mutex g_AskMu; std::vector<Asked> g_Asked; std::atomic<uint64_t> g_AskedMs[500]; std::atomic<uint32_t> g_AskedNo{ 0 };
uint8_t CallOf(uint8_t* situation, void* const* who, Asked& q, int& slot) {
    __try { q.a = who[1]; const uint8_t* data = *(uint8_t* const*)(situation + 0x20); q.type = *(const int*)(data + 0x28); slot = *(const int32_t*)((const uint8_t*)q.a + 0x119c); return slot >= 0 && slot < 500 && *(const uint32_t*)(data + 0x1038) && Guard::OwnFight(q.type) ? g_ShownSlot[slot].load(std::memory_order_relaxed) : 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
void NoteCall(const Asked& q, int slot) {
    const uint64_t ms = GetTickCount64(); uint64_t was = g_AskedMs[slot].load(); if (ms - was < 5000 || !g_AskedMs[slot].compare_exchange_strong(was, ms)) return;
    std::lock_guard<std::mutex> l(g_AskMu); if (g_Asked.size() < 64) g_Asked.push_back(q);
}
uint64_t H_Join(uint8_t* situation, void* const* who, void* relation, int reason) {
    Asked q{}; int slot = -1; const uint8_t shown = CallOf(situation, who, q, slot);
    if (shown) { q.reason = reason; q.no = shown & 2; NoteCall(q, slot); if (q.no) { ++g_AskedNo; return 0; } }
    return o_Join(situation, who, relation, reason);
}
void AskedStep() {
    std::vector<Asked> q; { std::lock_guard<std::mutex> l(g_AskMu); if (g_Asked.empty()) return; q.swap(g_Asked); }
    static const char* why[] = { "no reason given", "heard something", "alarm", "47 is strange", "47 breaks the law", "help", "helps a guard", "sees or hears the others", "goes on", "new", "helps a civilian", "it gets worse", "body", "accident", "stands down", "report", "held up", "wounded" };
    static uint32_t n = 0; for (const Asked& a : q) if (n++ < 300) for (auto& [key, st] : g_St) if (st.a == a.a) { char nm[64]; Name(st.a, nm, sizeof nm);
        FileLog("[GL-FIGHT] this game calls '%s' into situation %d (%s): %s (%u refused so far)", nm, a.type, a.reason >= 0 && a.reason < 18 ? why[a.reason] : "?", a.no ? "no, the other player needs him more" : "yes", g_AskedNo.load()); break; }
}
void InstallScenes() {
    static bool tried = false; if (tried) return; tried = true;
    FileLog("[GL-FIGHT] people of the other game stay out of fights here while the other player needs them: %s", HookPrologue(kJoin, kJoinPro, sizeof kJoinPro, (void*)&H_Join, (void**)&o_Join) ? "ready" : "OFF (other bytes than expected)");
    const bool a = PatchSlot(0x1d70658_rva, 0x15a530_rva, (void*)&H_ScenePlace, (void**)&o_ScenePlace), b = PatchSlot(0x1d70668_rva, 0xfb0a0_rva, (void*)&H_SceneRel, (void**)&o_SceneRel);
    void* const run[] = { (void*)&H_PlaceRun<0>, (void*)&H_PlaceRun<1>, (void*)&H_PlaceRun<2>, (void*)&H_PlaceRun<3>, (void*)&H_PlaceRun<4>, (void*)&H_PlaceRun<5> }; static_assert(sizeof run / sizeof run[0] == kPlaceRunN);
    int runs = 0; for (size_t i = 0; i < kPlaceRunN; ++i) runs += PatchSlot(kPlaceRuns[i].slot, kPlaceRuns[i].fn, run[i], (void**)&o_PlaceRun[i]);
    FileLog("[GL-ORD] orders without a situation are refused: %d of %zu ready", runs, kPlaceRunN);
    FileLog("[GL-TWIN] scenes of the level leave the people of the other game alone: %s, %s", a ? "ready" : "OFF (other bytes than expected)", b ? "ready" : "OFF (other bytes than expected)");
}
float TwinGap(uint64_t key, const TwinLive& t, uint64_t ms, bool& drawn, std::string* tell) {
    const auto s = g_St.find(key); if (s == g_St.end()) { if (tell) *tell = "not in the list of people"; return 0; }
    const St& st = s->second; PoseView v{}; const bool any = NpcPoseSee(key, v); float at[3] = {}; const bool body = BodyPos(st.ref, at); const float gap = any && body ? Dist3(at, v.place + 12) : 0.f; drawn = any && v.drawn;
    if (tell) {
        char b[600]; snprintf(b, sizeof b, "%.2f m from the place of its pose, body at %.2f %.2f, pose at %.2f %.2f, put last at %.2f %.2f | ai %d, AI paused %d, held %d, fresh %d, the game animates it %d, runs here %d | weight %.2f, ready %d, quiet %.0f ms | same actor %d, listed %lld ms ago, next look in %lld ms, last good pose %lld ms ago, state %d |%s%s%s%s%s%s%s%s", gap, at[0], at[1], v.place[12], v.place[13], t.at[0], t.at[1],
            AiMode(st.a), (int)AiPaused(st.a), (int)t.held, (int)t.fresh, (int)GameHolds(st.a), (int)RunsHere(key, st, ms), v.weight, (int)v.ready, v.quietMs, (int)(t.a == st.a), (long long)(ms - st.seenMs), (long long)(t.due > ms ? t.due - ms : 0), (long long)(ms - t.lastGood), (int)st.state,
            st.drag ? " drag" : "", st.rdrag ? " rdrag" : "", st.pull ? " pull" : "", st.tp ? " tp" : "", st.tpHold ? " tpHold" : "", st.carryAnim ? " carryAnim" : "", st.hid ? " hid" : "", g_SeqAct.count(key) ? " sequence" : "");
        *tell = b;
    }
    return gap;
}
void TwinClear() {
    for (auto& q : g_IconQuiet) q = 0; for (auto& q : g_ShownSlot) q = 0; for (auto& q : g_EveryFrame) q = 0;
    { std::lock_guard<std::mutex> l(g_SceneMu); g_Scene.clear(); }
    g_Twin.clear(); g_TwCool.clear(); g_Streamed.clear(); g_Back.clear(); g_Said.clear(); { std::lock_guard<std::mutex> l(g_AskMu); g_Asked.clear(); }
    { std::lock_guard<std::mutex> l(g_ShMu); g_ShTx.clear(); g_ShRx.clear(); } std::lock_guard<std::mutex> l(g_ClaimMu); g_ClaimRx.clear(); g_TouchLate.clear(); g_Noise.clear();
}
struct Where { float at[3] = {}; bool ok = false; } g_Me;
std::string Told(uint8_t w) { static const char* n[] = { "alarmed", "notices him", "hunts him", "touched by him", "saw his crime", "in sight", "busy", "in his hands" }; std::string o; for (int i = 0; i < 8; ++i) if (w >> i & 1) o += (o.empty() ? "" : ", ") + std::string(n[i]); return o.empty() ? "nothing" : o; }
void TellSeat(St& st, const char* how, const char* why, const Director::Side (&in)[2]) {
    static uint64_t window = 0; static int said = 0; const uint64_t ms = GetTickCount64(); if (ms - window > 10000) { window = ms; said = 0; }
    if (said++ >= 40) return; char nm[64]; Name(st.a, nm, sizeof nm);
    static const char* duty[Director::kDuties] = { "", ", part of a scene", ", talks to him", ", searches", ", arrests", ", fights" };
    auto one = [](const Director::Side& x) { char b[200]; snprintf(b, sizeof b, "%s%s, %.0f m%s%s", Told(x.what).c_str(), x.duty < Director::kDuties ? duty[x.duty] : "", std::min(x.metres, 999.f), x.down ? ", down" : "", x.fights ? ", in a fight" : x.wanted ? ", wanted" : ""); return std::string(b); };
    FileLog("[GL-SEAT] '%s' %s: %s (host: %s | client: %s)", nm, how, why, one(in[0]).c_str(), one(in[1]).c_str());
}
void Settle(uint64_t key, St& st, uint64_t ms) {
    const bool host = g_OrdAuth.load(); const int me = host ? 0 : 1; const uint8_t mine = Twin::Claims(st.me, ms), theirs = Twin::Claims(st.peer, ms); Director::Side in[2];
    if (!g_PeerHeroMs || ms - g_PeerHeroMs > 3000) { if (host) { st.seat = {}; return; } } else { in[me ^ 1].wanted = Twin::Within(g_HuntMs[1], ms, Director::kWantedMs); in[me ^ 1].fights = Twin::Within(g_HuntMs[1], ms, Director::kFightMs); }
    in[me].what = mine; in[me].duty = st.duty; in[me].down = LocalDowned(); in[me].wanted = Twin::Within(g_HuntMs[0], ms, Director::kWantedMs); in[me].fights = Twin::Within(g_HuntMs[0], ms, Director::kFightMs);
    in[me ^ 1].what = theirs; in[me ^ 1].duty = PeerDuty(st, ms); in[me ^ 1].down = g_PeerDown.load();
    if (float at[3]; (mine || theirs || st.duty || in[me ^ 1].duty || in[0].wanted || in[1].wanted || st.seat.side || !st.mine) && BodyPos(st.ref, at)) { if (g_Me.ok) in[me].metres = Dist3(at, g_Me.at); if (g_PeerHeroMs) in[me ^ 1].metres = Dist3(at, g_PeerHero); }
    Director::Why why = Director::Why::Stay; const bool guard = IsGuard(st.a); st.away = Director::NoCall(in[me ^ 1], in[me].metres, guard);
    if (!host) {
        const auto w = g_Word.find(key); const Director::Word word = w == g_Word.end() ? Director::Word{} : w->second; const bool asked = st.grab.at != 0;
        st.mine = Director::ClientRuns(word, st.grab, in, guard, ms, &why); SetOwner(key, !st.mine, word.epoch);
        if (asked && !st.grab.at && !word.side) TellSeat(st, "stays with the host's player", "the host has hold of them or did not answer", in);
    } else why = Director::Decide(st.seat, in, guard, ms);
    if (why == Director::Why::Stay) return;
    ++g_SeatWhy[(int)why]; TellSeat(st, host ? st.seat.side ? "now belongs to the client's player" : "now belongs to the host's player" : "is taken over at once", Director::Say(why), in);
}
void Witness(uint64_t key, St& st, uint64_t ms) {
    if (ms < st.bumpedUntil) Twin::Note(st.me, Twin::kLook, ms); st.duty = Director::DutyOf(SituationOf(st.a));
    const bool fight = InFight(st.a);
    if (fight && ms - st.letGoMs > 1500 && Director::LetsGo(RunsHere(key, st, ms), true, Twin::Within(st.peer.held, ms, Twin::kLookMs))) {
        st.letGoMs = ms; g_TwCool.erase(key); const bool ok = NpcCallEndFight(st.a); char nm[64]; Name(st.a, nm, sizeof nm);
        FileLog("[GL-SEAT] both players went for '%s' at the same moment: the other one had them first, %s", nm, ok ? "this player lets go" : "but this player's fight could not be ended");
    }
    if ((fight && ms - st.letGoMs > 1500) || g_SeqAct.count(key)) { Twin::Note(st.me, Twin::kTouch | Twin::kHeld, ms); NpcPoseWatch(key, Pose::kTouched, 600); return; }
    if (ms - st.letGoMs <= 1500) st.me = {};
    const int see = std::max(0, NpcSenseLocal(st.a));
    if (!(see & Director::kGlance)) st.glanceMs = 0; else if (!st.glanceMs) st.glanceMs = ms;
    Twin::Note(st.me, (uint8_t)((see & (Twin::kLook | Twin::kCrime | Twin::kSight)) | (st.glanceMs && ms - st.glanceMs >= Director::kGlanceMs ? Twin::kLook : 0)), ms);
    if (g_Twin.count(key) && Guard::OwnFight(SituationOf(st.a))) Twin::Note(st.me, Twin::kBusy, ms);
    if (g_Twin.count(key) || !RunsHere(key, st, ms)) return;
    const int t = ReadTension(st.a); float at[3];
    const bool hunts = t >= Guard::kHostile && IsGuard(st.a) && ((see & Twin::kSight) || (g_Me.ok && BodyPos(st.ref, at) && Dist3(at, g_Me.at) < 40.f));
    if (IsGuard(st.a) && g_Me.ok && BodyPos(st.ref, at) && Dist3(at, g_Me.at) < 30.f) {
        const int now = SituationOf(st.a) * 100 + t; if (now != st.mood) { static uint32_t n = 0; if (n++ < 600) { char nm[64]; Name(st.a, nm, sizeof nm); FileLog("[GL-FIGHT] '%s' at %.0f m: situation %d, tension %d (was %d, %d)%s%s", nm, Dist3(at, g_Me.at), now / 100, t, st.mood / 100, st.mood % 100, see & Twin::kCrime ? ", saw a crime" : "", see & Twin::kSight ? ", sees him" : ""); } st.mood = now; }
    }
    if (hunts) g_HuntMs[0] = ms;
    Twin::Note(st.me, (uint8_t)((t >= 4 ? Twin::kAlert : 0) | (hunts ? Twin::kHunt : 0) | (Busy(st.a) ? Twin::kBusy : 0)), ms);
}
constexpr uint64_t kDownFightMs = 20000;
void DownFightStep(uint64_t ms) {
    static uint64_t since = 0; if (!LocalDowned()) { since = 0; return; } if (!since) since = ms; if (ms - since < kDownFightMs) return;
    for (auto& [key, st] : g_St) if (st.a && st.state == kUp && ms - st.seenMs < 400 && st.duty >= Director::kArrest && ms - st.tiredMs > 5000 && !g_Twin.count(key) && RunsHere(key, st, ms)) { st.tiredMs = ms; LeaveFight(st.a, "still stood over the downed player"); }
}
void FightCensus(uint64_t ms) {
    static uint64_t next = 0; static uint32_t said = 0; if (ms < next || said > 300) return; next = ms + 2000; if (!g_Me.ok || LocalDowned() || !Twin::Within(g_HuntMs[0], ms, Director::kFightMs)) return;
    int fight = 0, shown = 0, idle = 0; std::string who;
    for (auto& [key, st] : g_St) {
        float at[3]; if (!st.a || st.state != kUp || ms - st.seenMs > 400 || !IsGuard(st.a) || !BodyPos(st.ref, at)) continue; const float d = Dist3(at, g_Me.at); if (d > 25.f) continue;
        const bool here = RunsHere(key, st, ms); if (here && (st.duty >= Director::kArrest || ReadTension(st.a) >= Guard::kHostile)) { ++fight; continue; }
        ++(here ? idle : shown); if (who.size() > 700) continue; char nm[64], b[220]; Name(st.a, nm, sizeof nm);
        snprintf(b, sizeof b, " | '%s' %.0f m, %s: situation %d, tension %d, %s", nm, d, here ? "runs here" : "runs in the other game", SituationOf(st.a), ReadTension(st.a), Told(Twin::Claims(here ? st.me : st.peer, ms)).c_str()); who += b;
    }
    if (idle + shown == 0) return; ++said; FileLog("[GL-FIGHT] guards within 25 m of this player's fight: %d in it, %d not in it, %d busy in the other game%s", fight, idle, shown, who.c_str());
}
void ClaimStep(uint64_t ms, const NpcSendFn& send) {
    g_TickThread = GetCurrentThreadId(); g_Me.ok = LocalHeroPos3(g_Me.at);
    std::vector<NpcClaimEntry> rx; std::vector<Touch> late; std::vector<Noise> noise; { std::lock_guard<std::mutex> l(g_ClaimMu); rx.swap(g_ClaimRx); late.swap(g_TouchLate); noise.swap(g_Noise); }
    for (const Touch& t : late) NpcSyncTouched(t.actor, t.hands, t.what, t.held);
    for (const Noise& n : noise) for (auto& [key, st] : g_St) if (st.a == n.actor && st.state == kUp) { Twin::Note(st.me, n.what, ms); Settle(key, st, ms); break; }
    const bool on = g_TwinMax.load() > 0 && TwinReady();
    for (const NpcClaimEntry& e : rx) {
        ++g_Tw.claimRx; const auto s = g_St.find(e.Key); if (s == g_St.end() || !s->second.a) continue; St& st = s->second;
        Twin::Hear(st.peer, e.What, ms); st.peerDuty = e.Duty < Director::kDuties ? e.Duty : 0; st.peerDutyMs = ms; if (e.What & Twin::kHunt) { st.combatUntil = std::max(st.combatUntil, ms + 3000); g_HuntMs[1] = ms; }
        if (e.Took && g_OrdAuth.load()) {
            const Director::Reply r = Director::HostHears(st.seat, epochs[e.Key], e.Epoch, Twin::Claims(st.me, ms), e.What, ms); if (r == Director::Reply::Refused) { st.refuse = true; ++g_Tw.refused; } else if (r == Director::Reply::Granted) ++g_Tw.granted;
        }
        Settle(e.Key, st, ms);
        if (!(e.What & (Twin::kTouch | Twin::kHeld)) || !on || !g_Me.ok || g_Twin.count(e.Key) || RunsHere(e.Key, st, ms) || !MayTake(e.Key, st, ms)) continue;
        TwinTake(e.Key, st, ms, ms + Twin::kWaitMs - Twin::kQuietMs, "the other player has hold of it");
    }
    static uint64_t look = 0; const uint64_t crime = g_CrimeMs.load();
    if (ms - look >= (crime && ms - crime < 1500 ? 30u : 100u)) { look = ms;
        for (auto& [key, st] : g_St) if (st.a && st.known && st.state == kUp && ms - st.seenMs < 400) { Witness(key, st, ms); Settle(key, st, ms); }
        DownFightStep(ms); FightCensus(ms); }
    const bool wanted = Twin::Within(g_HuntMs[0], ms, Director::kWantedMs); uint8_t buf[sizeof(NpcClaimHeader) + 60 * sizeof(NpcClaimEntry)]; NpcClaimHeader h{};
    auto flush = [&] { if (!h.Count) return; std::memcpy(buf, &h, sizeof h); send(PacketType::NpcClaim, buf, sizeof h + h.Count * sizeof(NpcClaimEntry), true); h.Count = 0; };
    for (auto& [key, st] : g_St) {
        uint8_t what = st.state == kUp ? Twin::Claims(st.me, ms) : 0; if (what == Twin::kSight && !wanted) what = 0; const uint8_t duty = st.state == kUp && st.duty > Director::kTied ? st.duty : 0;
        const bool took = !g_OrdAuth.load() && st.grab.at; const auto f = g_Said.find(key); const Said was = f == g_Said.end() ? Said{} : f->second;
        if (!Twin::SendClaim(what, was.what, was.ms, ms) && !Twin::SendClaim(duty, was.duty, was.ms, ms) && !(took && !(was.took && was.epoch == st.grab.epoch))) { if (f != g_Said.end() && !what && !duty && !took) g_Said.erase(f); continue; }
        if (what || duty || took) g_Said[key] = { what, duty, took, st.grab.epoch, ms }; else g_Said.erase(key);
        NpcClaimEntry e{}; e.Key = key; e.What = what; e.Duty = duty; e.Took = took; e.Epoch = st.grab.epoch; std::memcpy(buf + sizeof h + h.Count++ * sizeof e, &e, sizeof e); ++g_Tw.claimTx; if (h.Count == 60) flush();
    }
    flush();
}
void OwnerStep(uint64_t ms, const NpcSendFn& send) {
    if (!g_OrdAuth.load()) return;
    const bool heard = g_PeerHeroMs && ms - g_PeerHeroMs <= 3000; std::vector<NpcOwnerEntry> out;
    for (auto& [key, st] : g_St) {
        if (!st.a || !st.known || st.state != kUp || ms - st.seenMs > 400) continue;
        const bool prev = PeerOwnsNpc(key), client = st.seat.side == 1; const auto r = ownerRefresh.find(key);
        const bool news = prev != client || st.refuse; if (!news && (!heard || r == ownerRefresh.end() || ms - r->second < 2000)) continue; st.refuse = false;
        SetOwner(key, client, epochs[key] + news); ownerRefresh[key] = heard ? ms : 0; if (heard) out.push_back({ key, (uint8_t)client, epochs[key] });
    }
    for (size_t i = 0; i < out.size(); i += 64) {
        NpcWalkHeader h{}; h.Kind = 1; h.Seq = ++g_WkSeq; h.Count = (uint8_t)std::min<size_t>(64, out.size() - i); uint8_t buf[sizeof h + 64 * sizeof(NpcOwnerEntry)];
        std::memcpy(buf, &h, sizeof h); std::memcpy(buf + sizeof h, out.data() + i, h.Count * sizeof(NpcOwnerEntry)); send(PacketType::NpcWalk, buf, sizeof h + h.Count * sizeof(NpcOwnerEntry), true);
    }
}
void ShotStep(uint64_t ms, const NpcSendFn& send) {
    std::vector<NpcShotPayload> tx, rx; { std::lock_guard<std::mutex> l(g_ShMu); tx.swap(g_ShTx); rx.swap(g_ShRx); }
    for (NpcShotPayload& p : tx) {
        const auto s = g_St.find(p.Actor); if (s == g_St.end() || !s->second.a || g_Twin.count(p.Actor)) continue;
        if (p.Over) { p.Seq = g_ShSent; send(PacketType::NpcShot, &p, sizeof p, true); continue; }
        p.Seq = ++g_ShSent; send(PacketType::NpcShot, &p, sizeof p, false);
        if (g_ShSent <= 40 || g_ShSent % 100 == 0) { char nm[64]; Name(s->second.a, nm, sizeof nm); FileLog("[GL-TWIN] tx shot #%u of '%s' at (%.1f %.1f %.1f)%s", g_ShSent, nm, p.Target[0], p.Target[1], p.Target[2], p.HaveTarget ? "" : " (no target)"); }
    }
    for (const NpcShotPayload& p : rx) {
        if (p.Over) { WeaponReplayNpcShot(p); continue; }
        const auto t = g_Twin.find(p.Actor); if (t == g_Twin.end()) { ++g_ShNoTwin; continue; }
        if (!GunOut(t->second.a)) { ShowGun(t->second.a, true); t->second.gunMs = ms; if (!GunOut(t->second.a)) ++g_ShNoGun; }
        if (WeaponReplayNpcShot(p) == 1) { ++g_ShFired; ++t->second.shots; }
    }
    static uint64_t log = 0; static uint32_t last = 0; const uint32_t k = g_ShSent + g_ShFired + g_ShNoTwin;
    if (ms - log > 10000 && k != last) { log = ms; last = k; FileLog("[GL-TWIN] NPC shots: sent %u, fired here %u, of an NPC that lives here %u, gun not out yet %u", g_ShSent, g_ShFired, g_ShNoTwin, g_ShNoGun); }
}
constexpr bool kWalkSync = true;
void WalkStep(uint64_t ms, const NpcSendFn& send) {
    if (!kWalkSync) return;
    static uint64_t lastTx = 0, lastLog = 0;
    DrainLoco(ms);
    float me[3] = {}; const bool haveMe = LocalHeroPos3(me);
    std::vector<std::vector<uint8_t>> rx; { std::lock_guard<std::mutex> l(g_WkMu); rx.swap(g_WkRx); }
    for (auto& buf : rx) {
        NpcWalkHeader h; std::memcpy(&h, buf.data(), sizeof h);
        if (h.Kind == 1) {
            if (g_OrdAuth || buf.size() != sizeof h + h.Count * sizeof(NpcOwnerEntry)) continue;
            for (size_t i=0; i<h.Count; ++i) {
                NpcOwnerEntry o{}; std::memcpy(&o,buf.data()+sizeof h+i*sizeof o,sizeof o);
                if (!o.Key || o.Client > 1 || (ownerSeq.count(o.Key) && !NpcPolicy::newer(h.Seq,ownerSeq[o.Key]))) continue;
                ownerSeq[o.Key] = h.Seq; g_Word[o.Key] = { o.Client, o.Epoch };
                if (const auto s = g_St.find(o.Key); s != g_St.end() && s->second.a && s->second.state == kUp && ms - s->second.seenMs < 1500) Settle(o.Key, s->second, ms); else SetOwner(o.Key,!o.Client,o.Epoch);
                if (const auto s = g_St.find(o.Key); s != g_St.end() && s->second.a) Settle(o.Key, s->second, ms);
            }
            continue;
        }
        if (h.Kind || buf.size() != sizeof h + h.Count * sizeof(NpcWalkEntry)) continue;
        PublishPeer(h.Hero);
        const size_t cnt = std::min<size_t>(h.Count, (buf.size() - sizeof h) / sizeof(NpcWalkEntry));
        for (size_t i = 0; i < cnt; ++i) {
            NpcWalkEntry e; std::memcpy(&e, buf.data() + sizeof h + i * sizeof e, sizeof e); ++g_WkRxN;
            if (!e.Key || e.Loco > 1 || !PeerOwnsNpc(e.Key)) continue;
            auto prevSeq = walkSeq.find(e.Key);
            if (!NpcPolicy::acceptWalk(epochs[e.Key],e.Epoch,prevSeq!=walkSeq.end(),prevSeq==walkSeq.end()?0:prevSeq->second,h.Seq)) continue;
            bool valid=true;
            for (int axis=0;axis<3;++axis) valid &= std::isfinite(e.Body[axis]) && std::fabs(e.Body[axis])<1.e5f && std::isfinite(e.Pos[axis]) && std::fabs(e.Pos[axis])<1.e5f;
            if (!valid) continue;
            walkSeq[e.Key] = h.Seq;
            auto it = g_Wk.find(e.Key); WalkTgt t{};
            if (it != g_Wk.end()) t = it->second; else { t.correcting = false; t.wrote = false; }
            if (e.Loco) { t.vel[0] = t.vel[1] = 0.f; t.loco = true; t.speed = e.Speed; t.mode = e.Mode; }
            else {
                t.loco = false; t.speed = 0; t.mode = 0;
                if (it != g_Wk.end() && !it->second.loco) {
                    const float dt = (float)(ms - t.ms) / 1000.f;
                    if (dt >= 0.05f && dt <= 1.5f) { const float vx = (e.Pos[0] - t.pos[0]) / dt, vy = (e.Pos[1] - t.pos[1]) / dt; t.vel[0] = t.vel[0] * 0.4f + vx * 0.6f; t.vel[1] = t.vel[1] * 0.4f + vy * 0.6f; }
                    else { t.vel[0] = t.vel[1] = 0.f; }
                    const float sp = std::sqrt(t.vel[0] * t.vel[0] + t.vel[1] * t.vel[1]); if (sp > 6.f) { t.vel[0] *= 6.f / sp; t.vel[1] *= 6.f / sp; }
                    if (sp < 0.15f) t.vel[0] = t.vel[1] = 0.f;
                }
            }
            std::memcpy(t.body,e.Body,12); std::memcpy(t.pos, e.Pos, 12); std::memcpy(t.rot, e.Rot, 16); t.ms = ms; g_Wk[e.Key] = t;
        }
    }
    if (haveMe && ms - lastTx >= 200) {
        struct Cand { uint64_t key; uint64_t age; float body[3]; float pos[3]; float rot[4]; uint32_t speed; uint32_t mode; uint8_t loco; };
        std::vector<Cand> c;
        for (auto& [key, st] : g_St) {
            if (ms - st.seenMs > 400 || WalkSkip(key, st) || ms < st.bumpUntil) { g_LocoByKey.erase(key); continue; }
            float body[3]; if (!BodyPos(st.ref, body)) continue;
            if (PeerOwnsNpc(key) || g_Twin.count(key) || g_Streamed.count(key)) continue;
            Cand cd{}; cd.key = key; std::memcpy(cd.body,body,12);
            const auto li = g_LocoByKey.find(key);
            const bool loco = li != g_LocoByKey.end() && (li->second.ms >= ms || ms - li->second.ms < 2000);
            if (loco) { std::memcpy(cd.pos, li->second.pos, 12); std::memcpy(cd.rot, li->second.face, 16); cd.speed = li->second.speed; cd.mode = li->second.mode; cd.loco = 1; }
            else { std::memcpy(cd.pos, body, 12); cd.loco = 0; if (!ReadFacing(st.ref, cd.rot)) continue; }
            const auto si = g_WkSent.find(key);
            if (si != g_WkSent.end()) {
                const float mv = Dist3(cd.pos, si->second.pos); const uint64_t a = ms - si->second.ms;
                const float eps = loco ? 1.5f : 0.12f; const uint64_t hold = loco ? 400 : 1200;
                if (si->second.loco == loco && mv < eps && a < hold) continue;
                cd.age = a + (uint64_t)(std::min(mv,1.f) * 250.f);
            } else cd.age = 100000;
            c.push_back(cd);
        }
        if (!c.empty() || ms - lastTx >= 1000) {
            lastTx = ms; std::sort(c.begin(), c.end(), [](const Cand& x, const Cand& y) { return x.age > y.age; });
            for (size_t start=0; start<kWalkMost && (start<c.size() || !start); start+=kWalkPerPacket) {
            const size_t n = std::min<size_t>(c.size()-start, kWalkPerPacket);
            uint8_t buf[sizeof(NpcWalkHeader) + kWalkPerPacket * sizeof(NpcWalkEntry)];
            NpcWalkHeader h{}; std::memcpy(h.Hero, me, 12); h.Count = (uint8_t)n; h.Seq = ++g_WkSeq; std::memcpy(buf, &h, sizeof h);
            for (size_t i = 0; i < n; ++i) { NpcWalkEntry e{}; e.Key = c[start+i].key; e.Epoch=epochs[e.Key]; std::memcpy(e.Body,c[start+i].body,12); e.Speed = c[start+i].speed; e.Mode = c[start+i].mode; e.Loco = c[start+i].loco; std::memcpy(e.Pos, c[start+i].pos, 12); std::memcpy(e.Rot, c[start+i].rot, 16); std::memcpy(buf + sizeof h + i * sizeof e, &e, sizeof e); WalkSent& s = g_WkSent[c[start+i].key]; std::memcpy(s.pos, c[start+i].pos, 12); s.ms = ms; s.loco = c[start+i].loco != 0; }
            send(PacketType::NpcWalk, buf, sizeof h + n * sizeof(NpcWalkEntry), false); ++g_WkTx;
            }
        }
    }

    for (auto it = g_Wk.begin(); it != g_Wk.end();) {
        WalkTgt& t = it->second; const uint64_t age = ms - t.ms;
        if (age > (t.loco ? 2100 : 900)) { it = g_Wk.erase(it); continue; }
        const uint64_t key = it->first; ++it;
        if (g_Twin.count(key)) continue;
        auto si = g_St.find(key); if (si == g_St.end()) continue;
        St& st = si->second; if (ms - st.seenMs > 400 || WalkSkip(key, st)) { g_Wk.erase(key); issued.erase(key); continue; }
        float cur[3]; if (!BodyPos(st.ref, cur)) continue;
        const bool peerNearer = g_PeerHeroMs && ms - g_PeerHeroMs < 2500 && haveMe && PeerOwnsNpc(key);
        if (!peerNearer || ms < st.bumpUntil || t.ms < st.bumpUntil) { t.correcting=false; continue; }
        const float drift=Dist3(cur,t.body);
        if (drift>1.f && ms-st.lastDriftLog>=3000) {
            st.lastDriftLog=ms;
            FileLog("[GL-DRIFT] key=%016llx metres=%.2f age=%llu loco=%d combat=%d",(unsigned long long)key,drift,(unsigned long long)age,(int)t.loco,(int)(ms<st.combatUntil));
        }
        if (ms<st.combatUntil && !t.loco && !(st.peer.alert>st.me.alert && drift>2.f && age<400)) {
            t.correcting=false; continue;
        }
        { std::lock_guard<std::mutex> l(g_OrdMu);
          auto lo=g_AlLocal.find(st.a);
          if (lo!=g_AlLocal.end() && ms-lo->second.ms<2000 && !NpcPolicy::combatPriority(lo->second.cls)) continue;
          auto e=g_AlEcho.find(st.a);
          if (e!=g_AlEcho.end() && e->second.ms>ms && !NpcPolicy::combatPriority(e->second.cls)) continue; }
        if (drift <= 0.75f) t.driftSince=0;
        else if (!t.driftSince) t.driftSince=ms;
        if (!NpcPolicy::correctDrift(t.correcting,drift,ms-t.driftSince)) {
            t.correcting=false; st.remoteMoveUntil=0; continue;
        }
        if (t.loco) {
            const float dhL = Dist3(cur, t.pos);
            if (dhL < 0.9f) continue;
            auto iuL = issued.find(key);
            if (iuL != issued.end() && iuL->second.loco && ms - iuL->second.ms < 1500 && Dist3(iuL->second.pos, t.pos) < 1.5f) continue;

            const auto ff = failAt.find(key);
            if (ff == failAt.end() || ms - ff->second >= 1500) {
                void* anim = ActorAnim(st.a);
                if (anim && NpcCallLocomotion(anim, t.pos, t.speed, t.mode, t.rot)) {
                    WalkSent s{}; std::memcpy(s.pos, t.pos, 12); s.ms = ms; s.loco = true; issued[key] = s; failAt.erase(key); ++g_WkLoco; st.remoteMoveUntil = ms + 1500; SetRemoteTarget(st, t.pos); t.correcting = true;
                    if (g_WkLoco <= 20 || (g_WkLoco & 31) == 0) { char nm[64]; Name(st.a, nm, sizeof nm); FileLog("[GL-WALK] locomotion '%s': waypoint (%.1f %.1f %.1f) %.1f m off, speed %u -> submitted", nm, t.pos[0], t.pos[1], t.pos[2], dhL, t.speed); }
                    continue;
                }
                failAt[key] = ms; ++g_WkLocoFail;
                if (g_WkLocoFail <= 8) FileLog("[GL-WALK] locomotion submit failed for waypoint (%.1f %.1f %.1f); using MoveTo", t.pos[0], t.pos[1], t.pos[2]);
            }
        }
        const float ex = std::min<float>((float)age, 250.f) / 1000.f;
        const float tg[3] = { t.pos[0] + t.vel[0] * ex, t.pos[1] + t.vel[1] * ex, t.pos[2] };
        const float dh = Dist3(cur, tg);
        if (dh < 0.45f) { t.correcting = false; continue; }
        auto iu = issued.find(key);
        if (iu != issued.end() && (ms - iu->second.ms < 550 || (ms - iu->second.ms < 1800 && Dist3(iu->second.pos, tg) < 0.8f))) continue;
        void* rec = nullptr; uint16_t idx = 0; float dist = 0;
        void* member = PlaceMember(st.a);
        if (!member) {
            void* anim = ActorAnim(st.a);
            if (anim && NpcCallLocomotion(anim, tg, t.loco ? t.speed : 1, t.loco ? t.mode : 1, t.rot)) { st.remoteMoveUntil = ms + 1500; SetRemoteTarget(st, tg); WalkSent s{}; std::memcpy(s.pos, tg, 12); s.ms = ms; issued[key] = s; ++g_WkLoco; t.correcting = true; }
            else ++g_WkLocoFail;
            continue;
        }
        if (!FindRecordSeh(tg, &rec, &idx, &dist) || dist > 12.0f) { ++g_WkReverts; continue; }
        void* order = BuildWalkOrder(tg, rec, idx); if (!order) continue;
        const bool ok = NpcCallSetOrder(member, order, 0); ReleaseOrder(order);
        if (ok) { st.remoteMoveUntil=ms+450; SetRemoteTarget(st, tg); WalkSent s{}; std::memcpy(s.pos, tg, 12); s.ms = ms; issued[key] = s; ++g_WkEased; t.correcting = true;
            if (g_WkEased <= 20 || (g_WkEased & 31) == 0) { char nm[64]; Name(st.a, nm, sizeof nm); FileLog("[GL-WALK] MoveTo '%s': %.1f m off -> record idx 0x%X (%.1f m) SetOrder ok", nm, dh, idx, dist); } }
        else { ++g_WkSnaps; if (g_WkSnaps <= 8) FileLog("[GL-WALK] MoveTo SetOrder FAULT"); }
    }
    if (ms - lastLog > 30000) { lastLog = ms; FileLog("[GL-WALK] stats: tx batches %u, rx entries %u, tracked %zu, snaps %u, eased steps %u, reverted writes %u, loco noted %u resolved %u rejected %u submitted %u submit-fail %u, native walks refused %u (remote walk run natively %u, native insisted %u), peer hero %s", g_WkTx, g_WkRxN, g_Wk.size(), g_WkSnaps, g_WkEased, g_WkReverts, g_LocoSeen, g_LocoResolved, g_LocoBad, g_WkLoco, g_WkLocoFail, g_LocoYield, g_LocoOwnWalk, g_LocoInsist, g_PeerHeroMs && ms - g_PeerHeroMs < 3000 ? "known" : "unknown"); }
}

void PublishPeer(const float p[3]) {
    if (!p || !std::isfinite(p[0]) || !std::isfinite(p[1]) || !std::isfinite(p[2])) return;
    if (std::fabs(p[0]) > 1.0e6f || std::fabs(p[1]) > 1.0e6f || std::fabs(p[2]) > 1.0e6f) return;
    const uint32_t g = g_GhostGen.load(std::memory_order_relaxed);
    g_GhostGen.store(g + 1, std::memory_order_release);
    g_PeerHero[0] = p[0]; g_PeerHero[1] = p[1]; g_PeerHero[2] = p[2];
    g_PeerHeroMs = GetTickCount64();
    g_GhostGen.store(g + 2, std::memory_order_release);
}
bool ReadPeer(float o[3]) {
    for (int n = 0; n < 4; ++n) {
        const uint32_t a = g_GhostGen.load(std::memory_order_acquire);
        if (a & 1) continue;
        const uint64_t ms = g_PeerHeroMs;
        o[0] = g_PeerHero[0]; o[1] = g_PeerHero[1]; o[2] = g_PeerHero[2];
        if (g_GhostGen.load(std::memory_order_acquire) != a) continue;
        if (!a || !ms || GetTickCount64() - ms > 2500) return false;
        return std::isfinite(o[0]) && std::isfinite(o[1]) && std::isfinite(o[2]);
    }
    return false;
}
std::atomic<uint32_t> g_DistShrink{0};
thread_local int g_InActorDist = 0;
using ActorDistFn = void(*)(void*, void*, uint8_t*, int);
ActorDistFn o_ActorDist = nullptr;
void ApplyPeerDistance(void* grid, uint8_t* rec) {
    __try {
        float peer[3];
        if (!ReadPeer(peer) || !grid || !rec) return;
        const intptr_t span = rec - (uint8_t*)grid;
        if (span < 0x120 || (span % 0x90) != 0) return;
        const int index = (int)(span / 0x90) - 2;
        if (index < 0 || index > 499) return;
        const float x = *(float*)(rec + 0x50), y = *(float*)(rec + 0x54), z = *(float*)(rec + 0x58);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return;
        if (std::fabs(x) > 1.0e6f || std::fabs(y) > 1.0e6f || std::fabs(z) > 1.0e6f) return;
        const float dx = x - peer[0], dy = y - peer[1], dz = z - peer[2];
        const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
        const float cur = *(float*)(rec + 0x28);
        if (std::isfinite(cur) && d >= cur) return;
        *(float*)(rec + 0x28) = d;
        const uint32_t n = g_DistShrink.fetch_add(1, std::memory_order_relaxed);
        if (n == 0) FileLog("[GL-NPC] actor distance now uses the nearer player (first %.1f m)", d);
        constexpr float kClose = 10.f;
        if ((!std::isfinite(cur) || cur > kClose) && d <= kClose) {
            uint8_t* base = ExeBase();
            if (std::memcmp(base + 0x33d410_rva, "\x40\x53\x57\x48\x83\xec\x38", 7) != 0) return;
            uint16_t ix = (uint16_t)index;
            using PushFn = void(*)(void*, const uint16_t*);
            ((PushFn)(base + 0x33d410_rva))((uint8_t*)grid + 0x30e60, &ix);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void H_ActorDist(void* grid, void* listener, uint8_t* rec, int idx) {
    (void)listener; (void)idx;
    if (o_ActorDist) o_ActorDist(grid, listener, rec, idx);
    if (g_InActorDist) return;
    g_InActorDist = 1;
    ApplyPeerDistance(grid, rec);
    g_InActorDist = 0;
}
void InstallActorDistance() {
    static bool tried = false;
    if (tried) return;
    tried = true;
    uint8_t* site = ExeBase() + 0x44dad0_rva;
    const uint8_t exp[5] = { 0x48, 0x89, 0x5c, 0x24, 0x08 };
    bool ok = false;
    __try { ok = std::memcmp(site, exp, 5) == 0; } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) { FileLog("[GL-NPC] actor distance site mismatch"); return; }
    uint8_t* page = BlameAlloc(site);
    if (!page) { FileLog("[GL-NPC] actor distance: no executable page near the function"); return; }
    const uint8_t jmpq[] = { 0xFF, 0x25, 0x00, 0x00, 0x00, 0x00 };
    const uint64_t hook = (uint64_t)&H_ActorDist;
    uint8_t* p = EmitBytes(page, jmpq, sizeof jmpq);
    p = EmitBytes(p, &hook, 8);
    uint8_t* tr = page + 32;
    tr = EmitBytes(tr, exp, 5);
    tr = EmitBytes(tr, jmpq, sizeof jmpq);
    const uint64_t back = (uint64_t)(site + 5);
    EmitBytes(tr, &back, 8);
    o_ActorDist = (ActorDistFn)(page + 32);
    FlushInstructionCache(GetCurrentProcess(), page, 64);
    if (!PatchRel32(site, 5, page)) { o_ActorDist = nullptr; FileLog("[GL-NPC] actor distance hook out of range"); return; }
    FileLog("[GL-NPC] actor distance uses the nearer of the two players");
}

std::atomic<uint32_t> g_DetailExtra{0};
static_assert(sizeof(g_PeerLive) == 1, "the detail stub reads one byte");

int WriteCapStub(uint8_t* d, uint64_t peer, uint64_t distBase, uint64_t extra, uint64_t goBody, uint64_t goDone) {
    int n = 0;
    int toBody = -1, toDone[6], nd = 0;
    auto u8 = [&](uint8_t v) { d[n++] = v; };
    auto u32 = [&](uint32_t v) { std::memcpy(d + n, &v, 4); n += 4; };
    auto u64 = [&](uint64_t v) { std::memcpy(d + n, &v, 8); n += 8; };
    auto jcc = [&](uint8_t op, bool body) { u8(op); if (body) toBody = n; else toDone[nd++] = n; u8(0); };
    auto abs = [&](uint64_t t) { u8(0xFF); u8(0x25); u32(0); u64(t); };
    u8(0x83); u8(0xFB); u8(0x14); jcc(0x72, true);
    u8(0x48); u8(0xB8); u64(peer);
    u8(0x80); u8(0x38); u8(0x00); jcc(0x74, false);
    u8(0x83); u8(0xFB); u8(0x60); jcc(0x73, false);
    u8(0x8B); u8(0xCB);
    u8(0x48); u8(0xC1); u8(0xE1); u8(0x04);
    const uint8_t load[] = { 0x48, 0x8B, 0x8C, 0x0E, 0x30, 0xED, 0x00, 0x00 };
    std::memcpy(d + n, load, 8); n += 8;
    u8(0x48); u8(0x85); u8(0xC9); jcc(0x74, false);
    const uint8_t idx[] = { 0x48, 0x63, 0x81, 0x9C, 0x11, 0x00, 0x00 };
    std::memcpy(d + n, idx, 7); n += 7;
    u8(0x3D); u32(499); jcc(0x77, false);
    u8(0x48); u8(0x8D); u8(0x0C); u8(0xC0);
    u8(0x48); u8(0xC1); u8(0xE1); u8(0x04);
    u8(0x49); u8(0xBB); u64(distBase);
    const uint8_t movss[] = { 0xF3, 0x41, 0x0F, 0x10, 0x04, 0x0B };
    std::memcpy(d + n, movss, 6); n += 6;
    u8(0xB8); u32(0x42200000u);
    const uint8_t movd[] = { 0x66, 0x0F, 0x6E, 0xC8 };
    std::memcpy(d + n, movd, 4); n += 4;
    u8(0x0F); u8(0x2E); u8(0xC1);
    jcc(0x7A, false); jcc(0x77, false);
    u8(0x49); u8(0xBA); u64(extra);
    const uint8_t inc[] = { 0xF0, 0x41, 0xFF, 0x02 };
    std::memcpy(d + n, inc, 4); n += 4;
    const int bodyAt = n; abs(goBody);
    const int doneAt = n; abs(goDone);
    auto fix = [&](int at, int target) {
        const int rel = target - (at + 1);
        if (rel < -128 || rel > 127) n = -1;
        else d[at] = (uint8_t)rel;
    };
    fix(toBody, bodyAt);
    for (int i = 0; i < nd && n > 0; ++i) fix(toDone[i], doneAt);
    return n;
}
int WriteGateStub(uint8_t* d, uint64_t peer, uint64_t back) {
    int n = 0;
    int toOrig = -1, toNear = -1;
    auto u8 = [&](uint8_t v) { d[n++] = v; };
    auto u32 = [&](uint32_t v) { std::memcpy(d + n, &v, 4); n += 4; };
    auto u64 = [&](uint64_t v) { std::memcpy(d + n, &v, 8); n += 8; };
    auto abs = [&](uint64_t t) { u8(0xFF); u8(0x25); u32(0); u64(t); };
    u8(0x49); u8(0xBA); u64(peer);
    u8(0x41); u8(0x80); u8(0x3A); u8(0x00);
    u8(0x74); toOrig = n; u8(0);
    const uint8_t ae44[] = { 0x0F, 0x2F, 0x84, 0xC1, 0x44, 0x01, 0x00, 0x00 };
    std::memcpy(d + n, ae44, 8); n += 8;
    u8(0x73); toNear = n; u8(0);
    const uint8_t ae48[] = { 0x0F, 0x2F, 0x84, 0xC1, 0x48, 0x01, 0x00, 0x00 };
    std::memcpy(d + n, ae48, 8); n += 8;
    abs(back);
    const int nearAt = n;
    u8(0x39); u8(0xC0);
    abs(back);
    const int origAt = n;
    std::memcpy(d + n, ae44, 8); n += 8;
    abs(back);
    const int relO = origAt - (toOrig + 1), relN = nearAt - (toNear + 1);
    if (relO < -128 || relO > 127 || relN < -128 || relN > 127) return -1;
    d[toOrig] = (uint8_t)relO;
    d[toNear] = (uint8_t)relN;
    return n;
}
using TurnFn = void(*)(uint8_t*, const int* const*, uint8_t); TurnFn o_Turn = nullptr;
constexpr size_t kTurnRec = 0x38, kTurnFlags = 0x60, kTurnWaits = 0x68; constexpr uint8_t kTurnOwn = 0x1c, kTurnAlways = 0x10, kTurnDrawn = 2;
void H_Turn(uint8_t* bodies, const int* const* list, uint8_t all) {
    int mine[500], n = 0; uint32_t waited = 0;
    __try {
        for (const int* i = list[0]; i != list[1] && n < 500; ++i) {
            if (*i < 0 || *i >= 500 || !g_EveryFrame[*i].load(std::memory_order_relaxed)) continue;
            uint8_t* r = bodies + (size_t)*i * kTurnRec; if (r[kTurnFlags] & kTurnOwn) continue;
            r[kTurnFlags] |= kTurnAlways; mine[n++] = *i; waited = std::max(waited, *(const uint32_t*)(r + kTurnWaits));
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; }
    o_Turn(bodies, list, all);
    __try { for (int k = 0; k < n; ++k) bodies[(size_t)mine[k] * kTurnRec + kTurnFlags] &= (uint8_t)~kTurnAlways; } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Tw.fault; }
    if (n) { g_TurnFrames.fetch_add(1, std::memory_order_relaxed); g_TurnAdded.fetch_add((uint32_t)n, std::memory_order_relaxed); if (waited > g_TurnWaited.load(std::memory_order_relaxed)) g_TurnWaited = waited; }
}
void InstallTurns() {
    static bool tried = false; if (tried) return; tried = true;
    static const uint8_t want[] = { 0x48,0x8b,0xc4,0x48,0x89,0x58,0x18,0x56,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0x30,0x08,0x00,0x00 };
    o_Turn = (TurnFn)InstallNearHook(0x43af00_rva, want, (int)sizeof want, (void*)&H_Turn);
    FileLog("[GL-TURN] people the other player sees move in every frame here: %s", o_Turn ? "ready" : "OFF (other bytes than expected)");
}
void InstallActorDetail() {
    static bool tried = false;
    if (tried) return;
    tried = true;
    uint8_t* base = ExeBase();
    uint8_t* cap = base + 0x16de30_rva;
    uint8_t* gate = base + 0xcd043_rva;
    const uint8_t capExp[5] = { 0x83, 0xFB, 0x14, 0x73, 0x23 };
    const uint8_t gateExp[8] = { 0x0F, 0x2F, 0x84, 0xC1, 0x44, 0x01, 0x00, 0x00 };
    bool ok = false;
    __try { ok = std::memcmp(cap, capExp, 5) == 0 && std::memcmp(gate, gateExp, 8) == 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (!ok) { FileLog("[GL-NPC] actor detail sites mismatch"); return; }
    uint8_t* page = BlameAlloc(gate);
    if (!page) { FileLog("[GL-NPC] actor detail: no executable page near the check"); return; }
    const uint64_t peer = (uint64_t)&g_PeerLive;
    const int capN = WriteCapStub(page, peer, (uint64_t)(base + 0x30a6908_rva), (uint64_t)&g_DetailExtra, (uint64_t)(cap + 5), (uint64_t)(base + 0x16de58_rva));
    const int gateN = WriteGateStub(page + 160, peer, (uint64_t)(gate + 8));
    if (capN < 0 || gateN < 0 || capN > 160 || gateN > 96) { FileLog("[GL-NPC] actor detail stub too large"); return; }
    const intptr_t capRel = (intptr_t)page - (intptr_t)(cap + 5);
    const intptr_t gateRel = (intptr_t)(page + 160) - (intptr_t)(gate + 5);
    if (capRel > 0x7fffffffLL || capRel < -0x80000000LL || gateRel > 0x7fffffffLL || gateRel < -0x80000000LL) {
        FileLog("[GL-NPC] actor detail hook out of range"); return;
    }
    FlushInstructionCache(GetCurrentProcess(), page, 256);
    const bool pc = PatchRel32(cap, 5, page);
    const bool pg = PatchRel32(gate, 8, page + 160);
    if (!pc || !pg) FileLog("[GL-NPC] actor detail hook out of range (cap %d gate %d)", (int)pc, (int)pg);
    else FileLog("[GL-NPC] actor detail tick includes NPCs within 40 m of either player");
}
}
bool OrderRecordPos(void* order, float out[3]) {
    if (!order) return false;
    __try {
        const uint8_t* rec = *(const uint8_t**)((uint8_t*)order + 0x40);
        if (!rec) return false;
        const float x = *(const float*)(rec + 0x10), y = *(const float*)(rec + 0x14), z = *(const float*)(rec + 0x18);
        if (!std::isfinite(x) || !std::isfinite(y) || !std::isfinite(z)) return false;
        if (std::fabs(x) > 1.0e5f || std::fabs(y) > 1.0e5f || std::fabs(z) > 1.0e5f) return false;
        out[0] = x; out[1] = y; out[2] = z;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool NpcSyncYieldOrder(void* member, void* order) {
    const int cls = member && order ? AlertClass(order) : 0; if (cls != 5 && !Guard::Reaction(cls)) return false;
    void* actor = nullptr;
    __try { actor = *(void**)((uint8_t*)member + 0x88); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (!actor || !g_PeerLive.load()) return false;
    const uint64_t now = GetTickCount64();
    for (const auto& kv : g_St) {
        const St& st = kv.second;
        if (st.a != actor) continue;
        if (cls != 5) { if (now >= st.followUntil || RunsHere(kv.first, st, now)) return false; ++g_OrdYield; return true; }
        if (now >= st.remoteMoveUntil || now < st.bumpUntil || !PeerOwnsNpc(kv.first)) return false;
        ++g_OrdYield;
        return true;
    }
    return false;
}
bool NpcSyncOwnsLocomotion(void* anim, const void* req, uintptr_t retAddr) {
    if (!anim) return true;
    for (auto& kv : g_St) {
        St& st = kv.second;
        if (!st.a || ActorAnim(st.a) != anim) continue;
        if (!PeerOwnsNpc(kv.first)) return true;
        const uint64_t now = GetTickCount64();
        if (now >= st.remoteMoveUntil || now < st.bumpUntil) return true;
        float pos[3], face[4]; uint32_t speed = 0, mode = 0;
        if (st.remoteTgtSet && ReadLocoSeh(req, pos, face, speed, mode) && Dist3(pos, st.remoteTgt) < 2.0f) { ++g_LocoOwnWalk; return true; }
        char nm[64] = "?";
        if (st.locoRefused) {
            st.remoteMoveUntil = 0; st.locoRefused = false; ++g_LocoInsist;
            if (g_LocoInsist <= 12 || (g_LocoInsist & 63) == 0) { Name(st.a, nm, sizeof nm); FileLog("[GL-WALK] '%s' submitted its own walk again (caller exe+0x%llX): its walk wins, remote walk dropped (%u so far)", nm, (unsigned long long)(retAddr - (uintptr_t)ExeBase()), g_LocoInsist); }
            return true;
        }
        st.locoRefused = true; ++g_LocoYield;
        if (g_LocoYield <= 12 || (g_LocoYield & 63) == 0) { Name(st.a, nm, sizeof nm); FileLog("[GL-WALK] '%s' own walk refused once (caller exe+0x%llX): the other copy's walk is running (%u so far)", nm, (unsigned long long)(retAddr - (uintptr_t)ExeBase()), g_LocoYield); }
        return false;
    }
    return true;
}
void NpcSyncNoteLocomotion(void* anim, const void* req) {
    if (!anim || !req) return;
    float pos[3], face[4]; uint32_t speed = 0, mode = 0;
    if (!ReadLocoSeh(req, pos, face, speed, mode)) {
        if (++g_LocoBad <= 6) FileLog("[GL-WALK] locomotion request had no world waypoint (rejected %u)", g_LocoBad);
        return;
    }
    LocoCap c; c.anim = anim; std::memcpy(c.pos, pos, 12); std::memcpy(c.face, face, 16); c.speed = speed; c.mode = mode; c.ms = GetTickCount64();
    ++g_LocoSeen;
    std::lock_guard<std::mutex> l(g_LocoMu);
    auto it = g_LocoByAnim.find(anim);
    if (it != g_LocoByAnim.end()) it->second = c;
    else if (g_LocoByAnim.size() < 400) g_LocoByAnim.emplace(anim, c);
}
void NpcSyncSetShown(int n) { g_TwinMax = std::clamp(n, 0, Twin::kMaxSent); }
bool NpcSyncShownSlot(const void* actor) { __try { const int32_t s = *(const int32_t*)((const uint8_t*)actor + 0x119c); return s >= 0 && s < 500 && g_ShownSlot[s]; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool NpcSyncIconQuiet(const void* actor) { __try { const int32_t s = *(const int32_t*)((const uint8_t*)actor + 0x119c); return s >= 0 && s < 500 && g_IconQuiet[s]; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool NpcSyncPeerCaused(const void* actor) {
    if (!actor) return false; const uint64_t ms = GetTickCount64();
    for (const auto& s : g_PeerBlame) if (s.a == actor && ms - s.ms < 10000) return true;
    if (GetCurrentThreadId() != g_TickThread) return false;
    for (const auto& [key, st] : g_St) if (st.a == actor) return (st.reactRxMs && ms - st.reactRxMs < 6000) || g_SeqHeld.count(key) || g_CCHeld.count(key);
    return false;
}
bool NpcSyncShown(const void* actor) { for (const auto& kv : g_Twin) if (kv.second.a == actor) return true; return false; }
void NpcSyncLeavingCloset() { g_ClLeaving = true; }
uint64_t NpcSyncOwnActionMs() { const uint64_t a = g_CrimeMs.load(), b = g_ThrowMs.load(); return a > b ? a : b; }
void NpcSyncLocalCrime() { g_CrimeMs = GetTickCount64(); }
void NpcSyncLocalThrow() { g_ThrowMs = GetTickCount64(); }
void NpcSyncPeerDowned(bool down) { g_PeerDown = down; }
void NpcSyncTouched(void* actor, bool hands, const char* what, bool held) {
    if (hands) { NpcSyncLocalCrime(); g_HitUntil = GetTickCount64() + 700; }
    if (!actor || !g_PeerLive.load()) return;
    if (GetCurrentThreadId() != g_TickThread.load()) {
        { std::lock_guard<std::mutex> l(g_ClaimMu); if (g_TouchLate.size() < 32) g_TouchLate.push_back({ actor, hands, held, what }); }
        static std::atomic<uint32_t> n{0}; if (n++ < 5) FileLog("[GL-TWIN] %s: not on the game's main thread, handled a frame later", what); return;
    }
    const uint64_t ms = GetTickCount64();
    for (auto& [key, st] : g_St) {
        if (st.a != actor) continue; if (st.state != kUp) return;
        if (!hands && st.bumpedUntil > ms + 3000) return;
        Twin::Note(st.me, held ? Twin::kTouch | Twin::kHeld : hands ? Twin::kTouch : Twin::kLook, ms); st.bumpUntil = ms + 1800; if (!hands) st.bumpedUntil = ms + 4000;
        Settle(key, st, ms);
        const bool shot = !std::strcmp(what, "hit in this game"); st.mixedMs = ms; if (shot) TraceFall(key, st, ms, what, false, NpcPoseWeight(key) > 0.f);
        if (Director::Wakes(RunsHere(key, st, ms), hands, held, shot)) TwinEnd(key, what, true, Twin::kCoolMs);
        else if (shot && g_Twin.count(key)) { static uint32_t k = 0; if (k++ < 60) { char nm[64]; Name(st.a, nm, sizeof nm); FileLog("[GL-TWIN] '%s' was hit here while the other player has them: they stay with the other game", nm); } }
        static uint32_t n = 0; if (n++ < 60) { char nm[64]; Name(st.a, nm, sizeof nm); FileLog("[GL-TWIN] '%s': %s", nm, what); }
        return;
    }
}
void NpcSyncOnClaim(const uint8_t* body, size_t len) {
    NpcClaimHeader h; if (!body || len < sizeof h) return; std::memcpy(&h, body, sizeof h); if (len != sizeof h + h.Count * sizeof(NpcClaimEntry)) return;
    std::lock_guard<std::mutex> l(g_ClaimMu);
    for (size_t i = 0; i < h.Count && g_ClaimRx.size() < 1024; ++i) { NpcClaimEntry e; std::memcpy(&e, body + sizeof h + i * sizeof e, sizeof e); if (e.Key) g_ClaimRx.push_back(e); }
}
bool NpcSyncRunsNearby(const float at[3], float radius) {
    const uint64_t ms = GetTickCount64();
    for (auto& [key, st] : g_St) { float p[3]; if (st.a && st.state == kUp && ms - st.seenMs < 600 && !g_Twin.count(key) && BodyPos(st.ref, p) && Dist3(p, at) < radius && RunsHere(key, st, ms)) return true; }
    return false;
}
void NpcSyncNoteGhost(const float pos[3]) { PublishPeer(pos); }
namespace {
std::mutex g_TenMu;
struct TenEv { void* actor; int tension; };
struct TenRx { uint64_t key; int tension; };
std::vector<TenEv> g_TenTx;
std::vector<TenRx> g_TenRx;
std::unordered_map<void*, std::pair<int, uint64_t>> g_TenQueued;
std::unordered_map<uint64_t, std::pair<int, uint64_t>> g_TenHold;
uint32_t g_TenSeq = 0, g_TenSentN = 0, g_TenRxN = 0, g_TenDrop = 0;
const char* TensionName(int t) {
    static const char* n[] = { "Undefined", "Ambient", "Agitated", "Searching", "AlertedLow", "AlertedHigh", "Hunting", "Arrest", "Combat" };
    return (t >= 0 && t <= 8) ? n[t] : "?";
}
bool ApplyTensionSeh(void* actor, int tension) {
    if (!actor || tension < 0 || tension > 8) return false;
    __try {
        uint8_t* iface = (uint8_t*)actor + 0x2e8;
        void** vt = *(void***)iface; if (!vt) return false;
        using GetFn = void*(*)(void*);
        void* kn = ((GetFn)vt[0x14])(iface); if (!kn) return false;
        auto* hook = Hooks::ZKnowledge_SetGameTension;
        if (!hook) return false;
        hook->CallOriginal(static_cast<ZKnowledge*>(kn), static_cast<EGameTension>(tension));
        return *reinterpret_cast<volatile int*>(static_cast<uint8_t*>(kn) + 0x90) == tension;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void TensionStep(uint64_t ms, const NpcSendFn& send) {
    std::vector<TenEv> tx; std::vector<TenRx> rx;
    { std::lock_guard<std::mutex> l(g_TenMu); tx.swap(g_TenTx); rx.swap(g_TenRx); }
    for (const TenEv& e : tx) {
        uint64_t key = 0; for (const auto& kv : g_St) if (kv.second.a == e.actor) { key = kv.first; break; }
        if (!key) continue;
        auto& actor=g_St.at(key);
        if (e.tension >= 4 && RunsHere(key, actor, ms)) Twin::Note(actor.me, Twin::kAlert, ms);
        if (!Guard::SendTension(e.tension, e.tension >= 4 ? !RunsHere(key, actor, ms) : PeerOwnsNpc(key))) continue;
        if (e.tension>=4) { actor.combatUntil=ms+6500; actor.remoteMoveUntil=0; }
        else if (e.tension<=1 && ms<actor.combatUntil && !RunsHere(key, actor, ms)) continue;
        NpcTensionPayload p{}; p.Key = key; p.Tension = e.tension; p.Seq = ++g_TenSeq;
        send(PacketType::NpcTension, &p, sizeof p, true); ++g_TenSentN;
        if (g_TenSentN <= 24 || (g_TenSentN & 31) == 0) { char nm[64] = "?"; auto s = g_St.find(key); if (s != g_St.end() && s->second.a) Name(s->second.a, nm, sizeof nm);
            FileLog("[GL-ALERT] tx tension '%s' %s (sent %u)", nm, TensionName(e.tension), g_TenSentN); }
    }
    for (const TenRx& e : rx) {
        auto it = g_St.find(e.key); if (it == g_St.end() || !it->second.a || ms - it->second.seenMs > 1500) continue;
        auto& actor=it->second;
        if (e.tension>=4) { actor.peer.alert=ms; actor.combatUntil=ms+6500; actor.remoteMoveUntil=0; }
        else if (e.tension<=1 && ms<actor.combatUntil && RunsHere(e.key, actor, ms)) continue;
        if (!(e.tension >= 4 ? !RunsHere(e.key, actor, ms) : PeerOwnsNpc(e.key))) continue;
        const int shown = Guard::ShownTension(e.tension);
        if (!ApplyTensionSeh(it->second.a, shown)) { if (g_TenRxN < 8) FileLog("[GL-ALERT] rx tension %s: knowledge call failed", TensionName(e.tension)); continue; }
        { std::lock_guard<std::mutex> l(g_TenMu); g_TenHold[e.key] = { shown, ms }; }
        ++g_TenRxN;
        if (g_TenRxN <= 24 || (g_TenRxN & 31) == 0) { char nm[64]; Name(it->second.a, nm, sizeof nm); FileLog("[GL-ALERT] rx tension '%s' %s (applied %u)", nm, TensionName(e.tension), g_TenRxN); }
    }
}
}
namespace {
void LoudStep(uint64_t ms) {
    static void* told = nullptr; static uint32_t how = 0, n = 0; static uint64_t since = 0, at = 0; if (ms - at < 250) return; at = ms;
    void* who = nullptr; uint32_t h = 0;
    if (!HudLoudest(who, h)) { if (told && n < 300) FileLog("[GL-HUD] this player's status is calm again after %.1f s", (ms - since) / 1000.0); told = nullptr; return; }
    if (who == told && h == how) return;
    if (!told) since = ms;
    told = who; how = h; if (n++ > 300) return;
    for (auto& [key, st] : g_St) if (st.a == who) {
        char nm[64]; Name(st.a, nm, sizeof nm); float p[3], me[3]; const float d = BodyPos(st.ref, p) && LocalHeroPos3(me) ? Dist3(p, me) : -1.f;
        FileLog("[GL-HUD] this player's status is %s because of '%s' (%s, %.0f m away, situation %d, AI %s)", h == 8 ? "combat" : "arrest", nm, IsGuard(st.a) ? "guard" : "no guard", d, SituationOf(st.a), AiMode(st.a) == 1 ? "paused" : "on"); return;
    }
}
}
void NpcTensionClear() { std::lock_guard<std::mutex> l(g_TenMu); g_TenTx.clear(); g_TenRx.clear(); g_TenQueued.clear(); g_TenHold.clear(); }
namespace {
std::mutex g_RootMu;
struct RootTx { void* actor; float m[16]; };
struct RootRx { uint64_t key; uint32_t seq; float m[16]; };
std::vector<RootTx> g_RootTx;
std::vector<RootRx> g_RootRx;
uint32_t g_RootSeq = 0, g_RootSent = 0, g_RootApplied = 0;
bool WriteDumpRoot(void* seq, const float* m) { __try { std::memcpy((uint8_t*)seq + 0x60, m, 64); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void DumpRootStep(uint64_t ms, const NpcSendFn& send) {
    (void)ms;
    std::vector<RootTx> tx; std::vector<RootRx> rx;
    { std::lock_guard<std::mutex> l(g_RootMu); tx.swap(g_RootTx); rx.swap(g_RootRx); }
    for (const RootTx& e : tx) {
        uint64_t key = 0; for (const auto& kv : g_St) if (kv.second.a == e.actor) { key = kv.first; break; }
        if (!key) continue;
        NpcDumpRootPayload p{}; p.Key = key; p.Seq = ++g_RootSeq; std::memcpy(p.Root, e.m, 64);
        send(PacketType::NpcDumpRoot, &p, sizeof p, false); ++g_RootSent;
        if (g_RootSent <= 8 || (g_RootSent % 45) == 0) FileLog("[GL-NPC] tx dump root (%.2f,%.2f,%.2f) frame %u", p.Root[12], p.Root[13], p.Root[14], g_RootSent);
    }
    for (const RootRx& e : rx) {
        auto it = g_St.find(e.key); if (it == g_St.end() || !it->second.dumpSeq) continue;
        St& st = it->second;
        if (st.haveRoot && !NpcPolicy::newer(e.seq, st.rootSeq)) continue;
        if (!WriteDumpRoot(st.dumpSeq, e.m)) continue;
        st.haveRoot = true; st.rootSeq = e.seq;
        ++it->second.dumpRootN; ++g_RootApplied;
        if (g_RootApplied <= 8 || (g_RootApplied % 45) == 0) FileLog("[GL-NPC] rx dump root (%.2f,%.2f,%.2f) applied to the clip", e.m[12], e.m[13], e.m[14]);
    }
}
}
void NpcDumpRootClear() { std::lock_guard<std::mutex> l(g_RootMu); g_RootTx.clear(); g_RootRx.clear(); }
void NpcSyncOnDumpRoot(const uint8_t* body, size_t len) {
    if (!body || len < sizeof(NpcDumpRootPayload)) return;
    NpcDumpRootPayload p; std::memcpy(&p, body, sizeof p);
    if (!p.Key) return;
    for (float v : p.Root) if (!std::isfinite(v) || std::fabs(v) > 1.0e6f) return;
    std::lock_guard<std::mutex> l(g_RootMu);
    if (g_RootRx.size() >= 64) return;
    RootRx e; e.key = p.Key; e.seq = p.Seq; std::memcpy(e.m, p.Root, 64); g_RootRx.push_back(e);
}
void NpcSyncNoteDumpRoot(void* actor, const float* root) {
    if (!actor || !root) return;
    for (int i = 0; i < 16; ++i) if (!std::isfinite(root[i]) || std::fabs(root[i]) > 1.0e6f) return;
    std::lock_guard<std::mutex> l(g_RootMu);
    for (RootTx& e : g_RootTx) if (e.actor == actor) { std::memcpy(e.m, root, 64); return; }
    if (g_RootTx.size() < 8) { RootTx e; e.actor = actor; std::memcpy(e.m, root, 64); g_RootTx.push_back(e); }
}
void* LocalHeroObj() { return HeroCtl(); }
bool LocalHeroWorldPos(float out[3]) { return LocalHeroPos3(out); }
void NpcSyncQueueShot(const NpcShotPayload& p) { std::lock_guard<std::mutex> l(g_ShMu); if (g_ShTx.size() < 64) g_ShTx.push_back(p); }
void NpcSyncOnShot(const uint8_t* body, size_t len) { if (len < sizeof(NpcShotPayload)) return; NpcShotPayload p; std::memcpy(&p, body, sizeof p); std::lock_guard<std::mutex> l(g_ShMu); if (g_ShRx.size() < 64) g_ShRx.push_back(p); }
void NpcSyncOnTension(const uint8_t* body, size_t len) {
    if (!body || len < sizeof(NpcTensionPayload)) return;
    NpcTensionPayload p; std::memcpy(&p, body, sizeof p);
    if (p.Tension < 0 || p.Tension > 8 || !p.Key) return;
    std::lock_guard<std::mutex> l(g_TenMu); if (g_TenRx.size() < 128) g_TenRx.push_back({ p.Key, p.Tension });
}
bool NpcSyncNoteTension(void* actor, int tension) {
    if (!actor || tension < 0 || tension > 8) return true;
    const uint64_t ms = GetTickCount64();
    float peer[3], me[3];
    const bool havePeer = ReadPeer(peer);
    const bool haveMe = LocalHeroPos3(me);
    for (const auto& kv : g_St) {
        const St& st = kv.second;
        if (st.a != actor) continue;
        float body[3];
        if (havePeer && haveMe && BodyPos(st.ref, body)) {

            int held = -1; uint64_t heldMs = 0;
            { std::lock_guard<std::mutex> l(g_TenMu); auto h = g_TenHold.find(kv.first); if (h != g_TenHold.end()) { held = h->second.first; heldMs = h->second.second; } }
            const bool peerOwns = PeerOwnsNpc(kv.first), here = RunsHere(kv.first, st, ms);
            const bool heldHigher = !here && held > tension && ms - heldMs < (held>=4 ? 6500 : 1500);
            if ((peerOwns && !here && tension <= 1 && held > 1 && ms - heldMs < 2500) || heldHigher) {
                if (g_TenDrop < 12 || (g_TenDrop & 63) == 0) { char nm[64]; Name(st.a, nm, sizeof nm);
                    FileLog("[GL-ALERT] tension '%s' %s left in place (nearer player, drop %u)", nm, TensionName(tension), g_TenDrop + 1); }
                ++g_TenDrop;
                return false;
            }
        }
        { std::lock_guard<std::mutex> l(g_TenMu);
          auto it = g_TenQueued.find(actor);
          if (it != g_TenQueued.end() && it->second.first == tension && ms - it->second.second < 1500) return true;
          g_TenQueued[actor] = { tension, ms };
          if (g_TenTx.size() < 64) g_TenTx.push_back({ actor, tension }); }
        return true;
    }
    return true;
}
void NpcSyncOnClearScene();
namespace {
void PoseFall(uint64_t key) { NpcPoseUnwatch(key, Pose::kTouched); NpcPoseUnwatch(key, Pose::kNear); NpcPoseWatch(key, Pose::kFall, 5000); }
void PoseSelfCheck(uint64_t ms) {
    if (g_PoseCheckAt == 1 || !g_Baselined) return;
    if (!g_PoseCheckAt) { g_PoseCheckAt = ms + 4000; return; }
    float me[3]; if (ms < g_PoseCheckAt || !LocalHeroPos3(me)) return;
    std::vector<std::pair<float, uint64_t>> nearby;
    for (auto& [key, st] : g_St) { float at[3]; if (st.a && st.state == kUp && ms - st.seenMs < 600 && BodyPos(st.ref, at)) nearby.push_back({ Dist3(at, me), key }); }
    if (nearby.size() < 3) return;
    std::partial_sort(nearby.begin(), nearby.begin() + 3, nearby.end()); for (int i = 0; i < 3; ++i) NpcPoseCheck(nearby[i].second);
    FileLog("[GL-POSE] self-check on the three nearest people (%.0f, %.0f and %.0f m away)", nearby[0].first, nearby[1].first, nearby[2].first); g_PoseCheckAt = 1;
}
void PoseCopyStep(uint64_t ms, const NpcSendFn& send) {
    PoseSelfCheck(ms);
    NpcPoseTick(send, [&](uint64_t key) -> void* { const auto s = g_St.find(key); return s != g_St.end() && s->second.a && ms - s->second.seenMs < 600 ? (void*)s->second.a : nullptr; },
        [&](uint64_t key, uint8_t why) -> int {
            const auto s = g_St.find(key); if (s == g_St.end()) return 0; const St& st = s->second;
            if (PoseView v; st.state != kUp && NpcPoseSee(key, v) && (v.flags & Pose::kCarried) && v.quietMs < 500) return 1;
            bool alive = true; if (!st.downByPeer && !(st.reactRxMs && ms - st.reactRxMs < 6000) && st.a && (st.state != kUp || (ReadAlive(st.a, alive) && !alive))) return -1;
            if (st.drag || st.rdrag || st.pull || st.tp || st.tpHold || st.carryAnim || st.hid || g_SeqAct.count(key)) return 0;
            return why == Pose::kFall || st.state != kUp || g_Twin.count(key) != 0;
        }, [&](void* a) -> uint8_t {
            for (auto it = g_Lift.begin(); it != g_Lift.end();) { if (ms > it->second) { it = g_Lift.erase(it); continue; } const auto s = g_St.find(it->first); if (s != g_St.end() && s->second.a == a) return Pose::kCarried; ++it; }
            return (uint8_t)((GunOut(a) ? Pose::kGunInHand : 0) | Twin::SharedIcon(IconNow(a)) << 4); });
}
}
uint64_t NpcSyncWrong(uint64_t key, const void*& place) {
    const uint64_t ms = GetTickCount64(); __try { for (auto& [k, t] : g_Twin) { bool drawn = false; if (key ? k != key : !(TwinGap(k, t, ms, drawn, nullptr) > 0.3f && drawn)) continue; const auto s = g_St.find(k); if (s == g_St.end()) return 0; ZEntityRef r = s->second.ref; auto* sp = r ? r.QueryInterface<ZSpatialEntity>() : nullptr; if (!sp) return 0; place = (const uint8_t*)sp + 0x60; return k; } }
    __except (EXCEPTION_EXECUTE_HANDLER) {} return 0;
}
std::string NpcSyncTell(uint64_t key) {
    const uint64_t ms = GetTickCount64(); std::string o; for (auto& [k, t] : g_Twin) { bool drawn = false; std::string how; const float gap = TwinGap(k, t, ms, drawn, &how); if (key ? k == key : drawn && gap > 0.3f) { char b[32]; snprintf(b, sizeof b, "  twin %016llx ", (unsigned long long)k); o += b + how + "\n"; } }
    return o;
}
void NpcSyncTick(bool active, uint64_t now, const NpcSendFn& send) {
    InstallBlameDetours();
    InstallActorDistance();
    InstallActorDetail(); InstallTurns(); InstallLimp();
    InstallScenes(); LostStep(); AskedStep();
    { float peerNow[3] = {}; const bool there = active && ReadPeer(peerNow); g_PeerLive.store(there ? 1 : 0, std::memory_order_release); NpcVoicePeer(there, peerNow); }
    NpcVoiceTick(active && Globals::ActorManager, send);
    if (!active || !Globals::ActorManager) { if (!active) { g_Baselined = false; if (Globals::ActorManager) { TwinReleaseAll("the link is down"); NpcPoseClear(); for (auto& [k, st] : g_St) { if (st.driven && st.a) DriveBodies(st.a, false); st.driven = false; } } } return; }
    { const uint64_t fms = GetTickCount64(); PoseSendStep(fms, send); PoseApplyStep(fms); CarryFallbackStep(fms); TeleportStep(fms); ContainerStep(fms, send); DumpRootStep(fms, send); ClosetStep(fms, send); SoundStep(send); MovePoll(fms); DescribeHeroes(fms); ClaimStep(fms, send); OwnerStep(fms, send); ActStep(fms, send); SeqStep(fms, send); OrderStep(fms, send); PerceptProbe(fms); PullStep(fms); WalkStep(fms, send); TensionStep(fms, send); LoudStep(fms); StreamStep(fms); PoseCopyStep(fms, send); TwinStep(fms); ShotStep(fms, send);
        static uint64_t distLog = 0; if (fms - distLog > 30000) { distLog = fms; const uint32_t shrunk = g_DistShrink.exchange(0); const uint32_t extra = g_DetailExtra.exchange(0); if (shrunk) FileLog("[GL-NPC] actor distance: %u samples were closer to the other player", shrunk); if (extra) FileLog("[GL-NPC] actor detail: %u extra ticks for NPCs within 40 m of either player", extra); } }
    if (now - g_LastScan < (GetTickCount64() < g_HitUntil.load() ? 15000 : kScanUs)) return;
    g_LastScan = now;
    const uint64_t ms = GetTickCount64();
    const size_t n = TakeSnapshot(); if (n == 0) return;
    const bool first = !g_Baselined;
    size_t nAlive = 0, nPac = 0, asleep = 0;
    for (size_t i = 0; i < n; ++i) {
        ZActor* a = g_Snap[i].a; const uint64_t key = g_Snap[i].key;
        bool alive = true, pac = false;
        if (!ReadAlive(a, alive)) continue;
        if (g_PacOk) { bool p2 = false; if (ReadPacified(a, p2)) pac = p2; else ++g_Faults; }
        int32_t life = 0, kind = 0; uint64_t fl = 0; const bool haveDiag = ReadDiag(a, life, kind, fl);
        if (!alive && haveDiag && kind <= 0) { const auto k = g_St.find(key); if (life < 3 || k == g_St.end() || !k->second.known) { ++asleep; continue; } }
        if (alive) ++nAlive; if (pac) ++nPac;
        St& st = g_St[key]; st.a = a; st.ref = g_Snap[i].ref; st.seenMs = ms;
        if (!st.known) {
            st.known = true; st.state = alive ? kUp : (pac ? kKnockedOut : kDead);
            if (haveDiag) { st.lifeState = life; st.deathKind = kind; st.flags = fl; st.drag = (fl & kDragMask) != 0; st.hid = (fl & kHiddenMask) != 0; st.nude = (fl & kNudeMask) != 0; }
            continue;
        }
        if (!g_Baselined || !g_AliveOk) continue;
        constexpr uint64_t kNoiseBits = 0x100ull;
        if (haveDiag && (life != st.lifeState || kind != st.deathKind || (fl & ~kNoiseBits) != (st.flags & ~kNoiseBits)) && st.diagN < 12 && g_DiagTotal < 600) {
            char nm[64]; Name(a, nm, sizeof nm); ++st.diagN; ++g_DiagTotal;
            FileLog("[GL-NPC] diag '%s': life %d->%d, death kind %d->%d, flags %016llX->%016llX (xor %016llX), alive=%d pac=%d",
                    nm, st.lifeState, life, st.deathKind, kind, (unsigned long long)st.flags, (unsigned long long)fl, (unsigned long long)(st.flags ^ fl), (int)alive, (int)pac);
            st.lifeState = life; st.deathKind = kind; st.flags = fl;
        }
        if (st.requestedState) {
            const bool confirmed = !alive && (st.requestedState == kKnockedOut ? pac : !pac);
            if (confirmed) {
                FileLog("[GL-NPC] confirmed state %u key=%016llx",st.requestedState,(unsigned long long)key);
                st.requestedState = 0;
            } else if (ms - st.downRequestMs < 1000) continue;
            else {
                FileLog("[GL-NPC] unconfirmed state %u key=%016llx",st.requestedState,(unsigned long long)key);
                st.requestedState = 0;
                st.state = alive ? kUp : (pac ? kKnockedOut : kDead);
            }
        }
        if (alive) {
            st.downByPeer = false; if (st.state != kUp) { st.state = kUp; st.downSinceMs = 0; }
            continue;
        }
        if (haveDiag) {
            const bool drag = (fl & kDragMask) != 0, hid = (fl & kHiddenMask) != 0;
            float pos[3] = {}; const bool havePos = BodyPos(st.ref, pos);
            if (st.rdrag && ms - st.rdragMs > kPeerDragMs) st.rdrag = false;
            if (st.rdrag) st.drag = drag;
            else if (drag != st.drag && havePos) { st.drag = drag; std::memcpy(st.sentPos, pos, 12); st.posMs = ms; SendBody(send, key, drag ? kMsgDragBegin : kMsgDragEnd, a, pos, true, drag ? "drag begin" : "drag end"); st.settleAt = drag ? 0 : ms + 900; }
            else if (drag && havePos && ms - st.posMs >= kBodyPosMs) {
                const float dx = pos[0] - st.sentPos[0], dy = pos[1] - st.sentPos[1], dz = pos[2] - st.sentPos[2];
                if (std::sqrt(dx * dx + dy * dy + dz * dz) > kBodyMoveEpsM) { std::memcpy(st.sentPos, pos, 12); st.posMs = ms; SendBody(send, key, kMsgBodyMoved, a, pos, false, "body moved"); }
            }
            if (hid != st.hid && havePos && !(hid && st.streamUntil > ms)) { st.hid = hid; SendBody(send, key, hid ? kMsgHidden : kMsgUnhidden, a, pos, true, hid ? "body hidden" : "body unhidden"); }
            const bool nude = (fl & kNudeMask) != 0;
            if (nude != st.nude) { st.nude = nude; SendBody(send, key, nude ? kMsgNude : kMsgDress, a, pos, true, nude ? "disguise taken (nude)" : "dressed again"); }
        }
        if (!st.downSinceMs) st.downSinceMs = ms;
        const bool peerCaused = (st.reactRxMs && ms - st.reactRxMs < 6000) || g_SeqHeld.count(key) || g_CCHeld.count(key); if (peerCaused) st.downByPeer = true;
        const bool sure = ms - st.downSinceMs >= kClassifyMs || (haveDiag && life == 3 && (kind == 4 || kind == 5));
        if (pac && st.state == kUp) { st.state = kKnockedOut; if (peerCaused) FileLog("[GL-NPC] NPC went down here because of the peer's replayed reaction: not announced, not streamed"); else { SendState(send, key, 2, a, "knocked out"); PoseFall(key); st.settleAt = ms + 1800; st.streamUntil = ms + 1800; } }
        else if (!pac && st.state == kUp && sure) { st.state = kDead; if (peerCaused) { MarkPeerBlame(a); FileLog("[GL-NPC] NPC died here because of the peer's replayed reaction: not announced, not streamed"); } else { SendState(send, key, 1, a, "dead"); PoseFall(key); st.settleAt = ms + 1800; st.streamUntil = ms + 1800; } }
        else if (!pac && st.state == kKnockedOut && sure) { st.state = kDead; if (peerCaused) MarkPeerBlame(a); SendState(send, key, 1, a, "dead (was knocked out)"); }
    }
    if (first) {
        g_Baselined = true;
        if (nPac > 8 && nPac * 4 > n) { g_PacOk = false; FileLog("[GL-NPC] baseline: %zu of %zu actors report pacified -> pacified read disabled (IsPacified suspect)", nPac, n); }
        FileLog("[GL-NPC] baseline: %zu activated actors, %zu alive, %zu pacified, %zu not woken up yet, plus %u stand-ins of the crowd", n, nAlive, nPac, asleep, g_StandIns);
    }
    const bool ok = nAlive > 0 || n - asleep < 10;
    if (ok != g_AliveOk) { g_AliveOk = ok; FileLog("[GL-NPC] %zu of %zu actors alive (%zu not woken up yet) -> NPC sync %s", nAlive, n, asleep, ok ? "on" : "waits"); }
    if (!g_AliveOk) return;
    std::vector<Pending> work; { std::lock_guard<std::mutex> l(g_Mu); work.swap(g_Pending); }
    std::vector<Pending> keep;
    for (auto& w : work) {
        auto it = g_St.find(w.p.Key);
        if (it == g_St.end() || !it->second.a || ms - it->second.seenMs > 1000) {
            if (ms - w.atMs < kPendingTtlMs) keep.push_back(w);
            continue;
        }
        St& st = it->second; char nm[64]; Name(st.a, nm, sizeof nm);
        if (w.retryMs && st.state == w.p.State && !st.requestedState) continue;
        if (w.retryMs && ms < w.retryMs) { keep.push_back(w); continue; }
        if ((w.p.State == 1 || w.p.State == 2) && st.state != kUp && !w.retryMs && Fall::Yields(g_OrdAuth.load(), st.downByPeer, st.downSinceMs, ms)) {
            st.downByPeer = true; st.settleAt = st.streamUntil = 0; NpcPoseUnwatch(w.p.Key, Pose::kFall);
            FileLog("[GL-NPC] '%s' went down in both games at once: the body follows the other game", nm);
        }
        if (PoseView v; (w.p.State == 1 || w.p.State == 2) && !w.retryMs && Fall::WaitForCover(st.state == kUp, NpcPoseSee(w.p.Key, v) ? v.weight : 0.f, ms - w.atMs)) { keep.push_back(w); continue; }
        if (w.p.State == 1) {
            if (st.state == kDead) continue;
            TwinEnd(w.p.Key, "it went down in the other game", false);
            if (TwinReady() && AiMode(st.a) == 1) PauseAi(st.a, false);
            st.downByPeer = true; const int r = Kill(st.a, EDamageEvent::eDE_Shoot);
            if (r <= 0) { FileLog("[GL-NPC] KillActor failed for %s",nm); continue; }
            st.requestedState = st.state = kDead; st.downRequestMs = st.downSinceMs = ms;
            if (++w.attempts < 3) { w.retryMs = ms + 1100; keep.push_back(w); }
            ++g_Applied; FileLog("[GL-NPC] rx dead '%s' -> KillActor %s", nm, r ? "ok" : "FAULT");
        } else if (w.p.State == 2) {
            if (st.state != kUp) continue;
            TwinEnd(w.p.Key, "it went down in the other game", false);
            if (TwinReady() && AiMode(st.a) == 1) PauseAi(st.a, false);
            st.downByPeer = true; const int r = Pacify(st.a);
            if (r <= 0) { FileLog("[GL-NPC] Pacify failed for %s",nm); continue; }
            st.requestedState = st.state = kKnockedOut; st.downRequestMs = st.downSinceMs = ms;
            if (++w.attempts < 3) { w.retryMs = ms + 1100; keep.push_back(w); }
            ++g_Applied; FileLog("[GL-NPC] rx knocked out '%s' -> pacify %s", nm, r > 0 ? "ok" : (r == 0 ? "FAULT" : "UNAVAILABLE"));
        } else if (w.p.State == kMsgNude || w.p.State == kMsgDress) {
            const bool nude = w.p.State == kMsgNude;
            if (st.nude == nude) continue;
            if (st.state == kUp && nude) { if (ms - w.atMs < kPendingTtlMs) keep.push_back(w); continue; }
            st.nude = nude;
            const int r = SetNude(st.a, nude); ++g_Applied;
            FileLog("[GL-NPC] rx %s '%s' -> %s %s", nude ? "disguise taken" : "dressed again", nm, nude ? "SetNude" : "Dress", r > 0 ? "ok" : (r == 0 ? "FAULT" : "UNAVAILABLE"));
        } else if (w.p.State >= kMsgDragBegin && w.p.State <= kMsgBodyMoved) {
            if (st.state == kUp) { if (ms - w.atMs < kPendingTtlMs) keep.push_back(w); continue; }
            if ((st.carryAnim || st.tpHold || st.carryGot) && (w.p.State == kMsgBodyMoved || w.p.State == kMsgDragEnd)) continue;
            static uint32_t s_MoveLog = 0;
            auto move = [&](const char* why) {
                float before[3] = {}; BodyPos(st.ref, before);
                std::memcpy(st.tgt, w.p.Pos, 12);
                if (!st.pull) st.pullN = 0;
                st.pull = !st.poseActive && !st.tp; st.pullUntil = ms + (w.p.State == kMsgBodyMoved ? 1500 : 4000);
                if (w.p.State != kMsgBodyMoved || ++s_MoveLog <= 8)
                    FileLog("[GL-NPC] rx %s '%s': body at (%.2f,%.2f,%.2f), pull toward (%.2f,%.2f,%.2f)", why, nm, before[0], before[1], before[2], w.p.Pos[0], w.p.Pos[1], w.p.Pos[2]);
            };
            if (w.p.State == kMsgDragBegin) { if (st.carryAnim) continue; st.tpHold = false; st.tp = false; st.carryGot = false; st.rdrag = true; st.rdragMs = ms; ++g_Applied; FileLog("[GL-NPC] rx drag begin '%s' (position stream follows)", nm); }
            else if (w.p.State == kMsgBodyMoved) { st.rdrag = true; st.rdragMs = ms; move("body moved"); }
            else if (w.p.State == kMsgDragEnd) { st.rdrag = false; move("drag end"); ++g_Applied; }
            else if (w.p.State == kMsgHidden) {
                const bool wasHid = st.hid; st.hid = true;
                if (!wasHid && !st.tpHold && !st.carryAnim) move("body hidden (position)");
                if (wasHid) { FileLog("[GL-NPC] rx body hidden '%s': already hidden here (container dump), SetBodyHidden skipped", nm); continue; }
                Events().TheirBody(nm); const int r = SetBodyHidden(st.a, true); ++g_Applied;
                FileLog("[GL-NPC] rx body hidden '%s' -> SetBodyHidden %s", nm, r > 0 ? "ok" : (r == 0 ? "FAULT" : "UNAVAILABLE"));
            } else {
                st.hid = false; const int r = SetBodyHidden(st.a, false); ++g_Applied;
                FileLog("[GL-NPC] rx body unhidden '%s' -> SetBodyHidden %s", nm, r > 0 ? "ok" : (r == 0 ? "FAULT" : "UNAVAILABLE"));
            }
        }
    }
    if (!keep.empty()) { std::lock_guard<std::mutex> l(g_Mu); g_Pending.insert(g_Pending.end(), keep.begin(), keep.end()); }
    { std::vector<VoicePerson> people; people.reserve(g_St.size()); for (const auto& [k, st] : g_St) if (st.a && st.known && ms - st.seenMs < 1000) people.push_back({ st.a, k, RunsHere(k, st, ms) }); NpcVoicePeople(std::move(people)); }
    snprintf(g_Status, sizeof g_Status, "%zu actors, tx %u rx %u applied %u", n, g_Tx, g_Rx, g_Applied);
}
}
