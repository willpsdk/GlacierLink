#include "Downed.h"
#include "GameAddress.h"
#include "WeaponReplay.h"
#include "NpcSync.h"
#include "FileLog.h"
#include "EnginePatch.h"
#include <Windows.h>
#include <cmath>
#include <cstring>
#include <cstdio>
#include "ProtectedFloat.h"

namespace GL {
namespace {
const uint32_t kDeadVt = 0x1e43580_rva, kDeadUpdateSlot = 10, kDeadUpdate = 0x6baff0_rva;
constexpr uint32_t kTimerActive = 0x26c, kTimer = 0x264;
constexpr float kHeldTimer = 0.5f;
const uint32_t kHitmanDead = 0x94460_rva;
constexpr uint8_t kHitmanDeadPrologue[] = { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x48, 0x89, 0x74, 0x24, 0x10,
                                            0x48, 0x89, 0x7c, 0x24, 0x18, 0x4c, 0x89, 0x74, 0x24, 0x20 };

using DeadUpdateFn = void(*)(void*, void*, void*);
using HitmanDeadFn = void*(*)(void*);
DeadUpdateFn g_DeadUpdateOrig = nullptr; void** g_DeadSlot = nullptr;
HitmanDeadFn g_HitmanDeadTramp = nullptr; uint8_t g_HitmanDeadSaved[sizeof(kHitmanDeadPrologue)] = {};
void* g_HitmanDeadArg = nullptr;
volatile LONG g_Hold = 0, g_DeferredFail = 0, g_TimerHeld = 0, g_Leaving = 0;
bool g_Downed = false; uint64_t g_DownedSinceUs = 0;
char g_Status[192] = "not installed";

uint8_t* Base() { return (uint8_t*)GetModuleHandleA(nullptr); }
uint64_t NowUsLocal() { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (uint64_t)(c.QuadPart * 1000000ull / f.QuadPart); }
uint8_t* EmitAbsJmp(uint8_t* p, uint64_t tgt) { p[0] = 0xFF; p[1] = 0x25; std::memset(p + 2, 0, 4); std::memcpy(p + 6, &tgt, 8); return p + 14; }

void HoldTimer(void* th) {
    __try {
        uint8_t* m = (uint8_t*)th;
        if (m[kTimerActive] && *(float*)(m + kTimer) < kHeldTimer) { *(float*)(m + kTimer) = kHeldTimer; InterlockedIncrement(&g_TimerHeld); }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void* g_Hero = nullptr; void* g_DeadObj = nullptr;
float g_LookYaw = 0.f, g_LookPitch = 0.f;
float g_Base[16] = {}, g_Out[16] = {}; bool g_HaveOut = false;
volatile LONG g_Revive = 0;
bool g_LookEnabled = true;
uint32_t g_LookFrames = 0;

void Rot(const float k[3], float c, float s, float v[3]) {
    const float kv = k[0]*v[0] + k[1]*v[1] + k[2]*v[2];
    const float cx = k[1]*v[2] - k[2]*v[1], cy = k[2]*v[0] - k[0]*v[2], cz = k[0]*v[1] - k[1]*v[0];
    const float x = v[0]*c + cx*s + k[0]*kv*(1-c), y = v[1]*c + cy*s + k[1]*kv*(1-c), z = v[2]*c + cz*s + k[2]*kv*(1-c);
    v[0] = x; v[1] = y; v[2] = z;
}
bool SaneMatrix(const float* m) {
    for (int i = 0; i < 16; ++i) if (!(m[i] > -1e7f && m[i] < 1e7f)) return false;
    const float l0 = m[0]*m[0] + m[1]*m[1] + m[2]*m[2], l1 = m[4]*m[4] + m[5]*m[5] + m[6]*m[6], l2 = m[8]*m[8] + m[9]*m[9] + m[10]*m[10];
    return l0 > 0.8f && l0 < 1.2f && l1 > 0.8f && l1 < 1.2f && l2 > 0.8f && l2 < 1.2f;
}
bool SameMatrix(const float* a, const float* b) { for (int i = 0; i < 16; ++i) if (i % 4 != 3 && std::fabs(a[i] - b[i]) > 0.002f) return false; return true; }
void ApplyLook(float* m) {
    __try {
        if (!SaneMatrix(m)) return;
        if (g_HaveOut && SameMatrix(m, g_Out)) {  }
        else std::memcpy(g_Base, m, sizeof(g_Base));
        float r[16]; std::memcpy(r, g_Base, sizeof(r));
        const float cy = cosf(g_LookYaw), sy = sinf(g_LookYaw);
        for (int row = 0; row < 3; ++row) { float* v = r + row * 4; const float x = v[0], y = v[1]; v[0] = cy*x - sy*y; v[1] = sy*x + cy*y; }
        float right[3] = { r[0], r[1], r[2] };
        const float cp = cosf(g_LookPitch), sp = sinf(g_LookPitch);
        for (int row = 1; row < 3; ++row) Rot(right, cp, sp, r + row * 4);
        std::memcpy(m, r, sizeof(r)); std::memcpy(g_Out, r, sizeof(r)); g_HaveOut = true;
        if (++g_LookFrames == 1) FileLog("[GL-DN] free look active on the death view camera");
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

void NoteBody(void* th) {
    static void* s_Th = nullptr; static uint64_t s_Since = 0; static int s_St = -9, s_Clip = -9; static float s_T = 0; static int s_N = 0;
    __try {
        const uint8_t* m = (const uint8_t*)th; const uint8_t* hero = *(const uint8_t* const*)(m + 0x38); const uint8_t* body = hero ? *(const uint8_t* const*)(hero + 0x80) : nullptr;
        const int st = body ? *(const int*)(body + 0xe4) : -1, clip = m[0x26d]; const float t = *(const float*)(m + 0x2d8);
        if (s_Th != th || s_Since != g_DownedSinceUs) { s_Th = th; s_Since = g_DownedSinceUs; s_St = s_Clip = -9; s_T = t; s_N = 0; }
        if ((st != s_St || clip != s_Clip || t < s_T - 0.05f) && s_N++ < 40)
            FileLog("[GL-DN] body while down, %.2f s: state %d -> %d, death clip %d, at %.2f (was %.2f)", (NowUsLocal() - s_Since) / 1e6, s_St, st, clip, t, s_T);
        s_St = st; s_Clip = clip; s_T = t;
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void DeadUpdateHook(void* th, void* a2, void* a3) {
    if (!g_Downed) { g_Downed = true; g_DownedSinceUs = NowUsLocal(); g_LookYaw = g_LookPitch = 0.f; g_HaveOut = false; g_LookFrames = 0; FileLog("[GL-DN] local hero is down (death view %p, hold=%ld)", th, g_Hold); }
    g_DeadObj = th;
    __try { g_Hero = *(void**)((uint8_t*)th + 0x38); } __except (EXCEPTION_EXECUTE_HANDLER) {}
    if (g_Hold) HoldTimer(th);
    NoteBody(th);
    g_DeadUpdateOrig(th, a2, a3);
}
const uint32_t kAnimCamVt = 0x1e4b838_rva, kAnimCamSlot = 3, kAnimCamUpdate = 0x739d70_rva, kMatGet = 0xf490d0_rva, kMatSet = 0xf476e0_rva;
using AnimCamFn = uint64_t(*)(void*, void*, void*, void*);
AnimCamFn g_AnimCamOrig = nullptr; void** g_AnimCamSlot = nullptr; volatile uint64_t g_AnimCamUs = 0;
uint64_t AnimCamHook(void* cam, void* a2, void* a3, void* a4) {
    const uint64_t r = g_AnimCamOrig(cam, a2, a3, a4);
    if (!g_Downed || !g_Hold || !g_LookEnabled) return r;
    g_AnimCamUs = NowUsLocal();
    if (g_LookYaw == 0.f && g_LookPitch == 0.f) return r;
    __try {
        void* e = *(void**)((uint8_t*)cam + 0x10); if (!e) return r;
        alignas(16) float m[16]; ((void*(*)(void*, float*))(Base() + kMatGet))(e, m);
        if (!SaneMatrix(m)) return r;
        ApplyLook(m); ((void(*)(void*, const float*))(Base() + kMatSet))(e, m);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return r;
}
bool SwapSlot(void** slot, void* expect, void* to) {
    __try { if (*slot != expect) return false; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    DWORD old; if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(slot, to); VirtualProtect(slot, 8, old, &old); return true;
}
bool InstallAnimCam() {
    void** slot = (void**)(Base() + kAnimCamVt) + kAnimCamSlot; g_AnimCamOrig = (AnimCamFn)(Base() + kAnimCamUpdate);
    if (!SwapSlot(slot, (void*)(Base() + kAnimCamUpdate), (void*)&AnimCamHook)) return false;
    g_AnimCamSlot = slot; return true;
}
int g_BodyBit = -1;
int ReadBodyBit(void* hero) {
    __try { uint8_t* o = hero ? *(uint8_t**)((uint8_t*)hero + 0x80) : nullptr; if (!o || (*(void***)o)[0xb0 / 8] != (void*)(Base() + 0x71b010_rva)) return -1;
        uint8_t* r = *(uint8_t**)(o + 0x110); return r ? (r[0xb8] >> 1) & 1 : -1; } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
bool BodyOn(void* hero) { __try { uint8_t* o = *(uint8_t**)((uint8_t*)hero + 0x80); ((void(*)(void*))(Base() + 0x71b010_rva))(o); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
int DeadFlagByte(void* dead) { __try { return dead ? ((uint8_t*)dead)[0xc] : -1; } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }

void* HitmanDeadHook(void* th) {
    if (g_Leaving) { FileLog("[GL-DN] this player died while the level restarts: not a reason to end the mission that is just starting"); return nullptr; }
    if (g_Hold) {
        g_HitmanDeadArg = th;
        if (!InterlockedExchange(&g_DeferredFail, 1)) FileLog("[GL-DN] HitmanDead contract fail deferred (peer still up)");
        return nullptr;
    }
    return g_HitmanDeadTramp(th);
}

bool InstallDeadUpdate() {
    void** slot = (void**)(Base() + kDeadVt + kDeadUpdateSlot * 8);
    __try { if (*slot != (void*)(Base() + kDeadUpdate)) return false; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    DWORD old;
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false;
    g_DeadUpdateOrig = (DeadUpdateFn)*slot;
    InterlockedExchangePointer(slot, (void*)&DeadUpdateHook);
    VirtualProtect(slot, 8, old, &old);
    g_DeadSlot = slot;
    return true;
}

bool InstallHitmanDead() {
    uint8_t* p = Base() + kHitmanDead;
    if (std::memcmp(p, kHitmanDeadPrologue, sizeof(kHitmanDeadPrologue)) != 0) return false;
    uint8_t* t = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    if (!t) return false;
    std::memcpy(t, p, sizeof(kHitmanDeadPrologue));
    EmitAbsJmp(t + sizeof(kHitmanDeadPrologue), (uint64_t)(p + sizeof(kHitmanDeadPrologue)));
    FlushInstructionCache(GetCurrentProcess(), t, 64);
    DWORD old;
    if (!VirtualProtect(p, sizeof(kHitmanDeadPrologue), PAGE_EXECUTE_READWRITE, &old)) { VirtualFree(t, 0, MEM_RELEASE); return false; }
    std::memcpy(g_HitmanDeadSaved, p, sizeof(g_HitmanDeadSaved));
    g_HitmanDeadTramp = (HitmanDeadFn)t;
    uint8_t buf[sizeof(kHitmanDeadPrologue)]; std::memset(buf, 0x90, sizeof(buf)); EmitAbsJmp(buf, (uint64_t)&HitmanDeadHook);
    std::memcpy(p, buf, sizeof(buf));
    VirtualProtect(p, sizeof(kHitmanDeadPrologue), old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, sizeof(kHitmanDeadPrologue));
    return true;
}

int CallTramp(HitmanDeadFn fn, void* arg) { __try { fn(arg); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }

const uint32_t kTrigger = 0x1572d0_rva; constexpr uint8_t kTriggerPrologue[] = { 0x40, 0x57, 0x48, 0x81, 0xec, 0xd0, 0x00, 0x00, 0x00 };
const uint32_t kHeroKnowledge = 0x30eb070_rva, kActTarget = 0xfa0;
constexpr float kSpotM = 2.5f;
volatile LONG g_HeroPosSeq = 0, g_HeroPosOk = 0; float g_HeroPos[3] = {};
void CacheHeroPos() {
    float p[3]; const bool ok = g_Downed && LocalHeroWorldPos(p);
    InterlockedIncrement(&g_HeroPosSeq); if (ok) { g_HeroPos[0] = p[0]; g_HeroPos[1] = p[1]; g_HeroPos[2] = p[2]; } g_HeroPosOk = ok; InterlockedIncrement(&g_HeroPosSeq);
}
bool CachedHeroPos(float out[3]) {
    for (int i = 0; i < 8; ++i) {
        const LONG a = InterlockedCompareExchange(&g_HeroPosSeq, 0, 0); if (a & 1) { YieldProcessor(); continue; }
        out[0] = g_HeroPos[0]; out[1] = g_HeroPos[1]; out[2] = g_HeroPos[2]; const LONG ok = g_HeroPosOk;
        if (InterlockedCompareExchange(&g_HeroPosSeq, 0, 0) == a) return ok != 0;
    }
    return false;
}
const uint32_t kSeen = 0x4328c0_rva; constexpr uint8_t kSeenPrologue[16] = { 0x48, 0x89, 0x5c, 0x24, 0x10, 0x56, 0x57, 0x41, 0x56, 0x48, 0x83, 0xec, 0x20, 0x4d, 0x8b, 0x08 };
using SeenFn = void(*)(void*, void*, void* const*); SeenFn o_Seen = nullptr; volatile LONG g_Unseen = 0;
bool IsLocalHero(void* const* target) { __try { const uint8_t* hk = *(const uint8_t* const*)(Base() + kHeroKnowledge); return hk && *target && *target == *(void* const*)hk; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void H_Seen(void* sensor, void* npc, void* const* target) {
    if (*(volatile bool*)&g_Downed && target && IsLocalHero(target)) { InterlockedIncrement(&g_Unseen); return; }
    o_Seen(sensor, npc, target);
}
using TriggerFn = void(*)(void*);
TriggerFn o_Trigger = nullptr;
volatile LONG g_HeldFire = 0, g_HeldLogged = 0;

bool AimsAtLocalHero(const uint8_t* actor, int* how) {
    const uint8_t* hk = *(const uint8_t* const*)(Base() + kHeroKnowledge); const uint8_t* k = hk ? *(const uint8_t* const*)hk : nullptr;
    if (!k) return false;
    const uint8_t* t = actor + kActTarget;
    const uint8_t* info = *(const uint8_t* const*)(t + 0x10);
    if (info) { *how = 1; return *(const uint8_t* const*)(info + 0x10) == k; }
    const float* p = (const float*)t; float h[3];
    if (!(std::fabs(p[0]) < 1e6f && std::fabs(p[1]) < 1e6f && std::fabs(p[2]) < 1e6f)) return false;
    if (!CachedHeroPos(h)) return false;
    const float dx = p[0] - h[0], dy = p[1] - h[1], dz = p[2] - h[2];
    *how = 2; return dx * dx + dy * dy + dz * dz < kSpotM * kSpotM;
}
int HoldFireSeh(const void* actor) {
    __try { int how = 0; return AimsAtLocalHero((const uint8_t*)actor, &how) ? how : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
void H_Trigger(void* actor) {
    const int how = *(volatile bool*)&g_Downed && actor ? HoldFireSeh(actor) : 0;
    if (!how) { o_Trigger(actor); return; }
    const LONG n = InterlockedIncrement(&g_HeldFire);
    if (InterlockedIncrement(&g_HeldLogged) <= 6)
        FileLog("[GL-DN] guard %p holds fire at the downed player (%s, bursts held %ld)", actor, how == 1 ? "aimed at him" : "aimed at the spot he lies on", n);
}
uint64_t g_DnLogUs = 0; LONG g_HeldAtLog = 0; bool g_DnSeen = false;
void DownedDiag() {
    CacheHeroPos();
    if (!g_Downed) { g_DnSeen = false; return; }
    const uint64_t now = NowUsLocal();
    if (g_DnSeen && now - g_DnLogUs < 5000000) return;
    const LONG held = g_HeldFire;
    FileLog("[GL-DN] down %.0f s: AI state dead (0xA6) %s, guard bursts held at this player %ld (+%ld), times nobody was allowed to see him %ld", g_DownedSinceUs ? (now - g_DownedSinceUs) / 1e6 : 0.0,
            HeroAiStateActive(0xA6) ? "set" : "NOT set", held, held - g_HeldAtLog, InterlockedExchange(&g_Unseen, 0));
    g_DnSeen = true; g_DnLogUs = now; g_HeldAtLog = held;
}

constexpr uint32_t kDeadStopSlot = 16, kHeroCamMgr = 0x13b0, kHeroHealth = 0xE80;
constexpr uint32_t kCamCur = 0x2d0, kCamNormal = 0x2d8, kCamPrevType = 0x6a8;
const uint32_t kHeroMoveArray = 0xAA8, kHeroCurMove = 0xAA0, kMoveCount = 0x25, kVtLocomotion = 0x1e42e40_rva;
struct ReviveLog { bool vt = false, stop = false, cam = false, hp = false, sw = false; int locoType = -1; char before[48] = "?", after[48] = "?"; };
static const char* RttiOf(void* obj, char* out, size_t n) {
    __try {
        void** v = *(void***)obj; auto* col = (const uint32_t*)v[-1];
        if (col[0] == 1) { _snprintf_s(out, n, _TRUNCATE, "%s", (const char*)(Base() + col[3] + 0x10)); return out; }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    _snprintf_s(out, n, _TRUNCATE, "?"); return out;
}
bool ReviveSeh(ReviveLog& L) {
    __try {
        if (!g_Hero || !g_DeadObj) return false;
        uint8_t* hero = (uint8_t*)g_Hero;
        void** vt = *(void***)g_DeadObj;
        L.vt = (vt == (void**)(Base() + kDeadVt));
        if (!L.vt) return false;
        void* curBefore = *(void**)(hero + kHeroCurMove); if (curBefore) RttiOf(curBefore, L.before, sizeof L.before);
        uint8_t* health = *(uint8_t**)(hero + kHeroHealth);
        if (health) {
            float before = -1.f, m = 0.f, now = -1.f; ProtectedGet(health + 0x228, before);
            if (!ProtectedGet(health + 0x238, m) || !(m > 0.f && m < 100000.f)) m = 100.f;
            L.hp = ProtectedSet(health + 0x228, m); ProtectedGet(health + 0x228, now);
            FileLog("[GL-DN] revive hp: was %.3f -> set %.3f, reads back %.3f%s", before, m, now, L.hp ? "" : " (NOT SET)");
        }
        for (uint32_t i = 0; i < kMoveCount; ++i) {
            void* m = *(void**)(hero + kHeroMoveArray + i * 8); if (!m) continue;
            if (*(void**)m == (void*)(Base() + kVtLocomotion)) { L.locoType = (int)i; break; }
            char nm[64]; RttiOf(m, nm, sizeof nm);
            if (std::strstr(nm, "ZHM5MovementLocomotion")) { L.locoType = (int)i; break; }
        }
        if (L.locoType >= 0) {
            HeroForceMovement(hero, L.locoType);
            void* curAfter = *(void**)(hero + kHeroCurMove);
            if (curAfter) RttiOf(curAfter, L.after, sizeof L.after);
            L.sw = curAfter && curAfter != g_DeadObj;
        }
        if (!L.sw) ((void(*)(void*))vt[kDeadStopSlot])(g_DeadObj);
        L.stop = true;
        uint8_t* cm = *(uint8_t**)(hero + kHeroCamMgr);
        if (cm) {
            void* cur = *(void**)(cm + kCamCur); void* nrm = *(void**)(cm + kCamNormal);
            if (nrm && !(cur && *(int32_t*)((uint8_t*)cur + 0x28) == 1)) {
                if (cur) { void** cv = *(void***)cur; ((void(*)(void*))cv[2])(cur); }
                *(int32_t*)(cm + kCamPrevType) = 0;
                *(void**)(cm + kCamCur) = nrm;
                void** nv = *(void***)nrm; ((void(*)(void*, void*))nv[1])(nrm, cur);
            }
            L.cam = true;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
}

void DownedRequestRevive() { InterlockedExchange(&g_Revive, 1); }
void DownedAddLook(float dyaw, float dpitch) {
    g_LookYaw += dyaw; g_LookPitch += dpitch;
    if (g_LookYaw > 6.2832f) g_LookYaw -= 6.2832f; else if (g_LookYaw < -6.2832f) g_LookYaw += 6.2832f;
    if (g_LookPitch > 1.45f) g_LookPitch = 1.45f; else if (g_LookPitch < -1.45f) g_LookPitch = -1.45f;
}
void DownedSetFreeLook(bool on) { g_LookEnabled = on; }
bool DownedCameraActive() { return g_Downed && g_AnimCamUs && NowUsLocal() - g_AnimCamUs < 250000; }
bool DownedTick() {
    if (!g_Downed) g_BodyBit = ReadBodyBit(LocalHeroObj());
    DownedDiag();
    if (!InterlockedExchange(&g_Revive, 0)) return false;
    if (!g_Downed) { FileLog("[GL-DN] revive requested but the local hero is not down"); return false; }
    ReviveLog L; const bool ok = ReviveSeh(L);
    FileLog("[GL-DN] REVIVE %s: movement vtable %s, forced switch %s (locomotion type %d, %s -> %s), camera %s, hp %s", ok ? "done" : "FAILED", L.vt ? "ok" : "MISMATCH",
            L.sw ? "ok" : "NO (fallback leave only)", L.locoType, L.before, L.after, L.cam ? "ok" : "no", L.hp ? "ok" : "no");
    if (ok) {
        const int bit = ReadBodyBit(g_Hero); const bool body = bit == 0 && g_BodyBit == 1 && BodyOn(g_Hero);
        const bool tag = HeroAiStateEnd(0xA6);
        FileLog("[GL-DN] revive: AI state dead %s, hit bodies %s (before %d, down %d), dead movement active byte %d", tag ? "ended" : "was not set", body ? "back on" : "left as they were", g_BodyBit, bit, DeadFlagByte(g_DeadObj));
        WeaponReplayWatchHits(30);
    }
    if (L.stop && L.sw) {
        g_Downed = false; g_DownedSinceUs = 0; g_LookYaw = g_LookPitch = 0.f; g_HaveOut = false;
        InterlockedExchange(&g_DeferredFail, 0);
    }
    return L.stop;
}

bool InstallDownedHooks() {
    const bool dead = InstallDeadUpdate();
    const bool fail = dead && InstallHitmanDead();
    if (dead && !fail) RemoveDownedHooks();
    sprintf_s(g_Status, "%s (death view vt+0x%X slot %u: %s, HitmanDead +0x%X: %s)", dead && fail ? "active" : "OFF",
              kDeadVt, kDeadUpdateSlot, dead ? "ok" : "mismatch", kHitmanDead, fail ? "ok" : dead ? "mismatch" : "skipped");
    const bool cam = dead && fail && InstallAnimCam();
    FileLog("[GL-DN] downed hooks: %s, look around while down: %s", g_Status, cam ? "ok" : "camera not found");
    if (dead && fail && !o_Trigger) o_Trigger = (TriggerFn)InstallNearHook(kTrigger, kTriggerPrologue, sizeof kTriggerPrologue, (void*)&H_Trigger);
    if (dead && fail && !o_Seen && !HookPrologue(kSeen, kSeenPrologue, sizeof kSeenPrologue, (void*)&H_Seen, (void**)&o_Seen)) o_Seen = nullptr;
    FileLog("[GL-DN] nobody sees a downed player: %s", o_Seen ? "ready" : "OFF (other bytes than expected)");
    FileLog("[GL-DN] NPC weapon trigger exe+0x%X %s", kTrigger, o_Trigger ? "hooked (guards hold fire at a downed player)" : "NOT hooked (guards keep firing at a downed player)");
    return dead && fail;
}

void RemoveDownedHooks() {
    if (g_AnimCamSlot) { SwapSlot(g_AnimCamSlot, (void*)&AnimCamHook, (void*)g_AnimCamOrig); g_AnimCamSlot = nullptr; }
    if (g_DeadSlot) {
        DWORD old;
        if (VirtualProtect(g_DeadSlot, 8, PAGE_READWRITE, &old)) { InterlockedExchangePointer(g_DeadSlot, (void*)g_DeadUpdateOrig); VirtualProtect(g_DeadSlot, 8, old, &old); }
        g_DeadSlot = nullptr;
    }
    if (g_HitmanDeadTramp) {
        uint8_t* p = Base() + kHitmanDead; DWORD old;
        if (VirtualProtect(p, sizeof(g_HitmanDeadSaved), PAGE_EXECUTE_READWRITE, &old)) {
            std::memcpy(p, kHitmanDeadPrologue, sizeof(kHitmanDeadPrologue));
            VirtualProtect(p, sizeof(g_HitmanDeadSaved), old, &old);
            FlushInstructionCache(GetCurrentProcess(), p, sizeof(kHitmanDeadPrologue));
        }
        g_HitmanDeadTramp = nullptr;
    }
    strcpy_s(g_Status, "removed");
}

const char* DownedStatus() { return g_Status; }

void SetDownedHold(bool hold) {
    const LONG was = InterlockedExchange(&g_Hold, hold ? 1 : 0);
    if (was && !hold && InterlockedExchange(&g_DeferredFail, 0) && g_HitmanDeadTramp && g_HitmanDeadArg) {
        FileLog("[GL-DN] hold released -> running deferred HitmanDead fail: %s", CallTramp(g_HitmanDeadTramp, g_HitmanDeadArg) ? "ok" : "SEH");
    }
}

void DownedLeaveLevel(const char* why) {
    InterlockedExchange(&g_Leaving, 1);
    if (InterlockedExchange(&g_DeferredFail, 0)) FileLog("[GL-DN] %s: the postponed \"player died\" fail is dropped, it belongs to the run that is over", why);
}
bool LocalDowned() { return g_Downed; }
uint64_t LocalDownedSinceUs() { return g_DownedSinceUs; }
void ResetDowned() {
    if (g_Downed || g_HeldFire) FileLog("[GL-DN] scene change: downed state cleared (timer holds %ld, guard bursts held at a downed player %ld)", g_TimerHeld, g_HeldFire);
    InterlockedExchange(&g_HeldFire, 0); InterlockedExchange(&g_HeldLogged, 0); g_HeldAtLog = 0; g_DnSeen = false;
    g_Downed = false; g_DownedSinceUs = 0; g_HitmanDeadArg = nullptr;
    InterlockedExchange(&g_DeferredFail, 0); InterlockedExchange(&g_TimerHeld, 0); InterlockedExchange(&g_Leaving, 0);
}
}
