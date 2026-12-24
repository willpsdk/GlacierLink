#include "NpcBrain.h"
#include "GameAddress.h"
#include "NpcBrainLogic.h"
#include "HeroTrace.h"
#include "Link.h"
#include "AiWake.h"
#include "EntityKey.h"
#include "FileLog.h"
#include <Windows.h>
#include <Globals.h>
#include <Glacier/ZActor.h>
#include <Glacier/ZSpatialEntity.h>
#include <algorithm>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <vector>

namespace GL {
namespace {
using namespace Brain;
constexpr uint64_t kScanMs = 250, kRefreshMs = 3000, kReportMs = 10000, kStaleMs = 2 * kRefreshMs + 1000;
constexpr size_t kPerPacket = Link::PerPacket(sizeof(NpcBrainHeader), sizeof(NpcBrainEntry));
const uint32_t kActEntityVtRva = 0x1e0d6a0_rva;
static_assert(kPerPacket > 8 && kPerPacket < 256);

struct Raw { ZActor* a; NpcBrainEntry e; };
Raw g_Raw[2048];
struct Sent { NpcBrainEntry e; uint64_t ms; };
struct Got { NpcBrainEntry e; uint64_t ms; uint32_t seq; };
std::unordered_map<uint64_t, Sent> g_Sent;
std::unordered_map<uint64_t, Got> g_Host;
std::unordered_map<uint64_t, Diff> g_Logged;
std::mutex g_RxMu; std::vector<std::vector<uint8_t>> g_Rx;
uint32_t g_Seq = 0, g_Lines = 0; uint64_t g_LastScan = 0, g_LastReport = 0;

size_t Snapshot() {
    size_t out = 0;
    __try {
        auto& list = Globals::ActorManager->m_activatedActors; const size_t n = list.size(); if (n > 2048) return 0;
        for (size_t i = 0; i < n; ++i) {
            ZActor* a = list[i].m_pInterfaceRef; if (!a) continue;
            const uint64_t key = EntityKey(list[i].m_entityRef); if (!key) continue;
            ZEntityRef r = list[i].m_entityRef; auto* sp = r.QueryInterface<ZSpatialEntity>(); if (!sp) continue;
            const SMatrix m = sp->GetObjectToWorldMatrix();
            Raw& o = g_Raw[out++]; std::memset(&o, 0, sizeof o); o.a = a; o.e.Key = key; o.e.Pos[0] = m.Trans.x; o.e.Pos[1] = m.Trans.y; o.e.Pos[2] = m.Trans.z;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return out;
}
uint32_t KindOf(const void* beh) {
    static std::unordered_map<const void*, uint32_t> s_Kinds; const void* table = *(const void* const*)beh; const auto known = s_Kinds.find(table); if (known != s_Kinds.end()) return known->second;
    char name[96] = {}; HeroTrace::RttiName(beh, name, sizeof name); uint32_t h = 2166136261u; for (const char* c = name; *c; ++c) h = (h ^ (uint8_t)*c) * 16777619u; return s_Kinds[table] = h;
}
uint32_t KindSeh(const void* beh) { __try { return KindOf(beh); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
void FillBrain(void* beh, NpcBrainEntry& e) {
    __try {
        const uint8_t* base = (const uint8_t*)GetModuleHandleA(nullptr);
        e.Behaviour = KindSeh(beh);
        if (!AiWakeIsAct(beh)) return;
        uint8_t* act = *(uint8_t**)((uint8_t*)beh + 0x50); if (!act || *(const uint8_t* const*)act != base + kActEntityVtRva) return;
        const int32_t st = *(const int32_t*)(act + 0x170); e.State = st >= 0 && st <= 8 ? (uint8_t)st : 0;
        ZEntityRef r; if (EntityOf(act, r)) e.Act = EntityKey(r);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void NameOf(ZActor* a, char* o, size_t n) {
    o[0] = 0; __try { const ZString& s = a->m_sActorName; _snprintf_s(o, n, _TRUNCATE, "%.*s", (int)(s.size() < 60 ? s.size() : 60), s.c_str()); } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void Receive(uint64_t ms) {
    std::vector<std::vector<uint8_t>> rx; { std::lock_guard<std::mutex> l(g_RxMu); rx.swap(g_Rx); }
    for (const auto& b : rx) {
        NpcBrainHeader h; std::memcpy(&h, b.data(), sizeof h);
        for (size_t i = 0; i < h.Count; ++i) {
            NpcBrainEntry e; std::memcpy(&e, b.data() + sizeof h + i * sizeof e, sizeof e); if (!Valid(e)) continue;
            auto it = g_Host.find(e.Key); if (it != g_Host.end() && !NewerSeq(h.Seq, it->second.seq)) continue;
            g_Host[e.Key] = { e, ms, h.Seq };
        }
    }
}
}

void NpcBrainOnPacket(const uint8_t* body, size_t len) {
    if (!body || len < sizeof(NpcBrainHeader)) return;
    NpcBrainHeader h; std::memcpy(&h, body, sizeof h);
    if (!h.Count || h.Count > kPerPacket || len != sizeof h + h.Count * sizeof(NpcBrainEntry)) return;
    std::lock_guard<std::mutex> l(g_RxMu); if (g_Rx.size() < 128) g_Rx.emplace_back(body, body + len);
}
void NpcBrainOnClearScene() {
    { std::lock_guard<std::mutex> l(g_RxMu); g_Rx.clear(); }
    g_Sent.clear(); g_Host.clear(); g_Logged.clear(); g_Lines = 0; g_LastScan = g_LastReport = 0;
}
bool NpcBrainHostEntry(uint64_t key, NpcBrainEntry& out, uint64_t& ageMs) {
    const auto it = g_Host.find(key); if (it == g_Host.end()) return false;
    out = it->second.e; ageMs = GetTickCount64() - it->second.ms; return ageMs <= kStaleMs;
}
void NpcBrainTick(bool active, bool host, uint64_t, const std::function<void(PacketType, const void*, size_t, bool)>& send) {
    if (!active || !Globals::ActorManager) return;
    const uint64_t ms = GetTickCount64(); if (ms - g_LastScan < kScanMs) return; g_LastScan = ms;
    Receive(ms);
    const size_t n = Snapshot(); if (!n) return;
    std::unordered_map<void*, size_t> byActor; byActor.reserve(n); for (size_t i = 0; i < n; ++i) byActor[g_Raw[i].a] = i;
    AiWakeVisit([&](void* actor, void* beh) { const auto it = byActor.find(actor); if (it != byActor.end()) FillBrain(beh, g_Raw[it->second].e); });
    if (host) {
        std::vector<NpcBrainEntry> out;
        for (size_t i = 0; i < n; ++i) {
            const NpcBrainEntry& e = g_Raw[i].e; auto it = g_Sent.find(e.Key);
            if (it != g_Sent.end() && !Changed(it->second.e, e) && Dist(it->second.e.Pos, e.Pos) < 1.0f && ms - it->second.ms < kRefreshMs) continue;
            g_Sent[e.Key] = { e, ms }; out.push_back(e);
        }
        for (size_t s = 0; s < out.size(); s += kPerPacket) {
            NpcBrainHeader h{}; h.Count = (uint8_t)std::min(kPerPacket, out.size() - s); h.Seq = ++g_Seq;
            uint8_t buf[sizeof h + kPerPacket * sizeof(NpcBrainEntry)]; std::memcpy(buf, &h, sizeof h); std::memcpy(buf + sizeof h, &out[s], h.Count * sizeof(NpcBrainEntry));
            send(PacketType::NpcBrain, buf, sizeof h + h.Count * sizeof(NpcBrainEntry), false);
        }
    }
    if (ms - g_LastReport < kReportMs) return; g_LastReport = ms;
    if (host) {
        size_t beh = 0, act = 0; for (size_t i = 0; i < n; ++i) { beh += g_Raw[i].e.Behaviour != 0; act += g_Raw[i].e.Act != 0; }
        FileLog("[GL-BRAIN] host: %zu NPCs, %zu with a running behaviour, %zu in a level activity, %u packets sent", n, beh, act, g_Seq); return;
    }
    std::unordered_map<uint64_t, size_t> mine; mine.reserve(n); for (size_t i = 0; i < n; ++i) mine[g_Raw[i].e.Key] = i;
    unsigned c[(size_t)Diff::COUNT] = {}, stale = 0, shown = 0;
    for (const auto& [key, g] : g_Host) {
        if (ms - g.ms > kStaleMs) { ++stale; continue; }
        const auto it = mine.find(key); const NpcBrainEntry* m = it == mine.end() ? nullptr : &g_Raw[it->second].e;
        const Diff d = Compare(g.e, m); ++c[(size_t)d];
        const auto lg = g_Logged.find(key); const bool fresh = lg == g_Logged.end() || lg->second != d; if (!fresh) continue;
        if (d == Diff::Same) { if (lg != g_Logged.end()) g_Logged.erase(lg); continue; }
        if (shown >= 15 || g_Lines >= 400) continue;
        g_Logged[key] = d; ++shown; ++g_Lines;
        char nm[64] = "?"; if (m) NameOf(g_Raw[it->second].a, nm, sizeof nm);
        FileLog("[GL-BRAIN] '%s' key=%016llx %s: host beh %x act %016llx phase %u | here beh %x act %016llx phase %u | %.1f m apart", nm, (unsigned long long)key, DiffName(d),
                g.e.Behaviour, (unsigned long long)g.e.Act, g.e.State, m ? m->Behaviour : 0, (unsigned long long)(m ? m->Act : 0), m ? m->State : 0, m ? Dist(g.e.Pos, m->Pos) : -1.f);
    }
    FileLog("[GL-BRAIN] joiner vs host: same %u | other place %u | other phase %u | other activity %u | other behaviour %u | not active here %u | stale %u",
            c[0], c[1], c[2], c[3], c[4], c[5], stale);
}
}
