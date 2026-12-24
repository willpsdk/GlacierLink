#include "SharedWorld.h"
#include "GameAddress.h"
#include "SharedWorldLogic.h"
#include "EntityKey.h"
#include "FileLog.h"
#include "HeroGate.h"
#include "SceneShare.h"
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace GL {
namespace {
const uint32_t kLcg = 0x29abbdc_rva;
const uint32_t kRouteVt = 0x1e32988_rva, kRouteStart = 0x626c10_rva;
const uint32_t kSelectorVt = 0x1f937e0_rva, kSelectorStart = 0x140fc60_rva;
const uint32_t kTimerNextVt = 0x1ef4588_rva, kTimerNext = 0xdca0c0_rva;
const uint32_t kTimerStart = 0xdca2a0_rva;
const uint32_t kFilterVt = 0x1e08538_rva, kFilter = 0x4d6390_rva;
const uint32_t kDrama2Vt = 0x1e25530_rva, kDrama2 = 0x56df90_rva;
const uint32_t kDramaVt = 0x1e5c3a8_rva, kDrama = 0x7c2230_rva;
const uint32_t kZoneVt = 0x1de3628_rva, kZoneSet = 0x322e80_rva, kZoneStart = 0x322da0_rva;
constexpr size_t kMaxActors = 512;

uint8_t* Base() { static uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr); return b; }
std::mutex g_Mx;
std::atomic<uint64_t> g_Seed{0};
std::unordered_map<uint64_t, uint32_t> g_Rolls;
std::atomic<uint32_t> g_Routes{0}, g_RouteFixed{0}, g_RouteProvider{0}, g_TimerRolls{0}, g_Selectors{0}, g_Filters{0}, g_DramaRolls{0}, g_Faults{0};

uint64_t KeyOf(void* impl) {
    __try {
        ZEntityRef r; return EntityOf(impl, r) ? EntityKey(r) : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return 0; }
}
uint32_t RollCount(uint64_t key) { std::lock_guard l(g_Mx); auto it = g_Rolls.find(key); return it == g_Rolls.end() ? 0 : it->second; }
void NoteRoll(uint64_t key) { std::lock_guard l(g_Mx); ++g_Rolls[key]; }

template <class F> bool WithShared(uint64_t key, F&& fn) {
    const uint64_t seed = g_Seed.load(); if (!seed || !key) { fn(); return false; }
    volatile LONG* lcg = (volatile LONG*)(Base() + kLcg);
    const LONG s = (LONG)SharedWorld::Roll(seed, key, RollCount(key));
    const LONG old = InterlockedExchange(lcg, s);
    fn();
    const bool drew = *lcg != s; InterlockedExchange(lcg, old);
    if (drew) NoteRoll(key);
    return drew;
}

using StartFn = void (*)(void*, void*, void*, void*);
StartFn o_Route = nullptr, o_Selector = nullptr, o_Drama2 = nullptr, o_Drama = nullptr;
void hk_Route(void* self, void* a, void* b, void* c) {
    const uint64_t seed = g_Seed.load(), key = seed ? KeyOf(self) : 0;
    if (!key) { o_Route(self, a, b, c); return; }
    uint8_t* p = (uint8_t*)self; uint32_t* nSeed = (uint32_t*)(p + 0x18);
    const bool own = *nSeed != 0xFFFFFFFFu; const bool provider = *(void**)(p + 0x28) != nullptr;
    if (own) { ++g_RouteFixed; o_Route(self, a, b, c); }
    else {
        *nSeed = SharedWorld::NoMinusOne(SharedWorld::Roll(seed, key, 0));
        o_Route(self, a, b, c);
        *nSeed = 0xFFFFFFFFu;
    }
    if (provider) ++g_RouteProvider;
    const uint32_t n = ++g_Routes;
    if (n <= 300) {
        const int cnt = std::clamp(*(int*)(p + 0x30), 1, 16); char o[52] = {}; int at = 0;
        for (int i = 0; i < cnt; ++i) at += snprintf(o + at, sizeof o - at, "%d ", p[0x35 + i]);
        FileLog("[GL-RND] route key=%016llx order=%s%s%s", (unsigned long long)key, o, own ? "(level seed)" : "", provider ? "(seed entity)" : "");
    }
}
void hk_Selector(void* self, void* a, void* b, void* c) { if (WithShared(g_Seed ? KeyOf(self) : 0, [&] { o_Selector(self, a, b, c); })) ++g_Selectors; }
void hk_Drama2(void* self, void* a, void* b, void* c) { if (WithShared(g_Seed ? KeyOf((uint8_t*)self - 0x20) : 0, [&] { o_Drama2(self, a, b, c); })) ++g_DramaRolls; }
void hk_Drama(void* self, void* a, void* b, void* c) { if (WithShared(g_Seed ? KeyOf((uint8_t*)self - 0x20) : 0, [&] { o_Drama(self, a, b, c); })) ++g_DramaRolls; }
using NextFn = float (*)(void*); NextFn o_TimerNext = nullptr;
float hk_TimerNext(void* self) { float r = 0; if (WithShared(g_Seed ? KeyOf((uint8_t*)self - 0x18) : 0, [&] { r = o_TimerNext(self); })) ++g_TimerRolls; return r; }
StartFn o_TimerStart = nullptr;
void hk_TimerStart(void* self, void* a, void* b, void* c) { if (WithShared(g_Seed ? KeyOf(self) : 0, [&] { o_TimerStart(self, a, b, c); })) ++g_TimerRolls; }

struct ActorRef { uint64_t Ref, Actor; };
uint64_t SortActors(void* arr) {
    __try {
        uint64_t* t = (uint64_t*)arr; ActorRef *b, *e;
        if (t[2] >> 62 & 1) { b = (ActorRef*)t; e = b + (t[2] & 0xff); } else { b = (ActorRef*)t[0]; e = (ActorRef*)t[1]; }
        const size_t n = e - b; if (!b || n < 2 || n > kMaxActors) return 0;
        static thread_local std::pair<uint64_t, ActorRef> tmp[kMaxActors];
        for (size_t i = 0; i < n; ++i) {
            const uint64_t k = b[i].Ref ? EntityKey(*(const ZEntityRef*)&b[i].Ref) : 0; if (!k) return 0;
            tmp[i].first = k; tmp[i].second = b[i];
        }
        std::sort(tmp, tmp + n, [](const auto& x, const auto& y) { return x.first < y.first; });
        uint64_t h = SharedWorld::kStart;
        for (size_t i = 0; i < n; ++i) { b[i] = tmp[i].second; h = SharedWorld::Mix(h, tmp[i].first); }
        return h;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return 0; }
}
StartFn o_Filter = nullptr;
void hk_Filter(void* self, void* arr, void* b, void* c) { if (WithShared(g_Seed ? SortActors(arr) : 0, [&] { o_Filter(self, arr, b, c); })) ++g_Filters; }

struct Zone { uint8_t* obj = nullptr; bool own = false, peer = false, alone = false; };
std::unordered_map<uint64_t, Zone> g_Zones; std::unordered_map<void*, uint64_t> g_ZoneKey;
std::vector<std::pair<uint64_t, bool>> g_ZoneOut;
bool g_ZonesOn = false, g_Active = false; uint64_t g_LastPoll = 0; uint32_t g_ZoneTx = 0, g_ZoneRx = 0, g_ZoneUnknown = 0, g_ZoneLines = 0;
using ZoneSetFn = void (*)(void*, uint8_t); ZoneSetFn o_ZoneSet = nullptr;
bool IsZone(const void* o) { __try { return o && *(const uint8_t* const*)o == Base() + kZoneVt; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool Hitman(const uint8_t* z) { return z[0x80] != 0; }
bool Registered(const uint8_t* z) { return (z[0xc1] & 4) != 0; }
bool Occupied(const uint8_t* z) { return (z[0xc1] & 2) != 0; }
bool AloneSeh(uint8_t* z) { __try { ZEntityRef r; return EntityOf(z, r) && HeroGateOnly(r); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void AddZone(uint8_t* z) {
    const uint64_t key = IsZone(z) ? KeyOf(z) : 0; if (!key) return;
    std::lock_guard l(g_Mx); Zone& s = g_Zones[key]; if (s.obj != z) { s.obj = z; s.own = Occupied(z); s.alone = AloneSeh(z); } g_ZoneKey[z] = key;
}
StartFn o_ZoneStart = nullptr;
void hk_ZoneStart(void* self, void* a, void* b, void* c) { AddZone((uint8_t*)self); o_ZoneStart(self, a, b, c); }

void hk_ZoneSet(void* self, uint8_t on) {
    uint8_t* z = (uint8_t*)self;
    if (!IsZone(z) || !Hitman(z)) { o_ZoneSet(self, on); return; }
    uint8_t want = on;
    {
        std::lock_guard l(g_Mx); auto k = g_ZoneKey.find(self);
        if (k != g_ZoneKey.end()) {
            Zone& s = g_Zones[k->second]; s.obj = z;
            if (s.own != (on != 0)) { s.own = on != 0; if (g_Active && !s.alone) g_ZoneOut.emplace_back(k->second, s.own); }
            want = SharedWorld::ZoneState(s.own, s.peer && g_Active, Registered(z));
        }
    }
    o_ZoneSet(self, want);
}
void Apply(uint64_t key) {
    uint8_t* z; bool own, peer;
    { std::lock_guard l(g_Mx); auto it = g_Zones.find(key); if (it == g_Zones.end()) return; z = it->second.obj; own = it->second.own; peer = it->second.peer && g_Active; }
    if (!IsZone(z) || KeyOf(z) != key) { std::lock_guard l(g_Mx); g_Zones.erase(key); g_ZoneKey.erase(z); return; }
    if (!Registered(z)) return;
    const uint8_t want = SharedWorld::ZoneState(own, peer, true);
    if (Occupied(z) == (want != 0)) return;
    const bool was = GhostApplying(); GhostSetApplying(!own); o_ZoneSet(z, want); GhostSetApplying(was);
}

uint8_t* EmitJmp(uint8_t* p, const void* to) { p[0] = 0xFF; p[1] = 0x25; std::memset(p + 2, 0, 4); std::memcpy(p + 6, &to, 8); return p + 14; }
bool SwapSlot(const char* name, uint32_t vt, int slot, uint32_t expect, void* hook, void** orig) {
    void** s = (void**)(Base() + vt) + slot; DWORD old;
    if (*s != Base() + expect) { FileLog("[GL-RND] %s: unexpected code, left alone", name); return false; }
    *orig = *s; if (!VirtualProtect(s, 8, PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(s, hook); VirtualProtect(s, 8, old, &old); return true;
}
bool Detour(const char* name, uint32_t rva, const uint8_t* expect, size_t n, const uint8_t* moved, size_t movedLen, void* hook, void** orig) {
    uint8_t* p = Base() + rva; if (std::memcmp(p, expect, n)) { FileLog("[GL-RND] %s: unexpected code, left alone", name); return false; }
    uint8_t* t = (uint8_t*)VirtualAlloc(nullptr, 4096, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE); if (!t) return false;
    std::memcpy(t, moved, movedLen); EmitJmp(t + movedLen, p + n); *orig = t;
    DWORD old; if (!VirtualProtect(p, n, PAGE_EXECUTE_READWRITE, &old)) { VirtualFree(t, 0, MEM_RELEASE); return false; }
    uint8_t buf[32]; std::memset(buf, 0x90, sizeof buf); EmitJmp(buf, hook); std::memcpy(p, buf, n);
    VirtualProtect(p, n, old, &old); FlushInstructionCache(GetCurrentProcess(), p, n); return true;
}
}

void InstallSharedWorld(bool dice, bool zones) {
    int ok = 0;
    __try {
        if (dice) {
            ok += SwapSlot("route", kRouteVt, 11, kRouteStart, (void*)&hk_Route, (void**)&o_Route);
            ok += SwapSlot("selector", kSelectorVt, 11, kSelectorStart, (void*)&hk_Selector, (void**)&o_Selector);
            ok += SwapSlot("timer interval", kTimerNextVt, 5, kTimerNext, (void*)&hk_TimerNext, (void**)&o_TimerNext);
            ok += SwapSlot("actor pick", kFilterVt, 2, kFilter, (void*)&hk_Filter, (void**)&o_Filter);
            ok += SwapSlot("drama 2", kDrama2Vt, 4, kDrama2, (void*)&hk_Drama2, (void**)&o_Drama2);
            ok += SwapSlot("drama", kDramaVt, 4, kDrama, (void*)&hk_Drama, (void**)&o_Drama);
            uint8_t exp[15] = { 0x40,0x53,0x48,0x83,0xEC,0x60,0x8B,0x05,0x34,0x84,0xBB,0x02,0x48,0x8B,0xD9 };
            int32_t away; std::memcpy(&away, Base() + kTimerStart + 8, 4); std::memcpy(exp + 8, &away, 4);
            uint8_t mv[21] = { 0x40,0x53,0x48,0x83,0xEC,0x60,0x48,0xB8,0,0,0,0,0,0,0,0,0x8B,0x00,0x48,0x8B,0xD9 };
            const void* state = Base() + kTimerStart + 12 + away; std::memcpy(mv + 8, &state, 8);
            ok += Detour("timer start", kTimerStart, exp, sizeof exp, mv, sizeof mv, (void*)&hk_TimerStart, (void**)&o_TimerStart);
        }
        if (zones) {
            static const uint8_t exp[16] = { 0x40,0x53,0x48,0x83,0xEC,0x30,0x48,0x8B,0xD9,0x0F,0xB6,0x89,0xC1,0x00,0x00,0x00 };
            g_ZonesOn = Detour("zones", kZoneSet, exp, sizeof exp, exp, sizeof exp, (void*)&hk_ZoneSet, (void**)&o_ZoneSet) && SwapSlot("zone start", kZoneVt, 6, kZoneStart, (void*)&hk_ZoneStart, (void**)&o_ZoneStart);
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-RND] install faulted"); }
    FileLog("settings: coop_shared_dice=%d (%d of 7 hooks) coop_shared_zones=%d (%s)", (int)dice, ok, (int)zones, g_ZonesOn ? "hooked" : "off");
}
void SharedDiceArm(uint64_t seed) {
    { std::lock_guard l(g_Mx); g_Rolls.clear(); }
    g_Seed = seed; g_Routes = g_RouteFixed = g_RouteProvider = g_TimerRolls = g_Selectors = g_Filters = g_DramaRolls = 0;
    FileLog("[GL-RND] shared seed for this level: %016llx%s", (unsigned long long)seed, seed ? "" : " (none: the game's own random numbers)");
}
void SharedWorldOnEntity(const void* ref) {
    if (!g_ZonesOn || !ref) return;
    __try {
        const ZEntityRef& r = *(const ZEntityRef*)ref; if (!r) return;
        uint8_t* z = (uint8_t*)r.GetEntity(); if (!IsZone(z)) return;
        const uint64_t key = EntityKey(r); if (!key) return;
        const bool inside = Occupied(z);
        std::lock_guard l(g_Mx); Zone& s = g_Zones[key]; if (s.obj != z) { s.obj = z; s.own = inside; s.alone = HeroGateOnly(r); } g_ZoneKey[z] = key;
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; }
}
void SharedWorldClearScene() { std::lock_guard l(g_Mx); g_Zones.clear(); g_ZoneKey.clear(); g_ZoneOut.clear(); g_Rolls.clear(); g_Active = false; }
void SharedZonesTick(bool active, uint64_t nowUs, const ZoneSendFn& send) {
    if (!g_ZonesOn) return;
    std::vector<std::pair<uint64_t, bool>> out; std::vector<uint64_t> apply;
    {
        std::lock_guard l(g_Mx);
        if (active && !g_Active) {
            g_ZoneOut.clear(); for (auto& [k, z] : g_Zones) if (z.own && !z.alone) g_ZoneOut.emplace_back(k, true);
            size_t n = 0, alone = 0; for (auto& [k, z] : g_Zones) if (IsZone(z.obj) && Hitman(z.obj)) { ++n; alone += z.alone; }
            FileLog("[GL-ZONE] %zu zones in this level, %zu react to a player, %zu of them only to the one inside, %zu occupied here", g_Zones.size(), n, alone, g_ZoneOut.size());
        }
        if (!active && g_Active) for (auto& [k, z] : g_Zones) if (z.peer) { z.peer = false; apply.push_back(k); }
        g_Active = active;
        if (active) out.swap(g_ZoneOut);
        if (active && nowUs - g_LastPoll > 250000) { g_LastPoll = nowUs; for (auto& [k, z] : g_Zones) if (z.peer) apply.push_back(k); }
    }
    for (auto& [k, on] : out) { send(k, on); ++g_ZoneTx; if (++g_ZoneLines <= 400) FileLog("[GL-ZONE] tx key=%016llx %s", (unsigned long long)k, on ? "occupied" : "empty"); }
    for (uint64_t k : apply) Apply(k);
}
void SharedZonesOnPeer(uint64_t key, bool on) {
    if (!g_ZonesOn) return; ++g_ZoneRx;
    {
        std::lock_guard l(g_Mx); auto it = g_Zones.find(key);
        if (it == g_Zones.end()) { ++g_ZoneUnknown; FileLog("[GL-ZONE] rx key=%016llx: no such zone here", (unsigned long long)key); return; }
        it->second.peer = on;
    }
    if (++g_ZoneLines <= 400) FileLog("[GL-ZONE] rx key=%016llx %s", (unsigned long long)key, on ? "occupied" : "empty");
    Apply(key);
}
void SharedWorldLogStats() {
    FileLog("[GL-RND] routes %u (level seed %u, seed entity %u) timers %u selectors %u actor picks %u drama %u faults %u | zones %zu tx %u rx %u unknown %u",
            g_Routes.load(), g_RouteFixed.load(), g_RouteProvider.load(), g_TimerRolls.load(), g_Selectors.load(), g_Filters.load(), g_DramaRolls.load(), g_Faults.load(),
            g_Zones.size(), g_ZoneTx, g_ZoneRx, g_ZoneUnknown);
}
}
