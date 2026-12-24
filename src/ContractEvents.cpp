#include "ContractEvents.h"
#include "GameAddress.h"
#include "FileLog.h"
#include "GhostSync.h"
#include "NpcSync.h"
#include "HudSync.h"
#include "WeaponReplay.h"
#include <Functions.h>
#include <Globals.h>
#include <Glacier/ZContract.h>
#include <Glacier/ZObject.h>
#include <Glacier/ZString.h>
#include <Windows.h>
#include <atomic>
#include <cstring>

namespace GL::LocalGhost { std::string ServerDir(); }
namespace GL {
static ContractEvents g_Events; static std::atomic<uint64_t> g_HandMs{ 0 };
ContractEvents& Events() { return g_Events; }
void ContractEvents::Hand() { g_HandMs = GetTickCount64(); }

namespace {
using Mission::Guid;
constexpr uint64_t kAgreeMs = 8000;
constexpr size_t kLogEvents = 600, kJsonChars = 360, kHistory = 40, kMaxValue = 12000;
const uint32_t kSend = 0xcdd310_rva, kKillEvent = 0xc2f60_rva , kObjStep = 0x951910_rva, kMachineStep = 0x955a90_rva, kTake = 0x962e80_rva;
const uint32_t kSendNamed = 0x9648b0_rva ;
const uint32_t kParse = 0x157b310_rva ;
const uint32_t kFinish = 0x965940_rva;
constexpr uint8_t kFinishPro[] = { 0x40,0x55,0x56,0x48,0x8d,0xac,0x24,0x38,0xff,0xff,0xff,0x48,0x81,0xec,0xc8,0x01,0x00,0x00 };
constexpr uint8_t kSendPro[] = { 0x48,0x8b,0xc4,0x48,0x89,0x58,0x20,0x48,0x89,0x50,0x10,0x55,0x56,0x57 };
constexpr uint8_t kKillEventPro[] = { 0x48,0x89,0x54,0x24,0x10,0x48,0x89,0x4c,0x24,0x08,0x55,0x41,0x54,0x41,0x56 };
constexpr uint8_t kTakePro[] = { 0x48,0x89,0x5c,0x24,0x18,0x89,0x54,0x24,0x10,0x55,0x56,0x57,0x48,0x83,0xec,0x30 };
constexpr uint8_t kObjStepPro[] = { 0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x48,0x89,0x7c,0x24,0x18 };
constexpr uint8_t kMachineStepPro[] = { 0x48,0x8b,0xc4,0x55,0x56,0x41,0x56,0x48,0x8b,0xec,0x48,0x81,0xec,0x80,0x00,0x00,0x00 };
constexpr size_t kMgrState = 0x6d0 , kMgrDirect = 0x9b4 , kMgrQueue = 0xa01 , kMgrHow = 0xc24;
constexpr size_t kObjId = 0xd0, kObjNeed = 0x1d8 , kMachineCtx = 0x1a0, kBusCount = 0x128;

using SendE = int (*)(uint8_t*, ZDynamicObject*); using KillEventE = void (*)(void*, void**); using ObjStepE = uint64_t (*)(uint8_t*, void*); using MachineStepE = uint64_t (*)(uint8_t*, void*, uint64_t); using TakeE = void (*)(uint8_t*, uint32_t, ZDynamicObject*);
SendE o_Send = nullptr; KillEventE o_KillEvent = nullptr; ObjStepE o_ObjStep = nullptr; MachineStepE o_MachineStep = nullptr; TakeE o_Take = nullptr;

struct Frame { const std::vector<Guid>* only = nullptr; std::vector<Guid> moved; };
thread_local Frame* t_Frame = nullptr; thread_local const void* t_Victim = nullptr;
thread_local bool t_Fed = false; thread_local const std::vector<Guid>* t_FedOnly = nullptr;

bool ToJsonSeh(const ZDynamicObject* ev, char* out, size_t cap) {
    out[0] = 0;
    __try {
        ZString s; Functions::ZDynamicObject_ToString->Call(const_cast<ZDynamicObject*>(ev), s);
        const size_t n = s.size() < cap - 1 ? s.size() : cap - 1; std::memcpy(out, s.c_str(), n); out[n] = 0; return n > 0 && n == s.size();
    } __except (EXCEPTION_EXECUTE_HANDLER) { out[0] = 0; return false; }
}
bool CopyIdSeh(const uint8_t* obj, uint8_t* out) { __try { std::memcpy(out, obj + kObjId, 16); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool CopyEventSeh(ZDynamicObject* to, const ZDynamicObject* from) { __try { *to = *from; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool RunningSeh() {
    __try { const auto* m = (const uint8_t*)Globals::ContractsManager; return m && *(const int*)(m + kMgrState) == 4 && m[kMgrDirect] && !m[kMgrQueue]; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint32_t EndHowSeh() { __try { const auto* m = (const uint8_t*)Globals::ContractsManager; return m ? *(const uint32_t*)(m + kMgrHow) : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
int FinishSeh(uint32_t how) {
    __try {
        uint8_t* fn = (uint8_t*)GetModuleHandleA(nullptr) + kFinish; auto* m = (uint8_t*)Globals::ContractsManager; if (!m || std::memcmp(fn, kFinishPro, sizeof kFinishPro)) return 0;
        ((void(*)(void*, uint32_t))fn)(m, how); return *(const int*)(m + kMgrState) != 4 ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
void Parse(ZDynamicObject* all, const char* json, size_t len) {
    struct { uint32_t length = 0x80000000, pad = 0; const char* text = ""; } name;
    ((ZDynamicObject*(*)(ZDynamicObject*, const char*, uint64_t, uint8_t, void*))((uint8_t*)GetModuleHandleA(nullptr) + kParse))(all, json, len, 0, &name);
}
int SetValueSeh(ZDynamicObject* ev, const char* json, size_t len) {
    __try {
        ZDynamicObject all; Parse(&all, json, len);
        const auto* kv = all.As<TArray<SDynamicObjectKeyValuePair>>(); if (!kv || kv->size() != 1) return -2;
        auto* to = ev->As<TArray<SDynamicObjectKeyValuePair>>(); if (!to) return -2;
        for (size_t i = 0; i < to->size(); ++i) { const ZString& k = (*to)[i].sKey; if (k.size() == 5 && !std::memcmp(k.c_str(), "Value", 5)) { (*to)[i].value = (*kv)[0].value; return 1; } } return -2;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
int FeedSeh(const char* name, const char* json, size_t len) {
    __try {
        ZDynamicObject all; Parse(&all, json, len);
        const auto* kv = all.As<TArray<SDynamicObjectKeyValuePair>>(); if (!kv || kv->size() != 1) return -2; const ZDynamicObject& value = (*kv)[0].value;
        const ZString n = ZString::AllocateFromCStr(name);
        ((void(*)(void*, const ZString*, const ZDynamicObject*))((uint8_t*)GetModuleHandleA(nullptr) + kSendNamed))(Globals::ContractsManager, &n, &value); return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
std::string IdText(const Guid& g) {
    uint32_t a; uint16_t b, c; std::memcpy(&a, g.b, 4); std::memcpy(&b, g.b + 4, 2); std::memcpy(&c, g.b + 6, 2); char t[48];
    _snprintf_s(t, sizeof t, _TRUNCATE, "%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x", a, b, c, g.b[8], g.b[9], g.b[10], g.b[11], g.b[12], g.b[13], g.b[14], g.b[15]); return t;
}
const char* EndText(uint8_t r) { return r == 1 ? "finished the mission" : r == 2 ? "failed the mission" : r == 3 ? "reached an exit" : "?"; }
bool Ends(const std::string& n) { return n == "exit_gate" || n == "ContractEnd" || n == "ContractFailed"; }

int H_Send(uint8_t* bus, ZDynamicObject* ev) { return g_Events.Send(bus, ev); }
void H_Take(uint8_t* mgr, uint32_t index, ZDynamicObject* ev) { g_Events.Take(mgr, index, ev); }
void H_KillEvent(void* self, void** who) { const void* was = t_Victim; t_Victim = who ? who[1] : nullptr; o_KillEvent(self, who); t_Victim = was; }
bool Allowed(const Guid& g) { if (!t_Frame->only) return true; for (const Guid& o : *t_Frame->only) if (o == g) return true; return false; }
uint64_t H_ObjStep(uint8_t* obj, void* ev) {
    Guid g; if (!t_Frame || !CopyIdSeh(obj, g.b)) return o_ObjStep(obj, ev); if (!Allowed(g)) return 0;
    int was[4]; std::memcpy(was, obj + kObjNeed, sizeof was); const uint64_t r = o_ObjStep(obj, ev);
    if ((r & 0xff) || std::memcmp(was, obj + kObjNeed, sizeof was)) t_Frame->moved.push_back(g); return r;
}
uint64_t H_MachineStep(uint8_t* obj, void* ev, uint64_t live) {
    Guid g; if (!t_Frame || !CopyIdSeh(obj, g.b)) return o_MachineStep(obj, ev, live); if (!Allowed(g)) return 0;
    thread_local char js[16384]; const bool have = ToJsonSeh((const ZDynamicObject*)(obj + kMachineCtx), js, sizeof js); const std::string was = have ? js : "";
    Frame* f = t_Frame; const uint64_t r = o_MachineStep(obj, ev, live);
    if ((r & 0xff) || (have && ToJsonSeh((const ZDynamicObject*)(obj + kMachineCtx), js, sizeof js) && was != js)) f->moved.push_back(g); return r;
}
}

ContractEvents::~ContractEvents() { Hooks::ZAchievementManagerSimple_OnEventSent->RemoveDetoursWithContext(this); }
void ContractEvents::Init() {
    Hooks::ZAchievementManagerSimple_OnEventSent->AddDetour(this, &ContractEvents::OnEventSent);
    o_ObjStep = (ObjStepE)InstallNearHook(kObjStep, kObjStepPro, sizeof kObjStepPro, (void*)&H_ObjStep); o_MachineStep = (MachineStepE)InstallNearHook(kMachineStep, kMachineStepPro, sizeof kMachineStepPro, (void*)&H_MachineStep);
    o_KillEvent = (KillEventE)InstallNearHook(kKillEvent, kKillEventPro, sizeof kKillEventPro, (void*)&H_KillEvent);
    if (o_ObjStep && o_MachineStep) o_Take = (TakeE)InstallNearHook(kTake, kTakePro, sizeof kTakePro, (void*)&H_Take);
    if (o_Take) o_Send = (SendE)InstallNearHook(kSend, kSendPro, sizeof kSendPro, (void*)&H_Send);
    FileLog("[GL-OBJ] objectives, equal in both games: %s (events exe+0x%X %s, objectives exe+0x%X %s, exe+0x%X %s, kills exe+0x%X %s)", o_Send ? "ready" : "NOT ACTIVE", kSend, o_Send && o_Take ? "and the mission's listener hooked" : "not hooked",
            kObjStep, o_ObjStep ? "hooked" : "prologue MISMATCH", kMachineStep, o_MachineStep ? "hooked" : "prologue MISMATCH", kKillEvent, o_KillEvent ? "hooked" : "prologue MISMATCH");
}
void ContractEvents::OnClearScene() {
    HudClear();
    Mission::Twins::Out late;
    {
        std::lock_guard l(m_Mx);
        if (!m_Obj.empty() || m_Events) FileLog("[GL-EV] clear scene: %u events, objectives tracked %zu, done in one game only %u, same thing in both games %u, given to the mission here %u", m_Events, m_Obj.size(), m_Missing, m_Twins.twins, m_Twins.fed);
        m_Twins.ReleaseAll(late); m_Twins.Clear(); m_OnWay.clear(); m_Obj.clear(); m_History.clear(); m_OutObj.clear(); m_OutEnd.clear(); m_OutEvents.clear(); m_End.Clear(); m_Finished = false; m_Events = 0; m_OfLevel = 0; m_Missing = 0; m_ActiveSince = 0;
    }
    for (auto& r : late.release) delete (Held*)r.first;
}

int ContractEvents::Give(uint8_t* bus, ZDynamicObject* ev, const std::string& name, const std::string& value, bool tell, const std::vector<Guid>* only, bool hand) {
    const uint32_t next = *(const uint32_t*)(bus + kBusCount);
    { std::lock_guard l(m_Mx); if (m_OnWay.size() > 4000) m_OnWay.clear(); m_OnWay[next] = { name, value, tell, only != nullptr, hand, only ? *only : std::vector<Guid>() }; }
    const int r = o_Send(bus, ev); if ((uint32_t)r != next) { std::lock_guard l(m_Mx); auto n = m_OnWay.extract(next); if (n) { n.key() = (uint32_t)r; m_OnWay.insert(std::move(n)); } }
    return r;
}
static bool ReadEvent(const ZDynamicObject* ev, std::string& name, std::string& value) {
    thread_local char js[24576]; if (!ToJsonSeh(ev, js, sizeof js)) return false;
    const std::string text = js; name = Json::Get(text, "Name"); value = Json::Get(text, "Value"); if (name.size() >= 2 && name[0] == '"') name = name.substr(1, name.size() - 2); return !name.empty();
}
void ContractEvents::Take(uint8_t* mgr, uint32_t index, ZDynamicObject* ev) {
    OnWay w; bool known = false; { std::lock_guard l(m_Mx); const auto i = m_OnWay.find(index); if (i != m_OnWay.end()) { w = std::move(i->second); m_OnWay.erase(i); known = true; } }
    if (!known && ReadEvent(ev, w.name, w.value) && !Mission::Lifecycle(w.name.c_str())) {
        known = w.tell = true; const uint64_t now = GetTickCount64(), did = g_HandMs; w.hand = did && now - did < Mission::kHandMs; std::string detail; Mission::Twins::Do what = Mission::Twins::Do::Send;
        { std::lock_guard l(m_Mx); ++m_OfLevel; if (m_Active) what = m_Twins.OnOwn(w.name, w.value, false, now, detail, nullptr, w.hand); }
        if (what == Mission::Twins::Do::Drop) { FileLog("[GL-OBJ] event %s of this level is late: the mission already has it from the other game", w.name.c_str()); return; }
    }
    Frame f; f.only = w.fed ? &w.only : nullptr; Frame* const was = t_Frame; t_Frame = known ? &f : nullptr; o_Take(mgr, index, ev); t_Frame = was; if (!known) return;
    std::lock_guard l(m_Mx);
    for (const Guid& g : f.moved) { auto& h = m_History[IdText(g)]; if (h.size() < kHistory && w.value.size() <= kMaxValue) h.push_back({ w.name, w.value, { g } }); }
    if (m_Logged < kLogEvents) for (const Guid& g : f.moved) FileLog("[GL-OBJ] event %s moved objective %s here%s", w.name.c_str(), IdText(g).c_str(), w.fed ? " (it happened in the other game)" : "");
    if (w.fed && f.moved.size() != w.only.size()) FileLog("[GL-OBJ] event %s of the other game moved %zu objectives here, there it was %zu", w.name.c_str(), f.moved.size(), w.only.size());
    if (w.tell && m_Active && (!f.moved.empty() || Mission::IsKill(w.name.c_str()))) Queue(w.name, w.value, f.moved, false, w.hand);
}
void ContractEvents::Queue(const std::string& name, const std::string& value, const std::vector<Guid>& moved, bool heal, bool hand) {
    if (name.empty() || name.size() > 60 || value.size() > kMaxValue || m_OutEvents.size() >= 256) return;
    MissionEventHeader h{}; h.Seq = ++m_Seq; h.Moved = (uint8_t)(moved.size() < 40 ? moved.size() : 40); h.Flags = (heal ? 1 : 0) | (hand ? 2 : 0); h.TextLen = (uint16_t)(name.size() + 1 + value.size());
    std::vector<uint8_t> b(sizeof h + h.Moved * 16u + h.TextLen); uint8_t* p = b.data(); std::memcpy(p, &h, sizeof h); p += sizeof h; for (int i = 0; i < h.Moved; ++i, p += 16) std::memcpy(p, moved[i].b, 16);
    std::memcpy(p, name.c_str(), name.size() + 1); std::memcpy(p + name.size() + 1, value.data(), value.size()); m_OutEvents.push_back(std::move(b));
}
int ContractEvents::Send(uint8_t* bus, ZDynamicObject* ev) {
    const bool fed = t_Fed; const std::vector<Guid>* only = t_FedOnly; t_Fed = false; t_FedOnly = nullptr;
    std::string name, value; if (!ReadEvent(ev, name, value)) name.clear();
    if (Mission::Lifecycle(name.c_str())) {
        if (Ends(name)) { Mission::Twins::Out late; { std::lock_guard l(m_Mx); m_Twins.ReleaseAll(late); } Release(late); }
        return o_Send(bus, ev);
    }
    if (fed) { static const std::vector<Guid> none; { std::lock_guard l(m_Mx); m_Score.NotMine(name, value, GetTickCount64()); } return Give(bus, ev, name, value, false, only ? only : &none); }
    bool byPeer = false;
    if (Mission::IsKill(name.c_str())) { byPeer = t_Victim && NpcSyncPeerCaused(t_Victim); if (!t_Victim && o_KillEvent && !m_NoVictim++) FileLog("[GL-OBJ] a %s was reported from outside exe+0x%X: it counts as this player's own", name.c_str(), kKillEvent); }
    std::string detail; Mission::Twins::Do what = Mission::Twins::Do::Send; Held* held = nullptr;
    if (byPeer) { held = new Held; held->name = name; held->value = value; held->bus = bus; if (!CopyEventSeh(&held->event, ev)) { delete held; held = nullptr; byPeer = false; } }
    const uint64_t now = GetTickCount64(), did = g_HandMs; const bool hand = did && now - did < Mission::kHandMs;
    { std::lock_guard l(m_Mx); if (byPeer) m_Score.NotMine(name, value, now); if (m_Active) what = m_Twins.OnOwn(name, value, byPeer, now, detail, held, hand); }
    if (what == Mission::Twins::Do::Hold) return *(const int*)(bus + kBusCount);
    if (what == Mission::Twins::Do::Drop) { delete held; FileLog("[GL-OBJ] event %s is late here: the mission already has it from the other game", name.c_str()); return *(const int*)(bus + kBusCount); }
    if (!detail.empty()) { value = Mission::WithDetails(value, detail); const std::string all = "{\"Value\":" + value + "}"; const int s = SetValueSeh(ev, all.c_str(), all.size()); if (s != 1) FileLog("[GL-OBJ] the friend's version of %s could not be used (%d)", name.c_str(), s); }
    delete held; return Give(bus, ev, name, value, !byPeer, nullptr, hand);
}
std::string ContractEvents::Report(const std::string& name, const std::string& json) {
    if (!o_Send) return "not active"; const std::string js = "{\"Value\":" + (json.empty() ? std::string("\"\"") : json) + "}"; const int r = FeedSeh(name.c_str(), js.c_str(), js.size());
    return r == 1 ? "ok" : r == -2 ? "the value is not JSON" : "FAULT";
}
void ContractEvents::Release(Mission::Twins::Out& out) {
    for (auto& [tag, detail] : out.release) {
        Held* h = (Held*)tag; if (!h) continue;
        if (!detail.empty()) { h->value = Mission::WithDetails(h->value, detail); const std::string all = "{\"Value\":" + h->value + "}"; const int s = SetValueSeh(&h->event, all.c_str(), all.size()); if (s != 1) FileLog("[GL-OBJ] the friend's version of %s could not be used (%d)", h->name.c_str(), s); }
        Give(h->bus, &h->event, h->name, h->value, false, nullptr); delete h;
    }
    out.release.clear();
}

DEFINE_DETOUR_WITH_CONTEXT(ContractEvents, void, OnEventSent, ZAchievementManagerSimple* th, uint32_t eventIndex, const ZDynamicObject& event) {
    thread_local char js[24576];
    if (!ToJsonSeh(&event, js, sizeof js) && !js[0]) { std::lock_guard l(m_Mx); if (++m_Faults <= 3) FileLog("[GL-EV] an event could not be read"); return HookResult<void>(HookAction::Continue()); }
    std::string name, id; Json::String(js, "Name", name); const uint64_t now = GetTickCount64();
    std::lock_guard l(m_Mx);
    ++m_Events;
    if (name == "ContractStart") { std::string session; Json::String(js, "ContractSessionId", session); m_Score.On(name, Json::Get(js, "Value"), session, now); m_ScoreTheirs = {}; m_ScoreToldMs = 0; m_ScoreShared = false; }
    else m_Score.On(name, Json::Get(js, "Value"), {}, now);
    if (m_Logged < kLogEvents) { ++m_Logged; FileLog("[GL-EV] #%u %s %.*s", eventIndex, name.empty() ? "?" : name.c_str(), (int)kJsonChars, js); }
    if (name == "BodyFound" || name == "AccidentBodyFound") { const char* b = strstr(js, "\"DeadBody\""); std::string who; if (b) Json::String(b, "RepositoryId", who); HudBodyFound(who.c_str()); }
    if (name == "ObjectiveCompleted") {
        if (!Json::String(js, "Id", id) || id.size() > 47) { FileLog("[GL-OBJ] ObjectiveCompleted without an Id"); return HookResult<void>(HookAction::Continue()); }
        Obj& o = m_Obj[id]; if (!o.hereMs) o.hereMs = now;
        FileLog("[GL-OBJ] objective %s completed here%s", id.c_str(), o.thereMs ? " (the other game already had it)" : "");
        if (m_Active) { ObjectivePayload p{}; p.Kind = 1; p.Seq = ++m_ObjTx; strncpy_s(p.Id, id.c_str(), _TRUNCATE); if (m_OutObj.size() < 64) m_OutObj.push_back(p); }
    } else if (name == "ContractFailed" && strstr(js, "OnRestartLevel")) {
        FileLog("[GL-EV] the contract session ends because the level restarts");
    } else if (Ends(name) && m_Active) {
        MissionEndPayload p{}; p.Reason = name == "exit_gate" ? 3 : name == "ContractEnd" ? 1 : 2; if (p.Reason == 1) p.ScoreHint = EndHowSeh(); m_Finished = m_Finished || p.Reason == 1;
        if (m_OutEnd.size() < 8) m_OutEnd.push_back(p);
        FileLog("[GL-EV] this player %s (%s): telling the other game", EndText(p.Reason), name.c_str());
    }
    return HookResult<void>(HookAction::Continue());
}

void ContractEvents::TheirBody(const char* p_Actor) { std::lock_guard l(m_Mx); m_Score.TheirBody(p_Actor ? p_Actor : "", GetTickCount64()); }
void ContractEvents::TheirCrowd() { std::lock_guard l(m_Mx); m_Score.TheirCrowd(); }
void ContractEvents::ScoreStep(bool p_Active, uint64_t p_NowMs, std::vector<uint8_t>& p_Packet, std::string& p_Line) {
    const Score::Numbers mine = m_Score.Mine(); const uint64_t since = p_NowMs - m_ScoreToldMs;
    if (p_Active && ((mine.done && !m_ScoreTold.done) || (since >= Score::kSendMs && (m_Score.Telling() || !(mine == m_ScoreTold))) || since >= Score::kAgainMs)) {
        const std::vector<uint32_t> noticed = m_Score.Tell(32); ScoreHeader h{}; std::memcpy(h.N, mine.n, sizeof h.N); h.Done = mine.done; h.Count = (uint8_t)noticed.size();
        p_Packet.resize(sizeof h + noticed.size() * 4); std::memcpy(p_Packet.data(), &h, sizeof h); if (!noticed.empty()) std::memcpy(p_Packet.data() + sizeof h, noticed.data(), noticed.size() * 4);
        m_ScoreTold = mine; m_ScoreToldMs = p_NowMs; m_ScoreShared = true;
    }
    if (!m_ScoreShared) return;
    std::string line = Score::Line(m_Score.Session(), mine, m_ScoreTheirs); if (line.empty() || line == m_ScoreLine || (p_NowMs - m_ScoreFileMs < Score::kSendMs && !mine.done && !m_ScoreTheirs.done)) return;
    m_ScoreFileMs = p_NowMs; m_ScoreLine = p_Line = std::move(line);
}
static bool WriteScore(const std::string& line) {
    const std::string file = LocalGhost::ServerDir() + "\\..\\gl-eos-score", made = file + ".tmp"; HANDLE h = CreateFileA(made.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false; DWORD n = 0; const bool ok = WriteFile(h, line.data(), (DWORD)line.size(), &n, nullptr) && n == line.size(); CloseHandle(h);
    return ok && MoveFileExA(made.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING);
}
void ContractEvents::Tick(bool p_Active, uint64_t p_NowMs, const SendFn& p_Send) {
    std::vector<uint8_t> score; std::string line;
    uint32_t how = 0; bool finish = false; std::vector<ObjectivePayload> obj; std::vector<MissionEndPayload> end; std::vector<std::vector<uint8_t>> events; Mission::Twins::Out out; const bool running = p_Active && RunningSeh(), leaving = running && Ghost().ExitLeaving();
    {
        std::lock_guard l(m_Mx);
        if (p_Active && !m_Active) {
            m_ActiveSince = p_NowMs; for (auto& [id, o] : m_Obj) { o.healed = o.reported = false; if (o.hereMs && m_OutObj.size() < 64) { ObjectivePayload p{}; p.Kind = 1; p.Seq = ++m_ObjTx; strncpy_s(p.Id, id.c_str(), _TRUNCATE); m_OutObj.push_back(p); } }
        }
        m_Active = p_Active; m_Score.Link(m_PingMs, Ghost().m_IsHost); ScoreStep(p_Active, p_NowMs, score, line);
        if (!p_Active) { m_Twins.ReleaseAll(out); m_OutObj.clear(); m_OutEnd.clear(); m_OutEvents.clear(); }
        else {
            m_Twins.Tick(p_NowMs, running, out); finish = m_End.Due(running, leaving, p_NowMs, how);
            for (auto& [id, o] : m_Obj) {
                if (o.reported || (o.hereMs && o.thereMs)) continue;
                const uint64_t at = o.hereMs ? o.hereMs : o.thereMs, since = at > m_ActiveSince ? at : m_ActiveSince; if (p_NowMs - since < kAgreeMs) continue;
                if (o.hereMs && !o.healed) {
                    o.healed = true; const auto h = m_History.find(id); const size_t n = h == m_History.end() ? 0 : h->second.size();
                    FileLog("[GL-OBJ] objective %s is done here and not in the other game: it gets the %zu events that led to it", id.c_str(), n); if (n) for (const auto& e : h->second) Queue(e.name, e.value, e.moved, true);
                }
                if (p_NowMs - since < 2 * kAgreeMs + kHistory * 200) continue;
                o.reported = true; ++m_Missing;
                FileLog("[GL-OBJ] DIFFERENT: objective %s completed %s %llu s ago, not %s", id.c_str(), o.hereMs ? "here" : "in the other game", (unsigned long long)((p_NowMs - at) / 1000), o.hereMs ? "in the other game" : "here");
            }
            obj.swap(m_OutObj); end.swap(m_OutEnd); events.swap(m_OutEvents); m_EvTx += (uint32_t)events.size(); m_EndTx += (uint32_t)end.size();
        }
    }
    if (o_Send) {
        Release(out);
        for (const auto& e : out.feed) {
            const std::string js = "{\"Value\":" + (e.value.empty() ? std::string("\"\"") : e.value) + "}"; t_Fed = true; t_FedOnly = &e.moved; const int r = FeedSeh(e.name.c_str(), js.c_str(), js.size()); t_Fed = false; t_FedOnly = nullptr;
            FileLog("[GL-OBJ] event %s of the other game%s, for %zu objectives -> %s", e.name.c_str(), e.heal ? " (history)" : "", e.moved.size(), r == 1 ? "given to the mission" : r == -2 ? "unreadable" : "FAULT");
        }
    }
    if (finish) FileLog("[GL-EV] the mission is over in the other game and still runs here: finished here too -> %d", FinishSeh(how));
    for (const auto& b : events) p_Send(PacketType::MissionEvent, b.data(), b.size(), true);
    for (const auto& p : obj) p_Send(PacketType::Objective, &p, sizeof p, true);
    for (const auto& p : end) p_Send(PacketType::MissionEnd, &p, sizeof p, true);
    if (!score.empty()) p_Send(PacketType::Score, score.data(), score.size(), true);
    if (!line.empty()) { static bool told = false; const bool ok = WriteScore(line); if (!ok && !told) { told = true; FileLog("[GL-SCORE] the numbers of both players could not be written for the end screen (%lu)", GetLastError()); } }
}

void ContractEvents::OnPacket(PacketType p_Type, const uint8_t* p_Body, size_t p_Len) {
    const uint64_t now = GetTickCount64();
    if (p_Type == PacketType::MissionEvent) {
        MissionEventHeader h; if (p_Len < sizeof h) return; std::memcpy(&h, p_Body, sizeof h); if (h.Moved > 40 || p_Len != sizeof h + h.Moved * 16u + h.TextLen) return;
        Mission::Event e; const uint8_t* p = p_Body + sizeof h; for (int i = 0; i < h.Moved; ++i, p += 16) { Guid g; std::memcpy(g.b, p, 16); e.moved.push_back(g); }
        const std::string t((const char*)p, h.TextLen); const size_t z = t.find('\0'); if (z == std::string::npos || !z || z > 63) return;
        e.name = t.substr(0, z); e.value = t.substr(z + 1); e.heal = h.Flags & 1; e.hand = (h.Flags & 2) != 0; if (Mission::Lifecycle(e.name.c_str())) return;
        Mission::Twins::Out out; { std::lock_guard l(m_Mx); ++m_EvRx; if (!e.heal) m_Score.Claimed(e.name, e.value, now); m_Twins.OnRemote(std::move(e), now, out); } if (o_Send) Release(out); return;
    }
    if (p_Type == PacketType::Objective) {
        if (p_Len < sizeof(ObjectivePayload)) return;
        ObjectivePayload p; std::memcpy(&p, p_Body, sizeof p); p.Id[sizeof p.Id - 1] = 0; if (p.Kind != 1 || !p.Id[0]) return;
        std::lock_guard l(m_Mx); ++m_ObjRx;
        Obj& o = m_Obj[p.Id]; if (!o.thereMs) o.thereMs = now;
        FileLog("[GL-OBJ] objective %s completed in the other game%s", p.Id, o.hereMs ? ", here too" : o.reported ? "" : ", not here yet");
        if (o.reported && o.hereMs) FileLog("[GL-OBJ] objective %s now done in both games", p.Id);
        return;
    }
    if (p_Type == PacketType::Score) {
        ScoreHeader h; if (p_Len < sizeof h) return; std::memcpy(&h, p_Body, sizeof h); if (p_Len != sizeof h + h.Count * 4u) return;
        std::lock_guard l(m_Mx); const bool ended = h.Done && !m_ScoreTheirs.done; std::memcpy(m_ScoreTheirs.n, h.N, sizeof h.N); m_ScoreTheirs.done = h.Done != 0;
        for (int i = 0; i < h.Count; ++i) { uint32_t who; std::memcpy(&who, p_Body + sizeof h + i * 4, 4); m_Score.TheirNoticed(who); }
        if (ended) { const auto m = m_Score.Mine(); FileLog("[GL-SCORE] end screen, this player / the other one: unnoticed kills %u/%u, pacified %u/%u, killed %u/%u, hidden %u/%u, disguises %u/%u, ruined %u/%u, deaths %u/%u", m.n[0], h.N[0], m.n[1], h.N[1], m.n[2], h.N[2], m.n[3], h.N[3], m.n[4], h.N[4], m.n[5], h.N[5], m.n[6], h.N[6]); }
        return;
    }
    if (p_Type == PacketType::MissionEnd) {
        if (p_Len < sizeof(MissionEndPayload)) return;
        MissionEndPayload p; std::memcpy(&p, p_Body, sizeof p); if (p.Reason < 1 || p.Reason > 3) return;
        std::lock_guard l(m_Mx); ++m_EndRx; if (p.Reason == 1 && !m_Finished) m_End.Theirs(now, p.ScoreHint);
        FileLog("[GL-EV] the other player %s", EndText(p.Reason));
    }
}

bool ContractEvents::Finished() { std::lock_guard l(m_Mx); return m_Finished; }

void ContractEvents::LogStats() {
    std::lock_guard l(m_Mx);
    FileLog("[GL-EV] stats: events %u (%u of the level), sent %u received %u, same thing in both games %u, with the friend's details %u, without %u, given to the mission here %u, late %u, waiting %zu | objectives sent %u received %u, done in one game only %u | mission end sent %u received %u, unreadable %u",
            m_Events, m_OfLevel, m_EvTx, m_EvRx, m_Twins.twins, m_Twins.detailed, m_Twins.plain, m_Twins.fed, m_Twins.late, m_Twins.Waiting(), m_ObjTx, m_ObjRx, m_Missing, m_EndTx, m_EndRx, m_Faults);
}
}
