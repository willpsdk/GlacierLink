#include "SceneShare.h"
#include "SceneShareLogic.h"
#include "SequenceSync.h"
#include "FileLog.h"
#include "GameAddress.h"
#include "Globals.h"
#include "WeaponReplay.h"
#include <IModSDK.h>
#include <Glacier/ZEntity.h>
#include <Glacier/ZHitman5.h>
#include <atomic>
#include <intrin.h>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <utility>
namespace GL {
namespace {
using namespace Scene;
const uint32_t kBegin = 0x13f8ff0_rva, kTrackOn = 0x13fa130_rva, kLimit = 0x402130_rva, kSpeak = 0xe2cd50_rva, kRole = 0xf04f0_rva, kRole2 = 0x583c30_rva, kPlayRes = 0xe81d40_rva, kPlayLine = 0xe87360_rva;
const uint32_t kRoleVt = 0x1d5b9c8_rva, kRole2Vt = 0x1e21df8_rva;
const struct { uint32_t vt; Track kind; } kTracks[] = { { 0x1f91488_rva, Track::Camera }, { 0x1f40020_rva, Track::Body }, { 0x1f3f568_rva, Track::Body }, { 0x1f912b0_rva, Track::Body }, { 0x1f90940_rva, Track::Property }, { 0x1f91848_rva, Track::Sound } };
constexpr uint8_t kBeginPro[] = { 0x40,0x55,0x57,0x41,0x56,0x48,0x8b,0xec,0x48,0x83,0xec,0x60 };
constexpr uint8_t kTrackOnPro[] = { 0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x30 };
constexpr uint8_t kLimitPro[] = { 0x40,0x53,0x48,0x83,0xec,0x30 };
constexpr uint8_t kSpeakPro[] = { 0x40,0x53,0x48,0x81,0xec,0x90,0x00,0x00,0x00 };
constexpr uint8_t kRolePro[] = { 0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x6c,0x24,0x18,0x48,0x89,0x74,0x24,0x20 };
constexpr uint8_t kPlayResPro[] = { 0x48,0x8b,0xc4,0x48,0x89,0x58,0x08,0x48,0x89,0x68,0x18,0x56,0x57,0x41,0x56 };
constexpr uint8_t kPlayLinePro[] = { 0x40,0x53,0x56,0x57,0x41,0x57,0x48,0x81,0xec,0x98,0x00,0x00,0x00 };
using BeginFn = uint64_t (*)(uint8_t*, uint8_t); using TrackOnFn = void (*)(uint8_t*, void**, void*, uint8_t); using LimitFn = void (*)(uint8_t*); using SpeakFn = void (*)(uint8_t*);
using RoleFn = uint32_t (*)(uint8_t*, uint32_t*, void*, void*, uint8_t); using PlayResFn = void* (*)(void*, void*, uint32_t*, uint32_t, void*, uint32_t, uint8_t);
using PlayLineFn = uint32_t (*)(void*, void*, const uint8_t*, uint32_t, uint32_t, void*, uint32_t); using VolumeFn = int (*)(uint64_t, uint64_t, float);
BeginFn o_Begin = nullptr; TrackOnFn o_TrackOn = nullptr; LimitFn o_Limit = nullptr; SpeakFn o_Speak = nullptr; RoleFn o_Role = nullptr, o_Role2 = nullptr; PlayResFn o_PlayRes = nullptr; PlayLineFn o_PlayLine = nullptr; VolumeFn g_Volume = nullptr;
std::mutex g_Mx; Uses g_Uses; std::unordered_set<const void*> g_Theirs; std::unordered_map<uint32_t, uint64_t> g_Quiet; std::unordered_set<uint64_t> g_Muted;
std::atomic<uint32_t> g_Log{ 0 }; std::atomic<bool> g_Any{ false }; thread_local bool t_Quiet = false, t_TheirScene = false;

uint8_t* Base() { return (uint8_t*)GetModuleHandleA(nullptr); }
bool Theirs(uint64_t reach) { const bool now = GhostApplying(); std::lock_guard<std::mutex> l(g_Mx); return g_Uses.Theirs(GetTickCount64(), reach, now); }
bool IsHero(ZEntityRef e) {
    __try {
        const auto h = SDK()->GetLocalPlayer(); if (!h || !h.m_entityRef) return false;
        for (int i = 0; e && i < 6; ++i) { if (e.m_pObj == h.m_entityRef.m_pObj) return true; e = e.GetLogicalParent(); }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
bool LeaveOut(uint8_t* track) {
    __try {
        const uint8_t* vt = *(const uint8_t* const*)track; Track kind = Track::Other;
        for (const auto& t : kTracks) if (vt == Base() + t.vt) kind = t.kind;
        if (kind == Track::Other) return false;
        bool hero = false;
        if (kind != Track::Camera) { ZEntityRef at; hero = IsHero(*((ZEntityRef* (*)(void*, ZEntityRef*))(*(void***)track)[0x60 / 8])(track, &at)); }
        return Skip(kind, hero);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void H_TrackOn(uint8_t* seq, void** pair, void* a, uint8_t b) {
    if (g_Any && pair && pair[1]) {
        bool theirs; { std::lock_guard<std::mutex> l(g_Mx); theirs = g_Theirs.count(seq) != 0; }
        if (theirs && LeaveOut((uint8_t*)pair[1])) { if (g_Log++ < 80) FileLog("[GL-SCENE] the other player's scene %p: plays here without this player, the camera and 47's voice", seq); pair[0] = nullptr; return; }
    }
    o_TrackOn(seq, pair, a, b);
}
uint64_t H_Begin(uint8_t* seq, uint8_t how) {
    const uintptr_t from = (uintptr_t)_ReturnAddress() - (uintptr_t)Base();
    const bool theirs = from < kBegin && from + 0x3000 > kBegin && Theirs(kSceneMs);
    { std::lock_guard<std::mutex> l(g_Mx); if (theirs) g_Theirs.insert(seq); else g_Theirs.erase(seq); g_Any = !g_Theirs.empty(); }
    const uint8_t bars = seq[0x170]; if (theirs) seq[0x170] = 0;
    const bool before = std::exchange(t_TheirScene, theirs); const uint64_t r = o_Begin(seq, how); t_TheirScene = before; if (theirs) seq[0x170] = bars;
    if (!how) SequenceBegan(seq);
    return r;
}
void H_Limit(uint8_t* box) {
    if (Theirs(kSceneMs)) { if (g_Log++ < 80) FileLog("[GL-SCENE] the other player's scene holds its own player only: controls stay free here"); return; }
    o_Limit(box);
}
void Quiet(uint32_t res) {
    if ((int32_t)res < 0 || !Theirs(kTalkMs)) return;
    if (g_Log++ < 80) FileLog("[GL-SCENE] 47 speaks in the other player's talk: silent here (line %x)", res);
    std::lock_guard<std::mutex> l(g_Mx); g_Quiet[res] = GetTickCount64();
}
uint32_t LineOf(uint8_t* e) {
    __try {
        uint8_t* c = *(uint8_t**)(e + 0x88); if (!c) return ~0u;
        const uint8_t* vt = *(const uint8_t* const*)c; const bool role = vt == Base() + kRoleVt || vt == Base() + kRole2Vt;
        return role || IsHero(*(const ZEntityRef*)(e + 0x80)) ? *(const uint32_t*)(e + 0x94) : ~0u;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return ~0u; }
}
void H_Speak(uint8_t* e) { Quiet(LineOf(e)); o_Speak(e); }
uint32_t H_Role(uint8_t* c, uint32_t* res, void* who, void* how, uint8_t cut) { Quiet(*res); return o_Role(c, res, who, how, cut); }
uint32_t H_Role2(uint8_t* c, uint32_t* res, void* who, void* how, uint8_t cut) { Quiet(*res); return o_Role2(c, res, who, how, cut); }
void* H_PlayRes(void* emitter, void* out, uint32_t* res, uint32_t a, void* b, uint32_t c, uint8_t d) {
    const bool was = t_Quiet;
    { std::lock_guard<std::mutex> l(g_Mx); const auto q = g_Quiet.find(*res); t_Quiet = q != g_Quiet.end() && GetTickCount64() - q->second < 5000; if (q != g_Quiet.end()) g_Quiet.erase(q); }
    void* r = o_PlayRes(emitter, out, res, a, b, c, d); t_Quiet = was; return r;
}
uint32_t H_PlayLine(void* m, void* a, const uint8_t* object, uint32_t b, uint32_t c, void* d, uint32_t e) {
    const uint64_t id = *(const uint64_t*)(object + 8); bool set = t_Quiet;
    { std::lock_guard<std::mutex> l(g_Mx); if (t_Quiet) g_Muted.insert(id); else set = g_Muted.erase(id) != 0; }
    if (set) g_Volume(id, ~0ull, t_Quiet ? 0.f : 1.f);
    return o_PlayLine(m, a, object, b, c, d, e);
}
}
void SceneLocalUse(uint64_t ms) { std::lock_guard<std::mutex> l(g_Mx); g_Uses.mine = ms; }
void ScenePeerUse(uint64_t ms) { std::lock_guard<std::mutex> l(g_Mx); g_Uses.theirs = ms; }
void SceneLeaving() { std::lock_guard<std::mutex> l(g_Mx); g_Uses.leaving = true; }
bool SceneTheirsRunning() { return t_TheirScene; }
bool SceneStep(const void* seq) { if (!g_Any) return std::exchange(t_TheirScene, false); std::lock_guard<std::mutex> l(g_Mx); return std::exchange(t_TheirScene, g_Theirs.count(seq) != 0); }
void SceneStepped(bool before) { t_TheirScene = before; }
void SceneShareClear() { std::lock_guard<std::mutex> l(g_Mx); g_Uses = {}; g_Theirs.clear(); g_Quiet.clear(); g_Muted.clear(); g_Any = false; }
bool InstallSceneShare() {
    g_Volume = (VolumeFn)GetProcAddress(GetModuleHandleA(nullptr), "?SetGameObjectOutputBusVolume@SoundEngine@AK@@YA?AW4AKRESULT@@_K0M@Z");
    const bool scenes = (o_TrackOn = (TrackOnFn)InstallNearHook(kTrackOn, kTrackOnPro, sizeof kTrackOnPro, (void*)&H_TrackOn)) && (o_Begin = (BeginFn)InstallNearHook(kBegin, kBeginPro, sizeof kBeginPro, (void*)&H_Begin));
    const bool free = (o_Limit = (LimitFn)InstallNearHook(kLimit, kLimitPro, sizeof kLimitPro, (void*)&H_Limit)) != nullptr;
    const bool voice = g_Volume && (o_PlayLine = (PlayLineFn)InstallNearHook(kPlayLine, kPlayLinePro, sizeof kPlayLinePro, (void*)&H_PlayLine)) && (o_PlayRes = (PlayResFn)InstallNearHook(kPlayRes, kPlayResPro, sizeof kPlayResPro, (void*)&H_PlayRes))
        && (o_Speak = (SpeakFn)InstallNearHook(kSpeak, kSpeakPro, sizeof kSpeakPro, (void*)&H_Speak)) && (o_Role = (RoleFn)InstallNearHook(kRole, kRolePro, sizeof kRolePro, (void*)&H_Role)) && (o_Role2 = (RoleFn)InstallNearHook(kRole2, kRolePro, sizeof kRolePro, (void*)&H_Role2));
    FileLog("[GL-SCENE] scenes %s, controls %s, 47's voice %s", scenes ? "ready" : "NOT FOUND", free ? "ready" : "NOT FOUND", voice ? "ready" : "NOT FOUND");
    return scenes && free && voice;
}
}
