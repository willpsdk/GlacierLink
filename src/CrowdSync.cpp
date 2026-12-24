#include "CrowdSync.h"
#include "ContractEvents.h"
#include "GameAddress.h"
#include "CrowdLogic.h"
#include "EnginePatch.h"
#include "EntityKey.h"
#include "FileLog.h"
#include "Perf.h"
#include "SafeMem.h"
#include "WeaponReplay.h"
#include <Windows.h>
#include <cmath>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "Glacier/ZActor.h"
#include "Glacier/ZEntity.h"

namespace GL {
namespace {
const uint32_t kUpdate = 0xef9d70_rva, kKill = 0xee9c00_rva, kHit = 0xee9d00_rva, kLeave = 0xedd070_rva, kMove = 0xee9ff0_rva;
constexpr uint8_t kUpdateIs[16] = { 0x40,0x53,0x57,0x48,0x81,0xec,0xb8,0,0,0,0x48,0x8b,0xfa,0x48,0x8b,0xd9 };
constexpr uint8_t kKillIs[15] = { 0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xec,0x30 };
constexpr uint8_t kHitIs[16] = { 0x48,0x89,0x5c,0x24,0x08,0x57,0x48,0x83,0xec,0x20,0x48,0x8b,0xfa,0x48,0x8b,0xd9 };
using UpdateFn = void (*)(uint8_t*, void*);
using KillFn = void (*)(uint8_t*, uint32_t, char);
using HitFn = uint64_t (*)(uint8_t*, uint8_t*);
UpdateFn g_UpdateOrig = nullptr; KillFn g_KillOrig = nullptr; HitFn g_HitOrig = nullptr;
bool g_Installed = false; volatile bool g_On = false;
thread_local const uint8_t* t_Hit = nullptr; thread_local bool t_Replay = false;

struct Death { CrowdDeathPayload p; uint8_t* crowd; };
std::mutex g_Mx;
std::vector<Death> g_Out; std::vector<CrowdDeathPayload> g_In;
struct Known { uint64_t key = 0, looked = 0; std::unordered_map<uint16_t, uint64_t> dead; };
std::unordered_map<uint8_t*, Known> g_Crowds;
uint32_t g_Seq = 0, g_Tx = 0, g_Rx = 0, g_Applied = 0, g_Moved = 0, g_NoCrowd = 0, g_Faults = 0;

uint8_t* Base() { static uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr); return b; }
int KindOf(const uint8_t* st) { return st[0x20] >> 2; }
bool Stand(const uint8_t* st) { return (st[0x20] & 2) != 0; }

struct Frame { float ax[3], ay[3], az[3], o[3], half[2]; };
bool ReadFrame(const uint8_t* crowd, Frame& f) {
    const uint8_t* m = RdPtr<uint8_t>(crowd, 0x390); if (!MemOk(m, 0xf0)) return false;
    std::memcpy(f.ax, m + 0xa0, 12); std::memcpy(f.ay, m + 0xb0, 12); std::memcpy(f.az, m + 0xc0, 12); std::memcpy(f.o, m + 0xd0, 12); std::memcpy(f.half, m + 0xe0, 8);
    f.half[0] *= .5f; f.half[1] *= .5f; return true;
}
void ToWorld(const Frame& f, const float* l, float* w) { const float x = l[0] - f.half[0], y = l[1] - f.half[1]; for (int i = 0; i < 3; ++i) w[i] = f.ax[i] * x + f.ay[i] * y + f.az[i] * l[2] + f.o[i]; }
void ToLocal(const Frame& f, const float* w, float* l) {
    const float d[3] = { w[0] - f.o[0], w[1] - f.o[1], w[2] - f.o[2] };
    l[0] = d[0] * f.ax[0] + d[1] * f.ax[1] + d[2] * f.ax[2] + f.half[0]; l[1] = d[0] * f.ay[0] + d[1] * f.ay[1] + d[2] * f.ay[2] + f.half[1]; l[2] = d[0] * f.az[0] + d[1] * f.az[1] + d[2] * f.az[2];
}
bool People(const uint8_t* crowd, const uint8_t*& list, uint32_t& n) {
    if (!MemOk(crowd + 0x424, 0x20) || !Rd(crowd + 0x424, n) || !n || n > 4096) return false;
    uint64_t fl = 0; Rd(crowd + 0x438, fl); list = (fl >> 62) & 1 ? crowd + 0x428 : RdPtr<uint8_t>(crowd, 0x428);
    return MemOk(list, (size_t)n * 16);
}
uint8_t* Person(const uint8_t* list, uint32_t i) { uint8_t* a = *(uint8_t* const*)(list + i * 16 + 8); return MemOk(a, 0x1a0) ? a : nullptr; }
bool Ready(const uint8_t* crowd) { int32_t load = 0; uint8_t started = 0; return Rd(crowd + 0x3a8, load) && load == -1 && Rd(crowd + 0x3ac, started) && started && RdPtr<uint8_t>(crowd, 0x390) && RdPtr<uint8_t>(crowd, 0x550); }
uint64_t KeySeh(uint8_t* crowd) { __try { ZEntityRef r; return EntityOf(crowd, r) ? EntityKey(r) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Faults; return 0; } }
int IndexOf(const uint8_t* crowd, const uint8_t* who) {
    const uint8_t* list; uint32_t n; if (!People(crowd, list, n)) return -1;
    for (uint32_t i = 0; i < n; ++i) if (*(uint8_t* const*)(list + i * 16 + 8) == who) return (int)i;
    return -1;
}
int StandInDown(const uint8_t* who) {
    const uint8_t* a = RdPtr<uint8_t>(who, 0x190); int32_t life = 0, kind = 0; if (!MemOk(a, 0x11c0) || !Rd(a + 0x1188, life) || life != 3) return 0;
    const uint8_t* h = RdPtr<uint8_t>(a, 0x11b0); return h && Rd(h + 0x78, kind) && kind >= 3 && kind <= 5 ? kind : 0;
}
int ScanStandIns(const uint8_t* list, uint32_t n, uint16_t* who, uint8_t* how, int max) {
    int found = 0;
    for (uint32_t i = 0; i < n && found < max; ++i) {
        __try {
            const uint8_t* a = *(const uint8_t* const*)(list + i * 16 + 8); if (!a) continue;
            const uint8_t* st = *(const uint8_t* const*)(a + 0x60); if (!st || !Stand(st)) continue;
            const uint8_t* actor = *(const uint8_t* const*)(a + 0x190); if (!actor || *(const int32_t*)(actor + 0x1188) != 3) continue;
            const uint8_t* h = *(const uint8_t* const*)(actor + 0x11b0); if (!h) continue;
            const int32_t kind = *(const int32_t*)(h + 0x78); if (kind >= 3 && kind <= 5) { who[found] = (uint16_t)i; how[found++] = kind == 3 ? 2 : 1; }
        } __except (EXCEPTION_EXECUTE_HANDLER) {}
    }
    return found;
}
void CopyHit(CrowdDeathPayload& p, const uint8_t* h) {
    if (!MemOk(h, 0x208)) return;
    std::memcpy(p.A, h + 0x30, sizeof p.A); std::memcpy(p.B, h + 0x70, sizeof p.B); std::memcpy(p.C, h + 0x170, sizeof p.C); std::memcpy(p.D, h + 0x1e0, sizeof p.D);
    p.F160 = h[0x160] & 1; p.F200 = h[0x200] & 0x30; p.HaveHit = 1;
}
void Queue(uint8_t* crowd, uint8_t* who, int idx, uint8_t how, const uint8_t* hit) {
    const uint8_t* st = RdPtr<uint8_t>(who, 0x60); Frame f; if (idx < 0 || !MemOk(st, 0x28) || !ReadFrame(crowd, f)) return;
    Death d{}; d.crowd = crowd; d.p.Index = (uint16_t)idx; d.p.How = how; float l[3]; std::memcpy(l, st, 12); ToWorld(f, l, d.p.Pos);
    if (hit) CopyHit(d.p, hit);
    std::lock_guard<std::mutex> g(g_Mx);
    uint64_t& seen = g_Crowds[crowd].dead[(uint16_t)idx]; const bool known = seen != 0; seen = GetTickCount64();
    if (!known && g_Out.size() < 128) g_Out.push_back(d);
}
void MarkDead(uint8_t* crowd, int idx) { std::lock_guard<std::mutex> g(g_Mx); g_Crowds[crowd].dead[(uint16_t)idx] = GetTickCount64(); }

void KillHook(uint8_t* who, uint32_t cause, char announce) {
    const uint8_t* st = g_On && !t_Replay ? RdPtr<uint8_t>(who, 0x60) : nullptr; const int before = MemOk(st, 0x28) ? KindOf(st) : -1;
    g_KillOrig(who, cause, announce);
    if (before < 0 || before >= 4 || KindOf(st) != 4) return;
    uint8_t* crowd = RdPtr<uint8_t>(who, 0x80); if (crowd) Queue(crowd, who, IndexOf(crowd, who), 0, t_Hit);
}
uint64_t HitHook(uint8_t* who, uint8_t* hit) { if (g_On && !t_Replay && WeaponReplayBlockNpcHit(hit)) return 1; const uint8_t* was = t_Hit; t_Hit = hit; const uint64_t r = g_HitOrig(who, hit); t_Hit = was; return r; }

int ApplySeh(uint8_t* who, uint8_t* hit, const float* to, bool quiet) {
    __try {
        if (to) ((void (*)(uint8_t*, const float*, char))(Base() + kMove))(who, to, 1);
        if (hit) g_HitOrig(who, hit); else { ((void (*)(uint8_t*))(Base() + kLeave))(who); g_KillOrig(who, 0, quiet ? 0 : 1); }
        return KindOf(*(uint8_t**)(who + 0x60)) == 4 ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
void Apply(uint8_t* crowd, const CrowdDeathPayload& p) {
    const uint8_t* list; uint32_t n; Frame f; if (!People(crowd, list, n) || !ReadFrame(crowd, f)) return;
    std::vector<Crowd::Person> all(n);
    for (uint32_t i = 0; i < n; ++i) {
        uint8_t* a = Person(list, i); const uint8_t* st = a ? RdPtr<uint8_t>(a, 0x60) : nullptr; if (!MemOk(st, 0x28)) continue;
        all[i].usable = KindOf(st) < 4 && !Stand(st) && RdPtr<uint8_t>(a, 0x88); float l[3]; std::memcpy(l, st, 12); ToWorld(f, l, all[i].pos);
    }
    const Crowd::Choice c = Crowd::Choose(all.data(), n, p.Index, p.Pos);
    if (c.index < 0) { FileLog("[GL-CROWD] a person of the crowd died in the other game, nobody left to take here"); return; }
    uint8_t* who = Person(list, (uint32_t)c.index); alignas(16) float to[4] = {}; if (c.move) { ToLocal(f, p.Pos, to); ++g_Moved; }
    alignas(16) uint8_t hit[0x240] = {};
    if (p.HaveHit) { std::memcpy(hit + 0x30, p.A, sizeof p.A); std::memcpy(hit + 0x70, p.B, sizeof p.B); std::memcpy(hit + 0x170, p.C, sizeof p.C); std::memcpy(hit + 0x1e0, p.D, sizeof p.D); hit[0x160] = p.F160; hit[0x200] = p.F200; }
    MarkDead(crowd, c.index); t_Replay = true; const int r = ApplySeh(who, p.HaveHit ? hit : nullptr, c.move ? to : nullptr, p.How == 2); t_Replay = false;
    if (r == 1) { ++g_Applied; if (p.How != 2) Events().TheirCrowd(); } else if (r < 0) ++g_Faults;
    if (g_Applied <= 40 || r != 1) FileLog("[GL-CROWD] a person of the crowd died in the other game at (%.1f,%.1f,%.1f): #%u there, #%d here (%.1f m away%s) -> %s", p.Pos[0], p.Pos[1], p.Pos[2], p.Index, c.index, c.dist,
                                           c.move ? ", moved there" : "", r == 1 ? "dead here too" : r == 0 ? "NOT KILLED (no free body)" : "FAULT");
}
void UpdateHook(uint8_t* crowd, void* time) {
    if (g_On && Ready(crowd)) {
        Perf::Scope perf(Perf::Crowd);
        uint64_t key = 0; { std::lock_guard<std::mutex> g(g_Mx); key = g_Crowds[crowd].key; }
        if (!key && (key = KeySeh(crowd))) {
            { std::lock_guard<std::mutex> g(g_Mx); g_Crowds[crowd].key = key; }
            uint32_t n = 0; Rd(crowd + 0x424, n); FileLog("[GL-CROWD] crowd key=%016llx: %u people", (unsigned long long)key, n);
        }
        std::vector<CrowdDeathPayload> mine; std::vector<uint16_t> dead; const uint64_t now = GetTickCount64();
        { std::lock_guard<std::mutex> g(g_Mx); for (size_t i = 0; i < g_In.size() && mine.size() < 8;) if (g_In[i].Crowd == key) { mine.push_back(g_In[i]); g_In.erase(g_In.begin() + i); } else ++i;
          for (const auto& [i, t] : g_Crowds[crowd].dead) dead.push_back(i); }
        for (const auto& p : mine) Apply(crowd, p);
        const uint8_t* list; uint32_t n;
        bool look = false;
        { std::lock_guard<std::mutex> g(g_Mx); Known& k = g_Crowds[crowd]; if (now - k.looked >= 250) { k.looked = now; look = true; } }
        if (look && People(crowd, list, n)) {
            uint16_t who[64]; uint8_t how[64]; const int down = ScanStandIns(list, n, who, how, 64);
            for (int i = 0; i < down; ++i) if (uint8_t* a = Person(list, who[i])) Queue(crowd, a, who[i], how[i], nullptr);
            for (const uint16_t i : dead) {
                if (i >= n) continue; uint8_t* a = Person(list, i); const uint8_t* st = a ? RdPtr<uint8_t>(a, 0x60) : nullptr; if (!MemOk(st, 0x28)) continue;
                const bool down = KindOf(st) == 4 || (Stand(st) && StandInDown(a)); std::lock_guard<std::mutex> g(g_Mx);
                auto& m = g_Crowds[crowd].dead; const auto it = m.find(i); if (it == m.end()) continue; if (down) it->second = now; else if (now - it->second > 2000) m.erase(it);
            }
        }
    }
    g_UpdateOrig(crowd, time);
}
}
bool InstallCrowdSync() {
    if (g_Installed) return true;
    const bool k = HookPrologue(kKill, kKillIs, sizeof kKillIs, (void*)&KillHook, (void**)&g_KillOrig), h = k && HookPrologue(kHit, kHitIs, sizeof kHitIs, (void*)&HitHook, (void**)&g_HitOrig);
    const bool u = h && HookPrologue(kUpdate, kUpdateIs, sizeof kUpdateIs, (void*)&UpdateHook, (void**)&g_UpdateOrig);
    FileLog("[GL-CROWD] hooks: kill %s, hit %s, update %s", k ? "ok" : "MISMATCH", h ? "ok" : "MISMATCH", u ? "ok" : "MISMATCH"); return g_Installed = u;
}
void CrowdTick(bool active, const ItemSendFn& send) {
    g_On = active && g_Installed;
    std::vector<Death> out; { std::lock_guard<std::mutex> g(g_Mx); if (!active) { g_Out.clear(); return; } out.swap(g_Out); for (auto& d : out) d.p.Crowd = g_Crowds[d.crowd].key;
        for (size_t i = 0; i < g_In.size();) if (++g_In[i].Age > 600) { g_In.erase(g_In.begin() + i); ++g_NoCrowd; } else ++i; }
    for (auto& d : out) {
        if (!d.p.Crowd) continue; d.p.Seq = ++g_Seq; d.p.Age = 0; send(PacketType::CrowdDeath, &d.p, sizeof d.p, true);
        if (++g_Tx <= 40) FileLog("[GL-CROWD] a person of the crowd died here: #%u at (%.1f,%.1f,%.1f), %s -> sent", d.p.Index, d.p.Pos[0], d.p.Pos[1], d.p.Pos[2], d.p.How == 1 ? "stand-in killed" : d.p.How == 2 ? "stand-in knocked out" : d.p.HaveHit ? "by a hit" : "no hit");
    }
}
void CrowdOnPacket(const uint8_t* body, size_t len) {
    if (len < sizeof(CrowdDeathPayload)) return; CrowdDeathPayload p; std::memcpy(&p, body, sizeof p); p.Age = 0; ++g_Rx;
    if (!Crowd::Sane(p)) { ++g_Faults; FileLog("[GL-CROWD] rx: numbers out of range, dropped"); return; }
    std::lock_guard<std::mutex> g(g_Mx); if (g_On && g_In.size() < 128) g_In.push_back(p);
}
void CrowdOnClearScene() {
    g_On = false; std::lock_guard<std::mutex> g(g_Mx);
    if (g_Tx || g_Rx) FileLog("[GL-CROWD] clear scene: deaths sent %u, received %u, applied %u (%u moved), crowd not running here %u, faults %u", g_Tx, g_Rx, g_Applied, g_Moved, g_NoCrowd, g_Faults);
    g_Out.clear(); g_In.clear(); g_Crowds.clear(); g_Tx = g_Rx = g_Applied = g_Moved = g_NoCrowd = g_Faults = 0;
}
}
