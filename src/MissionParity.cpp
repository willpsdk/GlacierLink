#include "SharedWorld.h"
#include "MissionParity.h"
#include "MissionExtras.h"
#include "SceneShare.h"
#include <Windows.h>
#include "EntityKey.h"
#include "FileLog.h"
#include "Globals.h"
#include "Functions.h"
#include "imgui.h"
#include <IModSDK.h>
#include <Glacier/Pins.h>
#include <cstring>

namespace GL {
static MissionParity g_Parity;
MissionParity& Parity() { return g_Parity; }
static thread_local bool t_ApplyingPin = false;

static uint64_t NowUs() {
    LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
    return uint64_t(c.QuadPart / f.QuadPart) * 1000000ull + uint64_t(c.QuadPart % f.QuadPart) * 1000000ull / uint64_t(f.QuadPart);
}
static bool SehKey(const ZEntityRef* e, uint64_t* out) {
    __try { *out = EntityKey(*e); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static int SehData(const ZObjectRef* d, uint8_t* kind, uint32_t* val) {
    __try {
        *kind = 0; *val = 0;
        if (const STypeID* tid = d->GetTypeID()) {
            const IType* ti = tid->GetTypeInfo(); const char* n = ti ? ti->pszTypeName : nullptr; void* p = d->GetData();
            if (n && p) {
                if (!std::strcmp(n, "bool")) { *kind = 1; *val = *(bool*)p ? 1 : 0; }
                else if (!std::strcmp(n, "int32")) { *kind = 2; std::memcpy(val, p, 4); }
                else if (!std::strcmp(n, "float32")) { *kind = 3; std::memcpy(val, p, 4); }
            }
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

static int SceneEdge(uint32_t pin) {
    switch ((ZHMPin)(int32_t)pin) {
    case ZHMPin::OnHitmanEnter: case ZHMPin::OnEnter: return 1;
    case ZHMPin::OnHitmanExit: case ZHMPin::OnHitmanLeave:
    case ZHMPin::OnLeave: case ZHMPin::OnExit: return -1;
    default: return 0;
    }
}
static bool TriggerIdentity(const ZEntityRef* ref, uint64_t& key) {
    __try {
        if (!ref || !*ref) return false;
        auto type=(*ref)->GetType();
        if (!type || !type->m_nEntityID || !type->m_pInterfaceData) return false;
        for (const auto& entry : *type->m_pInterfaceData) {
            const IType* info=entry.m_Type ? entry.m_Type->GetTypeInfo() : nullptr;
            const char* name=info ? info->pszTypeName : nullptr;
            if (!name) continue;
            if (!std::strcmp(name,"ZVolumeTriggerEntity") || !std::strcmp(name,"ZVolumeTriggerListenerEntity")
                || !std::strcmp(name,"ZSpatialGhostTriggerEntity") || !std::strcmp(name,"ZHeroSensorConditionEntity")) {
                key=EntityKey(*ref);
                return key!=0;
            }
        }
    } __except(EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
void MissionParity::RegisterTrigger(const ZEntityRef* ref) {
    uint64_t key=0;
    if (!TriggerIdentity(ref,key)) return;
    std::lock_guard lock(m_Mx);
    m_Triggers[key]=*ref;
}
static bool SceneData(const ZObjectRef& obj, MissionPinPayload& p) {
    __try {
        auto tid=obj.GetTypeID();
        if (!tid || !obj.GetData()) return true;
        auto ti=tid->GetTypeInfo();
        if (!ti || !ti->pszTypeName) return false;
        if (!std::strcmp(ti->pszTypeName,"ZEntityRef")) {
            const auto hero=SDK()->GetLocalPlayer();
            if (!hero || !(hero.m_entityRef==*static_cast<const ZEntityRef*>(obj.GetData()))) return false;
            p.DataKind=4;
            return true;
        }
        return SehData(&obj,&p.DataKind,&p.Data) && p.DataKind!=0;
    } __except(EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool MissionParity::IsObjectivePin(uint32_t pin) {
    switch ((ZHMPin)(int32_t)pin) {
    case ZHMPin::ObjectiveActivate: case ZHMPin::ObjectiveCompleted: case ZHMPin::ObjectiveCompletedHudDisplayed:
    case ZHMPin::ObjectiveFailed: case ZHMPin::ObjectiveFailedHudDisplayed: case ZHMPin::ObjectiveUpdate:
    case ZHMPin::PrimaryObjectiveCompleted: case ZHMPin::PrimaryObjectiveFailed:
    case ZHMPin::SecondaryObjectiveCompleted: case ZHMPin::SecondaryObjectiveFailed:
    case ZHMPin::OnNonTargetObjectiveCompleted: case ZHMPin::OnShowExitObjective:
    case ZHMPin::NewObjectiveAtStartHudDisplayed: case ZHMPin::NewObjectiveDuringLevelHudDisplayed:
    case ZHMPin::RemovalOfObjectiveHudDisplayed: case ZHMPin::DisplayingObjectivesBarWithoutChanges: case ZHMPin::HidingObjectivesBar:
    case ZHMPin::OnChallengeCompleted: case ZHMPin::ChallengeComplete: case ZHMPin::ChallengePartiallyComplete:
    case ZHMPin::OnBaseScoreUpdate: case ZHMPin::ScoreAwesome: case ZHMPin::ScoreCommon: case ZHMPin::ScoreFail:
    case ZHMPin::ScoreFair: case ZHMPin::ScoreGood: case ZHMPin::ScoreStartUpdate: case ZHMPin::ScoreStopUpdate:
        return true;
    default: return false;
    }
}
bool MissionParity::IsMissionPin(uint32_t pin) {
    if (IsObjectivePin(pin)) return true;
    switch ((ZHMPin)(int32_t)pin) {
    case ZHMPin::OnCameraDestroyed: case ZHMPin::OnHandleDisableCamera: case ZHMPin::OnHandleBreakRecorder:
    case ZHMPin::OnSafeRoomCompromised: case ZHMPin::OnLockdownEnd:
        return true;
    default: return false;
    }
}
const char* MissionParity::PinLabel(uint32_t pin) {
    switch ((ZHMPin)(int32_t)pin) {
    case ZHMPin::ObjectiveCompleted: return "ObjectiveCompleted";
    case ZHMPin::ObjectiveFailed: return "ObjectiveFailed";
    case ZHMPin::ObjectiveActivate: return "ObjectiveActivate";
    case ZHMPin::ObjectiveUpdate: return "ObjectiveUpdate";
    case ZHMPin::PrimaryObjectiveCompleted: return "PrimaryObjectiveCompleted";
    case ZHMPin::SecondaryObjectiveCompleted: return "SecondaryObjectiveCompleted";
    case ZHMPin::ChangedDisguise: return "ChangedDisguise";
    case ZHMPin::DisguiseBlown: return "DisguiseBlown";
    case ZHMPin::OnCameraDestroyed: return "OnCameraDestroyed";
    case ZHMPin::OnHandleBreakRecorder: return "OnHandleBreakRecorder";
    case ZHMPin::OnCompromised: return "OnCompromised";
    case ZHMPin::OnChallengeCompleted: return "OnChallengeCompleted";
    case ZHMPin::OnShowExitObjective: return "OnShowExitObjective";
    default: return "MissionPin";
    }
}

struct PinRate { uint64_t lastUs; uint32_t data; uint8_t kind; };
static std::unordered_map<uint64_t, PinRate> s_PinRate;
static uint64_t s_PinThrottled = 0, s_PinThrottleLogAt = 0;
static bool PinThrottle(uint64_t key, uint32_t pin, uint8_t dir, uint8_t kind, uint32_t data, uint64_t now) {
    const uint64_t k = (key * 0x9E3779B97F4A7C15ull) ^ (((uint64_t)pin) << 1) ^ dir;
    auto it = s_PinRate.find(k);
    if (it != s_PinRate.end()) {
        PinRate& r = it->second; const uint64_t dt = now - r.lastUs;
        if ((r.kind == kind && r.data == data && dt < 1000000) || dt < 100000) {
            ++s_PinThrottled;
            if (now - s_PinThrottleLogAt > 10000000) { s_PinThrottleLogAt = now; FileLog("[GL-MP] pin throttle: %llu repeated/continuous pins coalesced (last pin=%08x)", (unsigned long long)s_PinThrottled, pin); }
            return true;
        }
        r.lastUs = now; r.data = data; r.kind = kind; return false;
    }
    if (s_PinRate.size() > 20000) s_PinRate.clear();
    s_PinRate[k] = PinRate{ now, data, kind }; return false;
}

MissionParity::~MissionParity() {
    Hooks::SignalOutputPin->RemoveDetoursWithContext(this);
    Hooks::SignalInputPin->RemoveDetoursWithContext(this);
}
void MissionParity::Init() {
    Hooks::SignalOutputPin->AddDetour(this, &MissionParity::OnOutPin);
    Hooks::SignalInputPin->AddDetour(this, &MissionParity::OnInPin);
    FileLog("[GL-MP] MissionParity init: OUT/IN pin mirror (objectives/disguise/camera/score)");
    Extras().Init();
}
void MissionParity::OnClearScene() {
    std::lock_guard l(m_Mx);
    m_Triggers.clear(); m_LocalInside.clear(); m_RemoteInside.clear();
    m_ByKey.clear(); m_ByEnt.clear(); m_SuppressUntil.clear(); m_LocalObjUntil.clear(); m_Out.clear(); s_PinRate.clear();
    Extras().OnClearScene();
}

DEFINE_DETOUR_WITH_CONTEXT(MissionParity, bool, OnOutPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data) {
    {
        const char* tn = nullptr; int k = -1;
        switch ((int32_t)pinId) { case -488520781: tn = "Trespassing"; k = 0; break; case 1227186950: tn = "InTrespassArea"; k = 1; break; case -268470332: tn = "InTrespassEntryArea"; k = 2; break; case 567961179: tn = "DeepTrespassing"; k = 3; break; case -255728412: tn = "HitmanTrespassingSpotted"; k = 4; break; }
        if (tn) { static uint64_t last[5]; static uint32_t cnt[5]; ++cnt[k]; const uint64_t n = NowUs(); if (n - last[k] > 1000000) { last[k] = n; FileLog("[GR-16] trespass pin %s ent=%p (n=%u)", tn, (void*)entity.GetEntity(), cnt[k]); } }
    }
    if (!t_ApplyingPin && m_Active && entity && SceneEdge(pinId)) {
        MissionPinPayload p{}; p.Pin=pinId;
        uint64_t key=0;
        if (!TriggerIdentity(&entity,key)) return HookResult<bool>(HookAction::Continue());
        p.Key=key;
        const bool supported=SceneData(data,p);
        std::lock_guard lock(m_Mx);
        m_Triggers[key]=entity;
        const bool enter=SceneEdge(pinId)>0;
        if (!supported || m_Out.size()>=1024) {
            static unsigned skipped=0;
            if (++skipped<=32) FileLog("[GL-SCENE] skipped key=%016llx pin=%08x supported=%d",(unsigned long long)key,pinId,(int)supported);
            return HookResult<bool>(HookAction::Continue());
        }
        const bool changed=enter ? m_LocalInside.insert(key).second : m_LocalInside.erase(key)!=0;
        if (changed) m_Out.push_back(p);
        if (changed) FileLog("[GL-SCENE] local key=%016llx pin=%08x edge=%d supported=%d",(unsigned long long)key,pinId,SceneEdge(pinId),(int)supported);
        return HookResult<bool>(HookAction::Continue());
    }
    if (t_ApplyingPin || !m_Active || !entity || !IsMissionPin(pinId)) return HookResult<bool>(HookAction::Continue());
    uint64_t key = 0; if (!SehKey(&entity, &key)) return HookResult<bool>(HookAction::Continue());
    std::lock_guard l(m_Mx);
    m_ByKey[key] = entity; m_ByEnt[entity.GetEntity()] = key; Extras().NoteEntity(key, entity);
    const uint64_t now = NowUs();
    if (IsObjectivePin(pinId) && !m_IsHost) {
        m_LocalObjUntil[(((uint64_t)pinId) << 32) ^ key] = now + 2000000;
        ++m_PinBlockedClient;
        return HookResult<bool>(HookAction::Continue());
    }
    auto sup = m_SuppressUntil.find(key);
    if (sup != m_SuppressUntil.end() && now < sup->second) { ++m_PinEcho; return HookResult<bool>(HookAction::Continue()); }
    MissionPinPayload p{}; p.Key = key; p.Pin = pinId; p.Dir = 0; SehData(&data, &p.DataKind, &p.Data);
    if (PinThrottle(key, pinId, 0, p.DataKind, p.Data, now)) return HookResult<bool>(HookAction::Continue());
    if (m_Out.size() < 1024) m_Out.push_back(p);
    if (m_LogPins < 40 || (m_LogPins % 50) == 0)
        FileLog("[GL-MP] pin OUT capture #%u %s pin=%08x key=%016llx host=%d", m_LogPins, PinLabel(pinId), pinId, (unsigned long long)key, (int)m_IsHost);
    ++m_LogPins;
    return HookResult<bool>(HookAction::Continue());
}
DEFINE_DETOUR_WITH_CONTEXT(MissionParity, bool, OnInPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data) {
    if (t_ApplyingPin || !m_Active || !entity || !IsMissionPin(pinId)) return HookResult<bool>(HookAction::Continue());
    uint64_t key = 0; if (!SehKey(&entity, &key)) return HookResult<bool>(HookAction::Continue());
    std::lock_guard l(m_Mx);
    m_ByKey[key] = entity; m_ByEnt[entity.GetEntity()] = key; Extras().NoteEntity(key, entity);
    const uint64_t now = NowUs();
    if (IsObjectivePin(pinId) && !m_IsHost) {
        m_LocalObjUntil[(((uint64_t)pinId) << 32) ^ key] = now + 2000000;
        ++m_PinBlockedClient;
        return HookResult<bool>(HookAction::Continue());
    }
    auto sup = m_SuppressUntil.find(key);
    if (sup != m_SuppressUntil.end() && now < sup->second) { ++m_PinEcho; return HookResult<bool>(HookAction::Continue()); }
    MissionPinPayload p{}; p.Key = key; p.Pin = pinId; p.Dir = 1; SehData(&data, &p.DataKind, &p.Data);
    if (PinThrottle(key, pinId, 1, p.DataKind, p.Data, now)) return HookResult<bool>(HookAction::Continue());
    if (m_Out.size() < 1024) m_Out.push_back(p);
    if (m_LogPins < 40 || (m_LogPins % 50) == 0)
        FileLog("[GL-MP] pin IN capture #%u %s pin=%08x key=%016llx", m_LogPins, PinLabel(pinId), pinId, (unsigned long long)key);
    ++m_LogPins;
    return HookResult<bool>(HookAction::Continue());
}

static int ApplyPinSeh(ZEntityRef* e, uint32_t pin, uint8_t dir, uint8_t dataKind, uint32_t data) {
    __try {
        ZObjectRef obj;
        if (dataKind == 1) obj = ZObjectRef::From<bool>(data != 0);
        else if (dataKind == 2) { int32_t v; std::memcpy(&v, &data, 4); obj = ZObjectRef::From<int32_t>(v); }
        else if (dataKind == 3) { float v; std::memcpy(&v, &data, 4); obj = ZObjectRef::From<float>(v); }
        else if (dataKind == 4) {
            auto hero=SDK()->GetLocalPlayer();
            if (!hero || !hero.m_entityRef) return 0;
            obj=ZObjectRef::From<ZEntityRef>(hero.m_entityRef);
        }
        if (dir == 1) e->SignalInputPin(pin, obj);
        else e->SignalOutputPin(pin, obj);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

void MissionParity::Tick(bool p_Active, bool p_IsHost, uint64_t p_NowUs, const SendFn& p_Send) {
    if (p_Active && !m_Active) {
        std::lock_guard lock(m_Mx);
        FileLog("[GL-SCENE] scene trigger index: %zu",m_Triggers.size());
    }
    m_Active = p_Active; m_IsHost = p_IsHost;
    SharedZonesTick(p_Active, p_NowUs, [&](uint64_t key, bool on) {
        MissionPinPayload z{}; z.Key = key; z.Dir = 2; z.Data = on; p_Send(PacketType::MissionPin, &z, sizeof z, true); ++m_ZoneTx;
    });
    if (!p_Active) return;
    std::vector<MissionPinPayload> out;
    { std::lock_guard l(m_Mx); out.swap(m_Out); }
    {
        static uint64_t s_Dropped = 0, s_LogAt = 0; size_t n = 0;
        for (const auto& p : out) {
            if (n >= 24) {
                std::lock_guard l(m_Mx);
                auto at=m_Out.begin();
                for (auto q=&p; q!=out.data()+out.size(); ++q) {
                    if (SceneEdge(q->Pin) && m_Out.size()<1024) at=m_Out.insert(at,*q)+1;
                    else ++s_Dropped;
                }
                break;
            }
            p_Send(PacketType::MissionPin, &p, sizeof(p), true); ++m_PinTx; ++n;
            if (SceneEdge(p.Pin)) FileLog("[GL-SCENE] tx key=%016llx pin=%08x",(unsigned long long)p.Key,p.Pin);
        }
        if (s_Dropped && p_NowUs - s_LogAt > 5000000) { s_LogAt = p_NowUs; FileLog("[GR-6] pin tx budget: %llu pins dropped (24/tick cap)", (unsigned long long)s_Dropped); }
    }
}

void MissionParity::OnPacket(PacketType p_Type, const uint8_t* p_Body, size_t p_Len) {
    if (p_Type == PacketType::MissionPin) {
        if (p_Len < sizeof(MissionPinPayload)) return;
        MissionPinPayload p; std::memcpy(&p, p_Body, sizeof(p));
        if (p.Dir == 2) { ++m_ZoneRx; if (m_Active) SharedZonesOnPeer(p.Key, p.Data != 0); return; }
        ++m_PinRx;
        if (const int edge=SceneEdge(p.Pin)) {
            if (!m_Active || p.Dir || p.DataKind>4) return;
            ZEntityRef trigger;
            {
                std::lock_guard lock(m_Mx);
                auto it=m_Triggers.find(p.Key);
                uint64_t check=0;
                if (it==m_Triggers.end() || !TriggerIdentity(&it->second,check) || check!=p.Key) {
                    ++m_PinUnresolved;
                    FileLog("[GL-SCENE] missing trigger key=%016llx indexed=%zu",(unsigned long long)p.Key,m_Triggers.size());
                    return;
                }
                const bool changed=edge>0 ? m_RemoteInside.insert(p.Key).second : m_RemoteInside.erase(p.Key)!=0;
                if (!changed || m_LocalInside.count(p.Key)) return;
                trigger=it->second;
            }
            t_ApplyingPin=true; GhostSetApplying(true);
            const int ok=ApplyPinSeh(&trigger,p.Pin,0,p.DataKind,p.Data);
            t_ApplyingPin=false; GhostSetApplying(false);
            if (ok) ++m_PinApplied; else ++m_Faults;
            FileLog("[GL-SCENE] peer key=%016llx pin=%08x edge=%d dispatched=%d",(unsigned long long)p.Key,p.Pin,edge,ok);
            return;
        }
        if (!IsMissionPin(p.Pin)) { ++m_PinUnresolved; return; }
        { static uint64_t s_WinUs = 0; static uint32_t s_WinN = 0, s_Drop = 0; const uint64_t t = NowUs();
          if (t - s_WinUs > 1000000) { if (s_Drop) FileLog("[GR-6] pin rx budget: %u pins dropped in last second", s_Drop); s_WinUs = t; s_WinN = 0; s_Drop = 0; }
          if (++s_WinN > 200) { ++s_Drop; return; } }
        ZEntityRef e;
        { std::lock_guard l(m_Mx);
          const uint64_t now = NowUs();
          if (IsObjectivePin(p.Pin)) {
              auto lo = m_LocalObjUntil.find((((uint64_t)p.Pin) << 32) ^ p.Key);
              if (lo != m_LocalObjUntil.end() && now < lo->second) {
                  ++m_PinEcho;
                  return;
              }
          }
          auto it = m_ByKey.find(p.Key);
          if (it == m_ByKey.end()) {
              ZEntityRef alt;
              if (Extras().ResolveEntity(p.Key, alt)) { e = alt; }
              else { ++m_PinUnresolved; return; }
          } else e = it->second;
          m_SuppressUntil[p.Key] = now + 750000;
        }
        if (!e) { ++m_PinUnresolved; return; }
        t_ApplyingPin = true; GhostSetApplying(true);
        const int ok = ApplyPinSeh(&e, p.Pin, p.Dir, p.DataKind, p.Data);
        t_ApplyingPin = false; GhostSetApplying(false);
        if (ok == 1) {
            ++m_PinApplied;
            if (m_PinApplied <= 40 || (m_PinApplied % 50) == 0)
                FileLog("[GL-MP] pin apply #%u %s dir=%u key=%016llx", m_PinApplied, PinLabel(p.Pin), p.Dir, (unsigned long long)p.Key);
        } else { ++m_Faults; FileLog("[GL-MP] pin apply SEH/fail pin=%08x", p.Pin); }
        return;
    }
}

void MissionParity::DrawUI() {
    if (!ImGui::CollapsingHeader("Mission parity (objectives / mission end)")) return;
    ImGui::TextDisabled("Pins tx %u rx %u applied %u unresolved %u echo %u clientObjBlocked %u | zones tx %u rx %u | faults %u",
                        m_PinTx, m_PinRx, m_PinApplied, m_PinUnresolved, m_PinEcho, m_PinBlockedClient, m_ZoneTx, m_ZoneRx, m_Faults);
}
void MissionParity::LogStats() {
    FileLog("[GL-MP] stats pins tx/rx/ok/unres/echo/blk=%u/%u/%u/%u/%u/%u, zone verdicts tx/rx=%u/%u, faults=%u",
            m_PinTx, m_PinRx, m_PinApplied, m_PinUnresolved, m_PinEcho, m_PinBlockedClient, m_ZoneTx, m_ZoneRx, m_Faults);
    SharedWorldLogStats();
}

}
