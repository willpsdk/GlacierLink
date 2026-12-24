#include "NpcVoice.h"
#include "GameAddress.h"
#include "FileLog.h"
#include "NpcVoiceLogic.h"
#include "Packet.h"
#include "WeaponReplay.h"
#include <Glacier/ZResource.h>
#include <Globals.h>
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <intrin.h>
#include <mutex>
#include <unordered_map>
namespace GL {
namespace {
using namespace Voice;
const uint32_t kSay = 0xd57f0_rva, kGiven = 0xd59f0_rva, kStart = 0xd5da0_rva, kCut = 0xd5ac0_rva, kNext = 0xecb4f0_rva, kChoose = 0xecaf10_rva, kFar = 0xd52f0_rva;
const uint32_t kLength = 0xd6250_rva , kReach = 0xe80580_rva , kRelease = 0x13cd710_rva;
const uint32_t kSpeakEntity[2] = { 0x516d70_rva, 0x516f20_rva };
const uint32_t kResources = 0x316ad70_rva, kAudio = 0x30d9ff0_rva; constexpr size_t kWhereSlot = 0x170 / 8 , kSeekSlot = 0x188 / 8;
constexpr uint8_t kSayPro[] = { 0x40,0x55,0x56,0x41,0x56,0x48,0x83,0xec,0x60,0x8b,0x81,0x20,0x02,0x00,0x00,0x4d,0x8b,0xf0 };
constexpr uint8_t kGivenPro[] = { 0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x83,0xec,0x30,0x48,0x8b,0xd9 };
constexpr uint8_t kStartPro[] = { 0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x7c,0x24,0x20,0x55,0x41,0x54,0x41,0x55,0x41,0x56 };
constexpr uint8_t kCutPro[] = { 0x40,0x55,0x48,0x83,0xec,0x30,0xf6,0x81,0x18,0x03,0x00,0x00,0x01,0x48,0x8b,0xea };
constexpr uint8_t kNextPro[] = { 0x40,0x56,0x48,0x83,0xec,0x30,0x4c,0x8b,0xc9,0x48,0x8b,0xf2,0x48,0x8b,0x49,0x10 };
constexpr uint8_t kChoosePro[] = { 0x48,0x89,0x5c,0x24,0x20,0x41,0x56,0x4c,0x8b,0x71,0x10,0x41,0x8b,0xd8 };
constexpr uint8_t kFarPro[] = { 0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x6c,0x24,0x10,0x56,0x57,0x41,0x56,0x48,0x83,0xec,0x40 };
constexpr uint8_t kLengthPro[] = { 0x40,0x53,0x48,0x83,0xec,0x20,0x0f,0x28,0xc1,0x48,0x8b,0xd9 }, kReachPro[] = { 0x48,0x83,0xec,0x38,0xb8,0xff,0xff,0x00,0x00 }, kReleasePro[] = { 0x40,0x53,0x48,0x83,0xec,0x20,0x8b,0x11,0x48,0x8b,0xd9 };
constexpr size_t kCtlActor = 0x10, kCtlEmitter = 0x18, kCtlPlay = 0x8c, kCtlRes = 0x90, kCtlEnd = 0x270, kCtlAsked = 0x2a0, kCtlLength = 0x2e8, kCtlFlags = 0x318, kActorVoice = 0x11b8;
constexpr uint32_t kDialog = 0x444c4745;
constexpr float kNoLimit = 10000.f;

struct Res { uint32_t index, zero; };
struct EngineString { uint32_t length, zero; const char* text; };
using SayFn = uint64_t (*)(uint8_t*, uint32_t, uint32_t*); using GivenFn = uint64_t (*)(uint8_t*, Res*, void*); using StartFn = uint64_t (*)(uint8_t*, Res*, uint32_t, void*);
using CutFn = void (*)(uint8_t*, EngineString*); using NextFn = uint16_t* (*)(uint8_t*, uint16_t*); using ChooseFn = uint32_t (*)(void*, void*, uint32_t); using FarFn = uint64_t (*)(uint8_t*, Res*, uint32_t*);
SayFn o_Say = nullptr; GivenFn o_Given = nullptr; StartFn o_Start = nullptr; CutFn o_Cut = nullptr; NextFn o_Next = nullptr; ChooseFn o_Choose = nullptr; FarFn o_Far = nullptr;

struct Talk { Picks force; uint8_t at = 0; bool forced = false; uint32_t dice = 0; Picks took; uint32_t id = 0; uint64_t resource = 0; bool said = false; };
thread_local Talk* t_Talk = nullptr; thread_local bool t_Ours = false;

struct Out { uint64_t key, resource, ms; uint32_t id; Kind kind; Picks picks; };
struct Now { int32_t play = -1; uint64_t resource = 0, ms = 0; };
struct Told { const void* actor; uint8_t* ctl; int32_t play; uint64_t ms; };
struct Watch { uint64_t key; const void* actor; uint8_t* ctl; int32_t play; Pace pace; };
std::mutex g_Mx; std::vector<VoicePerson> g_People; std::unordered_map<uint64_t, Mouth> g_Mouths; std::unordered_map<uint64_t, Now> g_Now; std::unordered_map<uint64_t, uint32_t> g_Times;
std::vector<Out> g_Out; std::vector<Told> g_Told; std::vector<NpcVoiceEntry> g_In; std::vector<Watch> g_Watch;
std::atomic<bool> g_On{ false }, g_PeerKnown{ false }; std::atomic<float> g_Peer[3] = {}; std::atomic<float> g_Ping{ 0.f }; bool g_Ready = false; uint32_t g_Seq = 0;
std::atomic<uint32_t> g_Dropped{ 0 }, g_Heard{ 0 }, g_TakenOver{ 0 }, g_Jumped{ 0 }, g_Reached{ 0 }; uint32_t g_Kept = 0, g_Tx = 0, g_Rx = 0, g_Said = 0, g_TooFar = 0, g_NoLine = 0, g_Already = 0, g_Fault = 0;

uint8_t* Base() { return (uint8_t*)GetModuleHandleA(nullptr); }
uint8_t* Entry(uint32_t index) { return *(uint8_t**)(*(uint8_t**)(Base() + kResources) + 8) + (size_t)index * 0x40; }
bool Loaded(const uint8_t* e) { return *(const int*)(e + 0x20) == 4 && *(void* const*)(e + 8) && *(const uint32_t*)(e + 0x34) == kDialog; }
uint64_t IdOf(const Res* r) { __try { return r && (int32_t)r->index >= 0 ? *(const uint64_t*)Entry(r->index) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
void Hold(uint32_t index) { InterlockedIncrement((volatile long*)(Entry(index) + 0x24)); }
bool Person(const void* actor, VoicePerson& out) {
    std::lock_guard<std::mutex> l(g_Mx);
    const auto i = std::lower_bound(g_People.begin(), g_People.end(), actor, [](const VoicePerson& p, const void* a) { return p.actor < a; });
    if (i == g_People.end() || i->actor != actor) return false; out = *i; return true;
}
const void* ActorOf(const uint8_t* c) { __try { return *(const void* const*)(c + kCtlActor); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }
bool Talking(const uint8_t* c) { __try { return c[kCtlFlags] & 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }

struct Data { const uint8_t* recordings; uint32_t nRecordings; uint32_t nContainers; };
bool DataOf(const uint8_t* walk, Data& d) {
    __try {
        const uint8_t* q = *(const uint8_t* const*)(walk + 0x18); const auto count = [](const uint8_t* a, size_t size) -> uint32_t { const uint64_t f = *(const uint64_t*)(a + 0x10); return f >> 62 & 1 ? (uint32_t)(f & 0xff) : (uint32_t)((*(const uint64_t*)(a + 8) - *(const uint64_t*)a) / size); };
        d.nContainers = count(q + 8, 0x28); d.nRecordings = count(q + 0x20, 0x30); d.recordings = *(const uint64_t*)(q + 0x30) >> 62 & 1 ? q + 0x20 : *(const uint8_t* const*)(q + 0x20); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void Note(Talk& t, uint16_t step) {
    if (t.took.n < kPicks) t.took.v[t.took.n++] = step;
}
uint16_t* H_Next(uint8_t* walk, uint16_t* out) {
    Talk* t = t_Talk; if (!t) return o_Next(walk, out);
    if (t->forced && t->at < t->force.n) {
        const uint16_t v = t->force.v[t->at++]; Data d; if (DataOf(walk, d) && GoodStep(v, d.nRecordings, d.nContainers)) { *out = v; Note(*t, v); return out; }
        t->forced = false;
    }
    uint16_t* r = o_Next(walk, out); Note(*t, *out); return r;
}
uint32_t H_Choose(void* container, void* recent, uint32_t dice) {
    static const uint64_t none[3] = { 0, 0, 1ull << 62 };
    const Talk* t = t_Talk; return t && t->dice ? o_Choose(container, (void*)none, t->dice) : o_Choose(container, recent, dice);
}
uint64_t H_Start(uint8_t* c, Res* res, uint32_t id, void* options) {
    Talk* t = t_Talk; if (t) { t->resource = IdOf(res); t->id = id; }
    const uint64_t r = o_Start(c, res, id, options); if (t) t->said = (uint8_t)r != 0; return r;
}
void JumpTo(uint8_t* c, uint32_t ms) {
    __try { void* a = *(void**)(Base() + kAudio); const int32_t play = *(const int32_t*)(c + kCtlPlay); if (a && play != -1) { ((void (*)(void*, int32_t, long, bool))(*(void***)a)[kSeekSlot])(a, play, (long)ms, false); ++g_Jumped; } }
    __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Fault; }
}
uint32_t Where(int32_t play) {
    __try { void* a = *(void**)(Base() + kAudio); const int32_t at = a && play != -1 ? ((int32_t (*)(void*, int32_t))(*(void***)a)[kWhereSlot])(a, play) : 0; return at > 0 ? (uint32_t)at : 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Fault; return 0; }
}
int32_t PlayOf(const uint8_t* c) { __try { return *(const int32_t*)(c + kCtlPlay); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
void Follow(uint64_t key, const void* actor, uint8_t* c, const Talk& t, uint32_t from) {
    Watch w{ key, actor, c, PlayOf(c), {} }; static std::atomic<uint32_t> log{ 0 };
    const bool one = OneRecording(t.took); if (log++ < 12) FileLog("[GL-VOICE] %016llx: a line, %d steps (%x %x), play %x, from %u ms%s", (unsigned long long)key, t.took.n, t.took.v[0], t.took.v[1], (unsigned)w.play, from, one ? "" : ", more than one recording");
    if (!one) return;
    w.pace.start = GetTickCount64() - from; std::lock_guard<std::mutex> l(g_Mx); if (g_Watch.size() < 256) g_Watch.push_back(w);
}
uint32_t LengthOf(const uint8_t* c) { __try { const float s = *(const float*)(c + kCtlLength); return s > 1.f && s < 600.f ? (uint32_t)(s * 1000.f) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
void KeepInTime(uint64_t ms) {
    static uint64_t last = 0; if (ms - last < 250) return; last = ms; std::vector<Watch> all; { std::lock_guard<std::mutex> l(g_Mx); all.swap(g_Watch); } size_t n = 0;
    for (Watch& w : all) {
        if (w.play == -1) w.play = PlayOf(w.ctl);
        if (ActorOf(w.ctl) != w.actor || !Talking(w.ctl) || PlayOf(w.ctl) != w.play) continue;
        if (!w.pace.length) w.pace.length = LengthOf(w.ctl);
        const uint32_t at = Where(w.play); uint32_t to = 0;
        if (MoveOn(w.pace, at, ms, to)) {
            JumpTo(w.ctl, to); static uint32_t log = 0;
            if (++g_Kept, log++ < 60) FileLog("[GL-VOICE] %016llx ran %llu ms behind the clock in a line of %u ms (held back by a menu or a hitch): moved on from %u to %u", (unsigned long long)w.key, (unsigned long long)(ms - w.pace.start - at), w.pace.length, at, to);
        }
        all[n++] = w;
    }
    all.resize(n); std::lock_guard<std::mutex> l(g_Mx); g_Watch.insert(g_Watch.end(), all.begin(), all.end());
}
void Queue(uint64_t key, Kind k, const Talk& t) {
    std::lock_guard<std::mutex> l(g_Mx); if (g_Out.size() < 256) g_Out.push_back({ key, t.resource, GetTickCount64(), t.id, k, t.took });
}
bool TakeOver(uint8_t* c, const VoicePerson& p, uint64_t line) {
    std::lock_guard<std::mutex> l(g_Mx); const auto n = g_Now.find(p.key); if (n == g_Now.end()) return false;
    __try {
        if (!(c[kCtlFlags] & 1) || *(const int32_t*)(c + kCtlPlay) != n->second.play || *(const void* const*)(c + 0x2c0)) return false;
        if (line >> 63 ? (kById | *(const uint32_t*)(c + 0x228)) != line : LineOf(n->second.resource, 0) != line) return false;
        if (*(const float*)(c + kCtlLength) > 0.f && g_Told.size() < 32) g_Told.push_back({ p.actor, c, n->second.play, GetTickCount64() });
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    ++g_TakenOver; return true;
}
bool Before(uint8_t* c, const VoicePerson& p, Kind k, uint64_t line, uint32_t id, uint64_t resource, Talk& t, uint32_t& jump, uint64_t& result) {
    Answer a; { std::lock_guard<std::mutex> l(g_Mx); a = Own(g_Mouths[p.key], k, line, id, p.here, GetTickCount64()); if (k == kScript) { uint32_t& n = g_Times[p.key ^ line * 0x9E3779B97F4A7C15ull]; if (a.what == Do::Say) t.dice = Dice(p.key, line, n); ++n; } }
    jump = 0; if (a.what == Do::Drop) { ++g_Dropped; result = 0; return false; }
    if (a.what != Do::CatchUp) return true;
    if (TakeOver(c, p, line)) { t.took = a.picks; t.id = id; t.resource = resource; Queue(p.key, k, t); result = 1; return false; }
    t.force = a.picks; t.forced = a.picks.n > 0; jump = std::max(a.at, 1u); return true;
}
void After(uint8_t* c, const VoicePerson& p, Kind k, const Talk& t, uint32_t jump, bool wasTalking) {
    if (t.said) { if (jump) JumpTo(c, jump); Follow(p.key, p.actor, c, t, jump); if (k != kThought || p.here) Queue(p.key, k, t); return; }
    if (wasTalking && p.here && !Talking(c)) { Talk none; Queue(p.key, kStop, none); }
}
uint64_t H_Say(uint8_t* c, uint32_t id, uint32_t* options) {
    VoicePerson p; if (!g_On.load(std::memory_order_acquire) || t_Ours || !Person(ActorOf(c), p)) return o_Say(c, id, options);
    const uint32_t from = (uint32_t)((uint8_t*)_ReturnAddress() - Base()); const Kind k = IsCry(id) ? kCry : from >= kSpeakEntity[0] && from < kSpeakEntity[1] ? kScript : kThought;
    Talk t; uint32_t jump; uint64_t r = 0; if (!Before(c, p, k, LineOf(0, id), id, 0, t, jump, r)) return r;
    const bool was = Talking(c); Talk* outer = t_Talk; t_Talk = &t; r = o_Say(c, id, options); t_Talk = outer; After(c, p, k, t, jump, was); return r;
}
uint64_t H_Given(uint8_t* c, Res* res, void* options) {
    VoicePerson p; const uint64_t id = IdOf(res); if (!g_On.load(std::memory_order_acquire) || t_Ours || !id || !Person(ActorOf(c), p)) return o_Given(c, res, options);
    Talk t; uint32_t jump; uint64_t r = 0; if (!Before(c, p, kScript, LineOf(id, 0), 0, id, t, jump, r)) { ((void (*)(Res*))(Base() + kRelease))(res); return r; }
    const bool was = Talking(c); Talk* outer = t_Talk; t_Talk = &t; r = o_Given(c, res, options); t_Talk = outer; After(c, p, kScript, t, jump, was); return r;
}
void H_Cut(uint8_t* c, EngineString* why) {
    if (t_Ours || t_Talk || !g_On.load(std::memory_order_acquire) || !Talking(c)) { o_Cut(c, why); return; }
    VoicePerson p; const bool known = Person(ActorOf(c), p); o_Cut(c, why);
    if (known && p.here) { Talk none; Queue(p.key, kStop, none); }
}
bool PeerHears(uint8_t* c, float reach) {
    if (!g_PeerKnown.load(std::memory_order_acquire) || !(reach > 0.f)) return false;
    __try {
        uint8_t* actor = *(uint8_t**)(c + kCtlActor) + 0x2e8; uint8_t* body = (uint8_t*)((void* (*)(void*))(*(void***)actor)[0xa0 / 8])(actor);
        const float* at = (const float*)(*(uint8_t**)(*(uint8_t**)(body + 0x10) + 0x10) + 0x1d0); float d = 0; for (int i = 0; i < 3; ++i) { const float x = at[i] - g_Peer[i].load(std::memory_order_relaxed); d += x * x; }
        return std::isfinite(d) && d <= reach * reach;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
float Reach(uint8_t* c, const Res* res, const uint32_t* options) {
    __try {
        float d; std::memcpy(&d, options + 1, 4); if ((int32_t)res->index < 0) return d; const uint8_t* e = Entry(res->index);
        return Loaded(e) ? ((float (*)(void*, void*))(Base() + kReach))(*(void* const*)(e + 8), *(void**)(c + kCtlEmitter)) : d;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0.f; }
}
uint64_t H_Far(uint8_t* c, Res* res, uint32_t* options) {
    if (!g_On.load(std::memory_order_acquire) || t_Ours || !*options) return o_Far(c, res, options);
    const float reach = Reach(c, res, options); const uint64_t r = o_Far(c, res, options); if (!(uint8_t)r) return r;
    if (!PeerHears(c, reach)) return r; ++g_Reached; return 0;
}

int32_t FindLine(uint64_t resource) {
    __try {
        ZResourceContainer* r = *Globals::ResourceContainer; if (!r) return -1; ZRuntimeResourceID id; std::memcpy(&id, &resource, 8);
        const auto i = r->m_indices.find(id); if (i == r->m_indices.end()) return -1; int32_t at = i->second.val;
        for (int n = 0; n < 8 && at >= 0 && (size_t)at < r->m_resources.size(); ++n) { const uint8_t* e = Entry(at); if (*(const uint64_t*)e == resource && Loaded(e)) return at; at = r->m_resources[at].nextNewestIndex.val; }
        return -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
uint8_t* VoiceOf(const void* actor) { __try { uint8_t* c = *(uint8_t* const*)((const uint8_t*)actor + kActorVoice); return c && *(const void* const*)(c + kCtlActor) == actor ? c : nullptr; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }
enum class Out1 : uint8_t { Said, TooFar, NoLine, Refused, Fault };
Out1 SaySeh(uint8_t* c, int32_t index, uint32_t id, Talk& t, bool anywhere) {
    Talk* outer = t_Talk; t_Ours = true; Out1 r = Out1::Refused;
    __try {
        bool far1 = false; if (!anywhere) { uint32_t near1[2] = { 1, 0 }; const float all = kNoLimit; std::memcpy(near1 + 1, &all, 4); Res a{ (uint32_t)index, 0 }; Hold(index); far1 = (uint8_t)o_Far(c, &a, near1) != 0; }
        if (far1) r = Out1::TooFar;
        else {
            EngineString none{ 0x80000000u, 0, "" }; t_Talk = nullptr; o_Cut(c, &none); *(float*)(c + kCtlLength) = -1.f;
            uint8_t options[0x20] = {}; Res b{ (uint32_t)index, 0 }; Hold(index); t_Talk = &t; if ((uint8_t)o_Start(c, &b, id, options)) r = Out1::Said;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { r = Out1::Fault; }
    t_Talk = outer; t_Ours = false; return r;
}
void CutSeh(uint8_t* c) { t_Ours = true; __try { if (c[kCtlFlags] & 1) { EngineString none{ 0x80000000u, 0, "" }; o_Cut(c, &none); } } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Fault; } t_Ours = false; }
bool SaysLine(const uint8_t* c, uint64_t resource) { __try { const uint32_t i = *(const uint32_t*)(c + kCtlRes); return (c[kCtlFlags] & 1) && (int32_t)i >= 0 && *(const uint64_t*)Entry(i) == resource; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void TellLength(const Told& n) {
    __try {
        if (*(const void* const*)(n.ctl + kCtlActor) != n.actor || !(n.ctl[kCtlFlags] & 1) || *(const int32_t*)(n.ctl + kCtlPlay) != n.play || *(const int32_t*)(n.ctl + kCtlAsked) != 1) return;
        const int64_t left = *(const int64_t*)(n.ctl + kCtlEnd) - *(const int64_t*)(Base() + 0x3c28d08_rva); const float s = left > 0 ? (float)((double)left / 1048576.0) : 0.05f;
        ((void (*)(uint8_t*, float))(Base() + kLength))(n.ctl, std::clamp(s, 0.05f, 600.f));
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++g_Fault; }
}
const char* KindName(uint8_t k) { return k == kThought ? "remark" : k == kCry ? "cry" : k == kScript ? "script line" : "cut off"; }
void Receive(const NpcVoiceEntry& e, uint64_t ms) {
    VoicePerson p{}; { std::lock_guard<std::mutex> l(g_Mx); for (const VoicePerson& q : g_People) if (q.key == e.Key) { p = q; break; } }
    ++g_Rx; if (!p.actor) return; uint8_t* c = VoiceOf(p.actor); if (!c) return;
    Picks picks; picks.n = std::min<uint8_t>(e.Steps, kPicks); std::memcpy(picks.v, e.Step, sizeof picks.v); const uint32_t age = e.Age + (uint32_t)(g_Ping.load() * 0.5f);
    Answer a; { std::lock_guard<std::mutex> l(g_Mx); a = Theirs(g_Mouths[e.Key], (Kind)e.Kind, LineOf(e.Line, e.Id), e.Id, picks, p.here, ms, age); }
    const char* what = "already said here"; bool odd = false;
    if (a.what == Do::Say) {
        const int32_t index = FindLine(e.Line); Talk t; t.force = picks; t.forced = picks.n > 0; const Out1 r = index < 0 ? Out1::NoLine : SaySeh(c, index, e.Id, t, e.Kind == kScript);
        if (r == Out1::Said) {
            ++g_Said; what = "said"; const uint32_t from = age > 900 ? age : 0; if (from) JumpTo(c, from);
            Follow(e.Key, p.actor, c, t, from); std::lock_guard<std::mutex> l(g_Mx); g_Now[e.Key] = { PlayOf(c), e.Line, ms };
        } else if (r == Out1::TooFar) { ++g_TooFar; what = "too far away to hear"; } else if (r == Out1::NoLine) { ++g_NoLine; what = "this game does not have that line loaded"; odd = true; }
        else if (r == Out1::Refused) what = "the game refused it"; else { ++g_Fault; what = "FAULT"; odd = true; }
    } else if (a.what == Do::Align) { if (SaysLine(c, e.Line)) { JumpTo(c, a.at); { std::lock_guard<std::mutex> l(g_Mx); for (Watch& w : g_Watch) if (w.ctl == c) w.pace.start = ms - a.at; } what = "already said here, moved on to the same place"; } }
    else if (a.what == Do::Stop) { CutSeh(c); what = "cut off here too"; } else ++g_Already;
    static uint32_t n = 0, bad = 0; if (n++ < 400 || (odd && bad++ < 40)) FileLog("[GL-VOICE] from the other game: %016llx %s %u of %016llx, %u ms old: %s", (unsigned long long)e.Key, KindName(e.Kind), e.Id, (unsigned long long)e.Line, age, what);
}
}
bool InstallNpcVoice() {
    static int done = -1; if (done >= 0) return done == 1; uint8_t* b = Base(); bool ok = false;
    __try { ok = !std::memcmp(b + kLength, kLengthPro, sizeof kLengthPro) && !std::memcmp(b + kReach, kReachPro, sizeof kReachPro) && !std::memcmp(b + kRelease, kReleasePro, sizeof kReleasePro)
        && !std::memcmp(b + kSay, kSayPro, sizeof kSayPro) && !std::memcmp(b + kGiven, kGivenPro, sizeof kGivenPro) && !std::memcmp(b + kStart, kStartPro, sizeof kStartPro) && !std::memcmp(b + kCut, kCutPro, sizeof kCutPro)
        && !std::memcmp(b + kNext, kNextPro, sizeof kNextPro) && !std::memcmp(b + kChoose, kChoosePro, sizeof kChoosePro) && !std::memcmp(b + kFar, kFarPro, sizeof kFarPro); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    if (ok) ok = (o_Next = (NextFn)InstallNearHook(kNext, kNextPro, sizeof kNextPro, (void*)&H_Next)) && (o_Choose = (ChooseFn)InstallNearHook(kChoose, kChoosePro, sizeof kChoosePro, (void*)&H_Choose))
        && (o_Start = (StartFn)InstallNearHook(kStart, kStartPro, sizeof kStartPro, (void*)&H_Start)) && (o_Far = (FarFn)InstallNearHook(kFar, kFarPro, sizeof kFarPro, (void*)&H_Far))
        && (o_Cut = (CutFn)InstallNearHook(kCut, kCutPro, sizeof kCutPro, (void*)&H_Cut)) && (o_Say = (SayFn)InstallNearHook(kSay, kSayPro, sizeof kSayPro, (void*)&H_Say)) && (o_Given = (GivenFn)InstallNearHook(kGiven, kGivenPro, sizeof kGivenPro, (void*)&H_Given));
    FileLog("[GL-VOICE] what people say, in both games: %s", ok ? "ready" : "MISMATCH, OFF"); g_Ready = ok; done = ok; return ok;
}
void NpcVoicePeople(std::vector<VoicePerson>&& now) {
    std::sort(now.begin(), now.end(), [](const VoicePerson& a, const VoicePerson& b) { return a.actor < b.actor; }); std::lock_guard<std::mutex> l(g_Mx); g_People.swap(now);
}
void NpcVoicePeer(bool known, const float at[3]) { if (known) for (int i = 0; i < 3; ++i) g_Peer[i].store(at[i], std::memory_order_relaxed); g_PeerKnown.store(known, std::memory_order_release); }
void NpcVoicePing(float ms) { g_Ping = std::clamp(ms, 0.f, 1500.f); }
void NpcVoiceTick(bool on, const NpcSendFn& send) {
    on = on && g_Ready; if (!on) { if (g_On.exchange(false)) NpcVoiceClear(); return; }
    g_On.store(true, std::memory_order_release); const uint64_t ms = GetTickCount64(); std::vector<Out> out; std::vector<NpcVoiceEntry> in; std::vector<Told> told;
    { std::lock_guard<std::mutex> l(g_Mx); out.swap(g_Out); in.swap(g_In); for (size_t i = 0; i < g_Told.size();) if (ms - g_Told[i].ms >= 30) { told.push_back(g_Told[i]); g_Told.erase(g_Told.begin() + i); } else ++i; }
    for (const Told& t : told) TellLength(t);
    uint8_t buf[sizeof(NpcVoiceHeader) + 20 * sizeof(NpcVoiceEntry)]; NpcVoiceHeader h{};
    auto flush = [&] { if (!h.Count) return; h.Seq = ++g_Seq; std::memcpy(buf, &h, sizeof h); send(PacketType::NpcVoice, buf, sizeof h + h.Count * sizeof(NpcVoiceEntry), true); h.Count = 0; };
    for (size_t i = 0; i < out.size(); ++i) {
        const Out& o = out[i]; if (o.kind == kStop) { bool more = false; for (size_t j = i + 1; j < out.size() && !more; ++j) more = out[j].key == o.key; if (more) continue; }
        NpcVoiceEntry e{}; e.Key = o.key; e.Line = o.resource; e.Id = (uint16_t)o.id; e.Age = (uint16_t)std::min<uint64_t>(ms - o.ms, 60000); e.Kind = o.kind; e.Steps = o.picks.n; std::memcpy(e.Step, o.picks.v, sizeof e.Step);
        std::memcpy(buf + sizeof h + h.Count++ * sizeof e, &e, sizeof e); ++g_Tx; if (h.Count == 20) flush();
        static uint32_t n = 0; if (n++ < 400) FileLog("[GL-VOICE] said here: %016llx %s %u of %016llx, %u steps", (unsigned long long)o.key, KindName(o.kind), o.id, (unsigned long long)o.resource, o.picks.n);
    }
    flush(); for (const NpcVoiceEntry& e : in) Receive(e, ms); KeepInTime(ms);
    static uint64_t log = 0; if (ms - log > 10000) { log = ms; static uint32_t last = 0; const uint32_t sum = g_Tx + g_Rx + g_Dropped; if (sum != last) { last = sum;
        FileLog("[GL-VOICE] sent %u, received %u: said %u, already said here %u, too far away %u, not loaded here %u | our own left out %u, taken over by a script %u, jumps %u, lines kept in time %u, said only because the other player hears it %u | faults %u",
            g_Tx, g_Rx, g_Said, g_Already, g_TooFar, g_NoLine, g_Dropped.load(), g_TakenOver.load(), g_Jumped.load(), g_Kept, g_Reached.load(), g_Fault); } }
}
void NpcVoiceOnPacket(const uint8_t* body, size_t len) {
    NpcVoiceHeader h; if (!body || len < sizeof h) return; std::memcpy(&h, body, sizeof h); if (len != sizeof h + h.Count * sizeof(NpcVoiceEntry)) return;
    std::lock_guard<std::mutex> l(g_Mx);
    for (size_t i = 0; i < h.Count && g_In.size() < 256; ++i) { NpcVoiceEntry e; std::memcpy(&e, body + sizeof h + i * sizeof e, sizeof e); if (e.Key && e.Kind >= kThought && e.Kind <= kStop && e.Steps <= kPicks) g_In.push_back(e); }
}
std::string NpcVoiceShow(uint64_t key) {
    std::vector<Watch> w; VoicePerson p{}; { std::lock_guard<std::mutex> l(g_Mx); w = g_Watch; for (const VoicePerson& q : g_People) if (q.key == key) p = q; }
    const uint64_t ms = GetTickCount64(); char t[260]; std::string s;
    if (p.actor) if (uint8_t* c = VoiceOf(p.actor)) {
        float len = 0; int64_t left = 0; __try { len = *(const float*)(c + kCtlLength); left = *(const int64_t*)(c + kCtlEnd) - *(const int64_t*)(Base() + 0x3c28d08_rva); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        sprintf_s(t, "%016llx talking %d play %08x at %u ms, length %.2f s, over in %.2f s\n", (unsigned long long)key, Talking(c), (unsigned)PlayOf(c), Where(PlayOf(c)), len, left / 1048576.0); s += t;
    }
    sprintf_s(t, "%zu lines kept in time, %u moved so far\n", w.size(), g_Kept); s += t;
    for (const Watch& x : w) if (!key || x.key == key) { sprintf_s(t, "  %016llx play %08x at %u ms, should be %llu of %u, moved %u times\n", (unsigned long long)x.key, (unsigned)x.play, Where(x.play), (unsigned long long)(ms - x.pace.start), x.pace.length, x.pace.moves); s += t; if (s.size() > 3500) break; }
    return s;
}
void NpcVoiceClear() { std::lock_guard<std::mutex> l(g_Mx); g_People.clear(); g_Mouths.clear(); g_Now.clear(); g_Times.clear(); g_Out.clear(); g_In.clear(); g_Told.clear(); g_Watch.clear(); }
}
