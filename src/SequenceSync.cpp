#include "SequenceSync.h"
#include "SequenceLogic.h"
#include "EntityKey.h"
#include "FileLog.h"
#include "GameAddress.h"
#include "Link.h"
#include "SceneShare.h"
#include "WeaponReplay.h"
#include <Windows.h>
#include <Glacier/ZEntity.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
namespace GL {
namespace {
using namespace Seq;
const uint32_t kAdvance = 0x13f83f0_rva, kSeqVt = 0x1f8d918_rva, kCameraVt = 0x1f91488_rva;
constexpr uint8_t kAdvancePro[] = { 0x48,0x89,0x5c,0x24,0x10,0x48,0x89,0x74,0x24,0x18,0x57,0x48,0x83,0xec,0x20 };
using AdvanceFn = void (*)(uint8_t*, const int64_t*, const int64_t*);
AdvanceFn o_Advance = nullptr;
struct One { uint8_t* obj = nullptr; uint32_t begins = 0; uint64_t onMs = 0, offMs = 0; Where now; Pace pace; bool told = false; };
struct Other { Where at; uint64_t rxMs = 0, sinceMs = 0; bool told = false; };
struct Totals { uint32_t near_ = 0, faster = 0, slower = 0, far_ = 0, onlyThere = 0, onlyHere = 0; double worst = 0; uint64_t worstKey = 0; };
std::mutex g_Mx;
std::unordered_map<uint64_t, One> g_Own; std::unordered_map<uint64_t, Other> g_Peer; std::unordered_map<const void*, float> g_Rates;
std::unordered_set<uint64_t> g_Double;
std::atomic<bool> g_AnyRate{ false }; bool g_On = false;
uint64_t g_ReportMs = 0, g_StepMs = 0, g_LogMs = 0, g_RxMs = 0, g_FirstRxMs = 0; uint32_t g_Seq = 0, g_Faults = 0; int g_Lines = 0;

uint8_t* Base() { static uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr); return b; }
int64_t Ms(int64_t ticks) { return ticks * 1000 / (1 << 20); }
bool Read(const uint8_t* s, Where& w) {
    __try {
        if (*(const uint8_t* const*)s != Base() + kSeqVt) return false;
        const int64_t whole = *(const int64_t*)(s + 0xa0); if (whole <= 0) return false;
        const uint32_t loops = *(const uint32_t*)(s + 0x140), loop = *(const uint32_t*)(s + 0x138);
        w.on = (s[0x150] & 2) && !(s[0x150] & 4); w.whole = loops ? Ms(whole * loops) : 0;
        w.at = Ms(whole * loop + *(const int64_t*)(s + 0x130) - *(const int64_t*)(s + 0xa8));
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool KeyFor(uint8_t* s, uint64_t* key) {
    __try { ZEntityRef r; if (!EntityOf(s, r)) return false; *key = EntityKey(r); return *key != 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool HasCamera(const uint8_t* s) {
    __try {
        const uint64_t cap = *(const uint64_t*)(s + 0xf8); const uint8_t *b, *e;
        if (cap >> 62 & 1) { b = s + 0xe8; e = b + (cap & 0xff) * 16; } else { b = *(const uint8_t* const*)(s + 0xe8); e = *(const uint8_t* const*)(s + 0xf0); }
        if (!b || e < b || e - b > 16 * 4096) return false;
        for (; b < e; b += 16) { const uint8_t* t = *(const uint8_t* const*)(b + 8); if (t && *(const uint8_t* const*)t == Base() + kCameraVt) return true; }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void Advance(uint8_t* seq, const int64_t* game, const int64_t* real) { const bool before = SceneStep(seq); o_Advance(seq, game, real); SceneStepped(before); }
void H_Advance(uint8_t* seq, const int64_t* game, const int64_t* real) {
    if (g_AnyRate) {
        float rate = 1.f;
        { std::lock_guard l(g_Mx); const auto r = g_Rates.find(seq); if (r != g_Rates.end()) rate = r->second; }
        if (rate != 1.f) { const int64_t g = (int64_t)(*game * (double)rate), t = (int64_t)(*real * (double)rate); Advance(seq, &g, &t); return; }
    }
    Advance(seq, game, real);
}
void Refresh(uint64_t ms) {
    for (auto i = g_Own.begin(); i != g_Own.end();) {
        One& o = i->second; Where w; const bool ok = Read(o.obj, w);
        if (!ok || (!w.on && o.offMs && ms - o.offMs > 120000)) { if (!ok) ++g_Faults; g_Rates.erase(o.obj); i = g_Own.erase(i); continue; }
        if (w.on) o.offMs = 0; else if (!o.offMs) o.offMs = ms;
        w.begins = o.begins; if (!w.on) w.at = w.whole + (int64_t)(ms - o.offMs);
        o.now = w; ++i;
    }
}
void Report(uint64_t ms, const SequenceSendFn& send) {
    std::vector<SequenceEntry> all;
    for (const auto& [key, o] : g_Own) {
        if (!o.now.on && ms - o.offMs > kKeepMs) continue;
        all.push_back({ key, (uint32_t)std::max<int64_t>(o.now.at, 0), (uint32_t)o.now.whole, (uint16_t)o.begins, (uint8_t)o.now.on, 0 });
    }
    constexpr size_t kPer = Link::PerPacket(sizeof(SequencesHeader), sizeof(SequenceEntry)); const size_t parts = std::max<size_t>(1, (all.size() + kPer - 1) / kPer); ++g_Seq;
    for (size_t p = 0; p < parts; ++p) {
        const size_t n = std::min(kPer, all.size() - p * kPer); uint8_t buf[sizeof(SequencesHeader) + kPer * sizeof(SequenceEntry)];
        const SequencesHeader h{ g_Seq, (uint16_t)n, (uint8_t)p, (uint8_t)parts }; std::memcpy(buf, &h, sizeof h); if (n) std::memcpy(buf + sizeof h, all.data() + p * kPer, n * sizeof(SequenceEntry));
        send(PacketType::Sequences, buf, sizeof h + n * sizeof(SequenceEntry), false);
    }
}
void Follow(uint64_t ms, float pingMs) {
    Totals t; g_Rates.clear();
    for (auto& [key, o] : g_Own) {
        if (!o.now.on) continue;
        const auto p = g_Peer.find(key); double behind = 0;
        if (p == g_Peer.end() || ms - p->second.rxMs > kFreshMs) {
            if (ms - o.onMs > kMissingMs && g_FirstRxMs && ms - g_FirstRxMs > kFreshMs) {
                ++t.onlyHere;
                if (!o.told && g_Lines++ < 200) FileLog("[GL-SEQ] %016llx plays here for %.1f s, not in the host's game (begun here %u times)", (unsigned long long)key, (ms - o.onMs) / 1e3, o.begins);
                o.told = true;
            }
            continue;
        }
        if (!Behind(o.now, p->second.at, (int64_t)(ms - p->second.rxMs) + (int64_t)(std::max(pingMs, 0.f) * 0.5f), behind)) { ++t.far_; continue; }
        const float rate = o.pace.Rate(behind);
        if (std::fabs(behind) > std::fabs(t.worst)) { t.worst = behind; t.worstKey = key; }
        if (std::fabs(behind) > kFarMs) ++t.far_; else if (rate > 1.f) ++t.faster; else if (rate < 1.f) ++t.slower; else ++t.near_;
        if (rate != 1.f) g_Rates[o.obj] = rate;
    }
    for (auto& [key, p] : g_Peer) {
        if (!p.at.on || ms - p.rxMs > kFreshMs) { p.sinceMs = 0; continue; }
        const auto o = g_Own.find(key);
        if (o != g_Own.end() && (o->second.now.on || o->second.begins >= p.at.begins)) { p.sinceMs = 0; continue; }
        if (!p.sinceMs) p.sinceMs = ms;
        if (ms - p.sinceMs < kMissingMs) continue;
        ++t.onlyThere;
        if (!p.told && g_Lines++ < 200) FileLog("[GL-SEQ] %016llx plays in the host's game, not here (begun there %u times, here %u; %.1f of %.1f s)", (unsigned long long)key, p.at.begins, o == g_Own.end() ? 0 : o->second.begins, p.at.at / 1e3, p.at.whole / 1e3);
        p.told = true;
    }
    g_AnyRate = !g_Rates.empty();
    if (ms - g_LogMs < 10000) return;
    g_LogMs = ms;
    if (t.near_ + t.faster + t.slower + t.far_ + t.onlyHere + t.onlyThere)
        FileLog("[GL-SEQ] long scenes of the level: %u together, %u catching up, %u waiting, %u too far apart, only here %u, only in the host's game %u; farthest %016llx %.0f ms", t.near_, t.faster, t.slower, t.far_, t.onlyHere, t.onlyThere,
                (unsigned long long)t.worstKey, t.worst);
}
}
void SequenceBegan(uint8_t* seq) {
    if (!g_On) return;
    Where w; if (!Read(seq, w) || !w.on || !Long(w.whole)) return;
    uint64_t key = 0; if (!KeyFor(seq, &key) || HasCamera(seq)) return;
    const uint64_t ms = GetTickCount64(); std::lock_guard l(g_Mx);
    if (g_Double.count(key)) return;
    One& o = g_Own[key];
    if (o.obj && o.obj != seq) { Where other; if (Read(o.obj, other) && other.on) { g_Double.insert(key); g_Rates.erase(o.obj); g_Own.erase(key); return; } o.begins = 0; }
    o.obj = seq; ++o.begins; o.onMs = ms; o.offMs = 0; o.now = w; o.now.begins = o.begins; o.told = false;
}
void SequenceTick(bool active, bool host, uint64_t ms, float pingMs, const SequenceSendFn& send) {
    if (!g_On) return;
    if (!active) { if (g_AnyRate) { std::lock_guard l(g_Mx); g_Rates.clear(); g_AnyRate = false; } return; }
    if (host ? ms - g_ReportMs < kReportMs : ms - g_StepMs < kStepMs) return;
    std::lock_guard l(g_Mx); Refresh(ms);
    if (host) { g_ReportMs = ms; Report(ms, send); } else { g_StepMs = ms; Follow(ms, pingMs); }
}
void SequenceOnPacket(const uint8_t* b, size_t n) {
    SequencesHeader h; if (!g_On || n < sizeof h) return;
    std::memcpy(&h, b, sizeof h); if (n != sizeof h + h.Count * sizeof(SequenceEntry)) return;
    const uint64_t ms = GetTickCount64(); std::lock_guard l(g_Mx); g_RxMs = ms; if (!g_FirstRxMs) g_FirstRxMs = ms;
    for (size_t i = 0; i < h.Count; ++i) {
        SequenceEntry e; std::memcpy(&e, b + sizeof h + i * sizeof e, sizeof e);
        Other& o = g_Peer[e.Key]; if (o.at.begins != e.Begins) o.told = false;
        o.at = { e.Begins, e.At, e.Whole, e.On != 0 }; o.rxMs = ms;
    }
}
void SequenceClear() {
    std::lock_guard l(g_Mx);
    if (!g_Own.empty() || !g_Peer.empty()) FileLog("[GL-SEQ] clear scene: %zu long scenes here, %zu in the other game, %zu used more than once, gone %u", g_Own.size(), g_Peer.size(), g_Double.size(), g_Faults);
    g_Own.clear(); g_Peer.clear(); g_Rates.clear(); g_Double.clear(); g_AnyRate = false; g_ReportMs = g_StepMs = g_LogMs = g_RxMs = g_FirstRxMs = 0; g_Faults = 0; g_Lines = 0;
}
bool InstallSequenceSync(bool on) {
    g_On = on && (o_Advance = (AdvanceFn)InstallNearHook(kAdvance, kAdvancePro, sizeof kAdvancePro, (void*)&H_Advance)) != nullptr;
    FileLog("[GL-SEQ] one clock for the level's long scenes: %s", g_On ? "ready" : on ? "NOT FOUND" : "off (coop_shared_clock=0)"); return g_On;
}
}
