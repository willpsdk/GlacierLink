#include "SetPieces.h"
#include "SetPieceLogic.h"
#include "GhostSync.h"
#include "HeroGate.h"
#include "SceneShare.h"
#include "NpcSync.h"
#include "EntityKey.h"
#include "FileLog.h"
#include "GameAddress.h"
#include "Globals.h"
#include <Glacier/ZAction.h>
#include <mutex>
#include <unordered_set>
#include <vector>

namespace GL {
namespace {
const uint32_t kActVt = 0x1e0d6a0_rva, kInteractVt = 0x1d79b50_rva, kGenericVt = 0x1d79fd0_rva, kPickVt = 0x1e56d70_rva, kContextVt = 0x1e4b3b8_rva, kZoneVt = 0x1e4cd50_rva;
const uint32_t kQuery = 0xf19a30_rva, kActorId = 0x4634020_rva, kIActorId = 0x4633f18_rva, kIActorType = 0x46345a8_rva;
constexpr uint32_t kOnActor = 0x25d7edd4u, kAssigned = 0xc30f6cafu;
constexpr uint64_t kPickers[] = { 0x747d6198fef20715ull, 0xcfa4817dca29602dull, 0x0a397fe372402f66ull };
using QueryFn = void*(*)(void*, const void*); using AssignFn = void(*)(void*, uint32_t, uint64_t, void**);
thread_local bool t_Giving = false;
enum class What : uint8_t { None, Act, Hand, Pick, Context, Zone };

std::recursive_mutex g_Mu;
std::unordered_map<uint64_t, ZEntityRef> g_Ref;
std::unordered_set<const void*> g_Roots;
std::unordered_map<uint64_t, uint64_t> g_Theirs;
std::vector<PinEventPayload> g_Out;
SetPiece::Uses g_Uses; SetPiece::Echo g_Echo; SetPiece::Hands g_Hands; SetPiece::Zones g_Zones;
bool g_Host = false; uint32_t g_Tx = 0, g_Rx = 0, g_Done = 0, g_Unknown = 0, g_Faults = 0, g_Quiet = 0, g_Lines = 0;

uint8_t* Exe(uint32_t rva) { return (uint8_t*)GetModuleHandleA(nullptr) + rva; }
bool Say() { return g_Lines++ < 300; }
uint64_t Now() { return GetTickCount64(); }

What KindSeh(const ZEntityRef& e, uint64_t* id) {
    __try {
        uint8_t* o = (uint8_t*)e.GetEntity(); if (!o) return What::None;
        const uint8_t* vt = *(uint8_t* const*)o;
        const What w = vt == Exe(kActVt) ? What::Act : vt == Exe(kInteractVt) || vt == Exe(kGenericVt) ? What::Hand : vt == Exe(kPickVt) ? What::Pick : vt == Exe(kContextVt) ? What::Context : vt == Exe(kZoneVt) ? What::Zone : What::None;
        if (w == What::Pick) { const auto* t = e->GetType(); *id = t ? t->m_nEntityID : 0; for (uint64_t k : kPickers) if (k == *id) return w; return What::None; }
        return w;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return What::None; }
}
bool KeySeh(const ZEntityRef& e, uint64_t* key) { __try { *key = EntityKey(e); return *key != 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
int ParentsSeh(const ZEntityRef& e, const void* (&out)[7]) {
    int n = 0;
    __try { ZEntityRef c = e; for (; n < 7; ++n) { c = c.GetLogicalParent(); if (!c) break; out[n] = c.GetEntity(); if (!out[n]) break; } } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return n;
}
bool InSetPiece(const ZEntityRef& e) { const void* up[7]; const int n = ParentsSeh(e, up); for (int i = 0; i < n; ++i) if (g_Roots.count(up[i])) return true; return false; }
const void* Parent(const ZEntityRef& e) { const void* up[7]; return ParentsSeh(e, up) > 0 ? up[0] : nullptr; }
bool FireSeh(const ZEntityRef& e, uint32_t pin) { __try { ZObjectRef none; e.SignalOutputPin(pin, none); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
uint64_t PickedSeh(const ZObjectRef& d) { __try { const uint64_t* raw = (const uint64_t*)&d; if (raw[0] != (uint64_t)Exe(kIActorType) || !raw[1]) return 0; return *(const uint64_t*)raw[1]; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
bool GivePickSeh(const ZEntityRef& e, uint64_t actor) {
    __try {
        uint64_t ref[2] = { actor, (uint64_t)((QueryFn)Exe(kQuery))((void*)actor, Exe(kIActorId)) }; if (!ref[1]) return false;
        uint64_t raw[2] = { (uint64_t)Exe(kIActorType), (uint64_t)ref };
        e.SignalOutputPin(kOnActor, *(const ZObjectRef*)raw); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
int GiveJobSeh(const ZEntityRef& e, uint64_t actor) {
    __try {
        uint8_t* c = (uint8_t*)e.GetEntity(); if (!c || *(uint8_t**)c != Exe(kContextVt)) return -1;
        if (!*(uint64_t*)(c + 0x48)) return 0;
        if (*(uint64_t*)(c + 0x40) == actor) return 2;
        uint8_t* a = (uint8_t*)((QueryFn)Exe(kQuery))((void*)actor, Exe(kActorId)); if (!a || !*(uint32_t**)(a + 0x500)) return -1;
        void* where = *(void**)(c + 0x20);
        *(uint64_t*)(c + 0x40) = actor; *(void**)(c + 0x48) = a;
        ((AssignFn)(*(void***)c)[20])(c, **(uint32_t**)(a + 0x500), *(uint32_t*)(c + 0x38), &where); return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
const char* ZoneWord(uint32_t pin) { return pin == SetPiece::kEntering ? "goes into" : pin == SetPiece::kEntered ? "is in" : pin == SetPiece::kLooping ? "stays in" : pin == SetPiece::kLeaving ? "leaves" : "has left"; }
void Queue(uint8_t cat, uint64_t key, uint32_t pin, uint32_t data) { if (g_Out.size() < 256) g_Out.push_back(PinEventPayload{ cat, 0, key, pin, data }); }
uint64_t RefOf(uint64_t npc) { ZEntityRef r; return NpcSyncActorRef(npc, r) ? *(uint64_t*)&r : 0; }
bool Apply(uint64_t key, uint64_t npc, bool context) {
    const auto i = g_Ref.find(key); if (i == g_Ref.end() || !i->second) { ++g_Unknown; return false; }
    const uint64_t actor = RefOf(npc); if (!actor) { ++g_Unknown; if (Say()) FileLog("[GL-SETP] the other game sends NPC %016llx to %016llx: not known here", (unsigned long long)npc, (unsigned long long)key); return false; }
    GhostSetApplying(true); t_Giving = true; const int r = context ? GiveJobSeh(i->second, actor) : GivePickSeh(i->second, actor) ? 1 : -1; t_Giving = false; GhostSetApplying(false);
    if (r < 0) ++g_Faults; else if (r) ++g_Done;
    if (Say()) FileLog("[GL-SETP] NPC %016llx goes to %016llx, as in the other game: %s", (unsigned long long)npc, (unsigned long long)key, r == 1 ? "given the job here too" : r == 2 ? "already the same one" : r == 0 ? "nobody sent here yet, waiting" : "FAULT");
    return r > 0;
}
}

bool SetPieceNative(const ZEntityRef& e) { __try { return (const void*)e.QueryInterface<ZSubaction>() == (const void*)e.GetEntity(); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void SetPieceSetHost(bool host) { g_Host = host; }
void SetPieceIndex(const ZEntityRef& e) {
    uint64_t id = 0, key = 0; const What w = KindSeh(e, &id); if (w == What::None || !KeySeh(e, &key)) return;
    std::lock_guard l(g_Mu); g_Ref.emplace(key, e);
    if (w != What::Pick && w != What::Context) return;
    const void* up[7]; const int n = ParentsSeh(e, up), at = w == What::Pick ? 1 : 0;
    if (n > at) g_Roots.insert(up[at]);
}
void SetPieceUse(const ZEntityRef& prompt, uint32_t pin) {
    std::lock_guard l(g_Mu); const uint64_t now = Now(); g_Uses.mine = now;
    if (pin == 0x003fb459u || pin == 0x5a55c687u) g_Hands.End(Parent(prompt), now); else g_Hands.Begin(Parent(prompt), now);
}
void SetPiecePeerUse() { std::lock_guard l(g_Mu); g_Uses.theirs = Now(); }
bool SetPieceOut(const ZEntityRef& e, uint32_t pin, const ZObjectRef& data, bool applying) {
    const bool pick = pin == kOnActor || pin == kAssigned, hand = SetPiece::HandPin(pin), act = SetPiece::ActPin(pin), zone = SetPiece::ZonePin(pin);
    if (!pick && !hand && !act && !zone) return false;
    uint64_t id = 0, key = 0; const What w = KindSeh(e, &id);
    if (w == What::None || (w == What::Act) != act || (w == What::Hand) != hand || (w == What::Zone) != zone || !KeySeh(e, &key)) return false;
    std::lock_guard l(g_Mu); const uint64_t now = Now(); g_Ref[key] = e;
    if (pick) {
        if (t_Giving) return false;
        const uint64_t who = PickedSeh(data); ZEntityRef r; if (who) *(uint64_t*)&r = who;
        const uint64_t npc = who ? NpcSyncKeyOf(r) : 0; if (!npc) return false;
        if (!g_Uses.PeerDecides(now, g_Host)) {
            g_Theirs.erase(key); Queue(5, key, (uint32_t)npc, (uint32_t)(npc >> 32));
            if (Say()) FileLog("[GL-SETP] NPC %016llx goes to %016llx here -> told the other game", (unsigned long long)npc, (unsigned long long)key);
            return false;
        }
        if (w == What::Pick) { ++g_Quiet; if (Say()) FileLog("[GL-SETP] this game would send NPC %016llx to %016llx: the other game decides", (unsigned long long)npc, (unsigned long long)key); return true; }
        if (const auto t = g_Theirs.find(key); t != g_Theirs.end()) { const uint64_t want = t->second; g_Theirs.erase(t); Apply(key, want, true); }
        return false;
    }
    if (applying) return false;
    if (zone) {
        if (!g_Zones.Own(key, pin)) return false;
        if (pin == SetPiece::kEntering) g_Hands.Hold(Parent(e)); else if (pin == SetPiece::kLeft) g_Hands.End(Parent(e), now);
        Queue(6, key, pin, 1);
        if (Say()) FileLog("[GL-SETP] this player %s %016llx -> sent", ZoneWord(pin), (unsigned long long)key);
        return false;
    }
    const bool mine = hand && g_Hands.Mine(Parent(e), now);
    if (!mine && !InSetPiece(e)) return false;
    if (!g_Echo.Send(key, pin, now) && !mine) return false;
    Queue(6, key, pin, mine ? 1 : 0);
    if (Say()) FileLog("[GL-SETP] %s: pin %08x of %016llx -> sent", mine ? "this player's hand" : act ? "an NPC's work" : "an NPC's hand", pin, (unsigned long long)key);
    return false;
}
void SetPieceOnPacket(const PinEventPayload& p) {
    std::lock_guard l(g_Mu); ++g_Rx; const uint64_t now = Now();
    if (p.Cat == 5) {
        if (!g_Uses.PeerDecides(now, g_Host)) return;
        const uint64_t npc = p.Pin | (uint64_t)p.Data << 32; const auto i = g_Ref.find(p.Key); uint64_t id = 0;
        const bool context = i != g_Ref.end() && KindSeh(i->second, &id) == What::Context;
        if (context && !Apply(p.Key, npc, true)) g_Theirs[p.Key] = npc; else if (!context) Apply(p.Key, npc, false);
        return;
    }
    const auto i = g_Ref.find(p.Key);
    if (i == g_Ref.end() || !i->second) { ++g_Unknown; if (Say()) FileLog("[GL-SETP] pin %08x of %016llx: not in this level", p.Pin, (unsigned long long)p.Key); return; }
    const bool zone = SetPiece::ZonePin(p.Pin);
    if (!SetPiece::HandPin(p.Pin) && !SetPiece::ActPin(p.Pin) && !zone) return;
    if (zone && !g_Zones.Theirs(p.Key, p.Pin)) { if (Say()) FileLog("[GL-SETP] the other player %s %016llx: this player is in the same spot, or it was never taken", ZoneWord(p.Pin), (unsigned long long)p.Key); return; }
    if (!g_Echo.Take(p.Key, p.Pin, now) && !p.Data) return;
    const ZEntityRef e = i->second; if (p.Data) HeroGateUsed(e, true);
    GhostSetApplying(true); const bool ok = FireSeh(e, p.Pin); GhostSetApplying(false); if (ok) ++g_Done; else ++g_Faults;
    if (zone) { if (Say()) FileLog("[GL-SETP] the other player %s %016llx -> %s", ZoneWord(p.Pin), (unsigned long long)p.Key, ok ? "the spot knows it here too" : "FAULT"); return; }
    if (Say()) FileLog("[GL-SETP] %s in the other game: pin %08x of %016llx -> %s", p.Data ? "the other player's hand" : "an NPC's work", p.Pin, (unsigned long long)p.Key, ok ? "done here too" : "FAULT");
}
void SetPiecePeerGone() {
    std::lock_guard l(g_Mu);
    for (uint64_t key : g_Zones.Free()) {
        const auto i = g_Ref.find(key); if (i == g_Ref.end() || !i->second) continue;
        const ZEntityRef e = i->second; GhostSetApplying(true); const bool ok = FireSeh(e, SetPiece::kLeaving) && FireSeh(e, SetPiece::kLeft); GhostSetApplying(false);
        if (Say()) FileLog("[GL-SETP] the other player is gone: %016llx is free again (%d)", (unsigned long long)key, (int)ok);
    }
}
void SetPieceTick(const std::function<void(const PinEventPayload&)>& send) {
    std::vector<PinEventPayload> out; { std::lock_guard l(g_Mu); out.swap(g_Out); g_Tx += (uint32_t)out.size(); }
    for (const auto& p : out) send(p);
}
void SetPieceClear() {
    std::lock_guard l(g_Mu);
    if (!g_Ref.empty()) FileLog("[GL-SETP] clear scene: %zu parts, %zu set pieces, sent %u, received %u, done here %u, unknown %u, left to the other game %u, faults %u", g_Ref.size(), g_Roots.size(), g_Tx, g_Rx, g_Done, g_Unknown, g_Quiet, g_Faults);
    g_Ref.clear(); g_Roots.clear(); g_Theirs.clear(); g_Out.clear(); g_Uses = {}; g_Echo.Clear(); g_Hands.Clear(); g_Zones.Clear(); g_Lines = 0;
}
}
