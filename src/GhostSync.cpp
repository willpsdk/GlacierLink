#include "GhostSync.h"
#include "ContractEvents.h"
#include "EventLogic.h"
#include "ExitLogic.h"
#include "GameAddress.h"
#include "HeroGate.h"
#include <algorithm>
#include <cmath>
#include <string>
#include <cstring>
#include <unordered_set>
#include "Globals.h"
#include "Functions.h"
#include "FileLog.h"
#include "Link.h"
#include "EntityKey.h"
#include "NpcSync.h"
#include "Perf.h"
#include "ItemSync.h"
#include "WeaponReplay.h"
#include "BurstLogic.h"
#include "ReviveAction.h"
#include "SceneShare.h"
#include "SetPieces.h"
#include "imgui.h"
#include <IModSDK.h>
#include <Glacier/ZScene.h>
#include <Glacier/ZEntity.h>
#include <Glacier/EntityFactory.h>
#include <Glacier/ZSpatialEntity.h>
#include <Glacier/ZModule.h>
#include <Glacier/Reflection.h>
#include <Glacier/ZHitman5.h>
#include <Glacier/ZAction.h>

namespace GL {
static GhostSync g_Ghost;
GhostSync& Ghost() { return g_Ghost; }
static thread_local bool t_Applying = false;
bool GhostApplying() { return t_Applying; }
void GhostSetApplying(bool on) { t_Applying = on; }
constexpr uint32_t kShotOnHit = Event::kHit, kShotPin28 = Event::kHitAfter, kBlown = Event::kBlown;
const uint32_t kCounterVt = 0x1de4400_rva, kContactVt = 0x1f472f0_rva, kRing = 0x4f0d0_rva;
struct PendShot { uint64_t key, rxUs, dueUs; uint32_t pin; };
static std::unordered_map<uint64_t, ZEntityRef> s_ShotByKey;
static std::unordered_map<uint64_t, uint64_t> s_ShotLocalUs, s_ShotApplyUs;
static std::vector<PendShot> s_ShotPend;
static std::vector<PinEventPayload> s_OutShot;
static std::unordered_map<uint64_t, Event::Twin> s_Twins;
static std::unordered_set<const void*> s_Roots; static uint64_t s_RootsUs = 0;
static uint32_t s_ResultTx = 0, s_ResultRx = 0, s_ResultApplied = 0, s_ResultSame = 0, s_ResultOff = 0, s_ResultHeld = 0;
static uint32_t s_ShotTx = 0, s_ShotRx = 0, s_ShotApplied = 0, s_ShotDeduped = 0, s_ShotUnres = 0;
static const struct { uint32_t id; const char* name; } kUsePins[] = { { 0x7b2baf46u, "Started" }, { 0x003fb459u, "Executed" }, { 0xd3852fa2u, "pin d3852fa2" }, { 0x5a55c687u, "Interrupted" },
    { 0x1626753cu, "Executed (1)" }, { 0xc2674ae3u, "Executed (2)" }, { 0x65b54393u, "SwipeActivated" } };
static const char* UsePin(uint32_t id) { for (const auto& p : kUsePins) if (p.id == id) return p.name; return nullptr; }
static std::unordered_map<uint64_t, ZEntityRef> s_UseByKey;
static std::vector<PinEventPayload> s_OutUse;
static uint32_t s_UseTx = 0, s_UseRx = 0, s_UseApplied = 0, s_UseUnres = 0;
static uint64_t s_ExitTakenUs = 0;
const uint32_t kUseDone = 0x1c7250_rva, kUseSlot = 0x1d77220_rva, kUseEntry = 0x1c6d50_rva, kUseStart = 0x1c5bc0_rva, kIface = 0xf19a30_rva, kSubId = 0x4636830_rva, kHeroId = 0x4635298_rva, kActionVt = 0x1d78e98_rva;
constexpr uint8_t kUseDoneSig[] = { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83, 0xec, 0x50, 0x8b, 0x81, 0x84, 0x01, 0x00, 0x00 };
static uint8_t* ExeAt(uint32_t rva) { return (uint8_t*)GetModuleHandleA(nullptr) + rva; }
using IfaceFn = void*(*)(void*, const void*); using UseDoneFn = void(*)(void*, void**, int); using UseEntryFn = void(*)(void*, void*, uint32_t); using UseStartFn = void(*)(void*);
static bool UseNativeOk() { static const int ok = [] { const bool m = !std::memcmp(ExeAt(kUseDone), kUseDoneSig, sizeof kUseDoneSig); FileLog("[GL-USE] the game's own 'use finished' routine: %s", m ? "found" : "NOT where expected, only the pins are sent"); return (int)m; }(); return ok != 0; }
static int UseDoneHere(const ZEntityRef* e) {
    __try {
        const auto h = SDK()->GetLocalPlayer(); if (!h || !h.m_entityRef) return 0;
        void* he = *(void**)&h.m_entityRef; void* se = *(void**)e;
        void* sub = ((IfaceFn)ExeAt(kIface))(se, ExeAt(kSubId)); if (!sub) return 0;
        void* who[2] = { he, ((IfaceFn)ExeAt(kIface))(he, ExeAt(kHeroId)) }; if (!who[1]) return 0;
        ((UseDoneFn)ExeAt(kUseDone))(sub, who, 0); return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
struct UseLock { ZEntityRef action; uint64_t untilUs; };
static std::unordered_map<uint64_t, UseLock> s_UseLocks;
constexpr uint64_t kUseLockUs = 8000000;
static int PromptShow(const ZEntityRef* sub, ZEntityRef* action, bool on) {
    __try {
        if (!on) {
            uint8_t* s = (uint8_t*)((IfaceFn)ExeAt(kIface))(*(void**)sub, ExeAt(kSubId)); uint8_t* a = s ? *(uint8_t**)(s + 0x2e0) : nullptr;
            if (!a || *(void**)a != (void*)ExeAt(kActionVt) || !a[0x88]) return 0;
            EntityOf(a, *action);
        }
        if (!*action) return 0;
        return action->SetProperty<bool>(ZString("m_bVisible"), on) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
static void UnlockUse(uint64_t key, const char* why) {
    const auto i = s_UseLocks.find(key); if (i == s_UseLocks.end()) return;
    const int r = i->second.action ? PromptShow(nullptr, &i->second.action, true) : 0; s_UseLocks.erase(i);
    static int n = 0; if (n++ < 60) FileLog("[GL-USE] prompt of %016llx back on (%s): %d", (unsigned long long)key, why, r);
}
static Exit::Together s_Exit;
static struct { void* self = nullptr; void* who[2] = {}; uint32_t how = 0; float at[3] = {}; ZEntityRef area; } s_ExitUse;
static bool s_UseGateOn = false; static UseEntryFn o_UseEntry = nullptr; static UseStartFn o_UseStart = nullptr;
static int UseStartSeh(void* self) { __try { o_UseStart(self); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static int UseEntrySeh(void* self, void* who, uint32_t how) { __try { o_UseEntry(self, who, how); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static void WhoSeh(const void* who) { __try { std::memcpy(s_ExitUse.who, who, sizeof s_ExitUse.who); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
static bool UseRefSeh(void* self, ZEntityRef* out) { __try { return EntityOf((uint8_t*)self - 0x20, *out); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static bool HeroAt(float p[3]) {
    __try { const auto h = SDK()->GetLocalPlayer(); auto* sp = h && h.m_entityRef ? h.m_entityRef.QueryInterface<ZSpatialEntity>() : nullptr; if (!sp) return false; const SMatrix m = sp->GetObjectToWorldMatrix(); p[0] = m.Trans.x; p[1] = m.Trans.y; p[2] = m.Trans.z; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static void H_UseEntry(void* self, void* who, uint32_t how) { if (!Ghost().OnLocalUse(self, who, how)) return; if (!t_Applying) ContractEvents::Hand(); o_UseEntry(self, who, how); }
static void H_UseStart(void* self) { if (Ghost().OnLocalStart(self)) o_UseStart(self); }
static bool ExitDonePin(uint32_t pin) { return pin == 0x003fb459u || pin == 0x1626753cu || pin == 0xc2674ae3u; }

static uint32_t Crc32(const char* s) {
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; ++s) { c ^= (uint8_t)*s; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); }
    return ~c;
}
static const char* kPinNames[] = { "Open", "Close", "Opened", "Closed", "OnOpen", "OnClose", "OnOpened", "OnClosed", "OpenDoor", "CloseDoor",
    "Toggle", "Lock", "Unlock", "Locked", "Unlocked", "OpenFront", "OpenBack", "OpenIn", "OpenOut", "Enable", "Disable", "Show", "Hide",
    "Activate", "Deactivate", "Start", "Stop", "SetOpen", "SetClosed", "OpenFromFront", "OpenFromBack", "CloseFromFront", "CloseFromBack",
    "Opening", "Closing", "OnOpening", "OnClosing", "Break", "Broken", "Destroy", "Destroyed", "Kick", "ForceOpen", "ForceClose", nullptr };
static const char* kDoorPinNames[] = { "DoorOpen", "DoorClose", "DoorOpenByAny", "DoorOpenByAnyIn", "DoorOpenByAnyOut", "DoorCloseByAny",
    "DoorCloseNoOperator", "DoorClosed", "DoorOpenByHitmanFirst", "DoorCloseByHitmanFirst", "DoorLocked", "DoorUnlocked", "DoorBroken", "OpenIn", "OpenOut", "NpcOpenIn", "NpcOpenOut", "NpcClose", "AutoClose", nullptr };
static const char* PinName(uint32_t id) {
    static std::unordered_map<uint32_t, const char*> m;
    if (m.empty()) { for (int i = 0; kPinNames[i]; ++i) m[Crc32(kPinNames[i])] = kPinNames[i]; for (int i = 0; kDoorPinNames[i]; ++i) m[Crc32(kDoorPinNames[i])] = kDoorPinNames[i]; }
    auto it = m.find(id); return it == m.end() ? "?" : it->second;
}
static uint32_t s_PinOpen, s_PinClose;

GhostSync::~GhostSync() {
    Hooks::SignalInputPin->RemoveDetoursWithContext(this);
    Hooks::SignalOutputPin->RemoveDetoursWithContext(this);
}
void GhostSync::Init() {
    s_PinOpen = Crc32("Open"); s_PinClose = Crc32("Close");
    Hooks::SignalInputPin->AddDetour(this, &GhostSync::OnInPin);
    Hooks::SignalOutputPin->AddDetour(this, &GhostSync::OnOutPin);
    FileLog("[GL-12B] GhostSync init: SignalInputPin + SignalOutputPin detours (door capture). crc(Open)=%08x crc(Close)=%08x", s_PinOpen, s_PinClose);
}

static bool HasName(const char* n, const char* sub) { return n && std::strstr(n, sub); }
int GhostSync::Classify(const ZEntityRef& e) {
    const auto* impl = e.GetEntity(); if (!impl) return 0;
    const ZEntityType* t = impl->GetType(); if (!t) return 0;
    auto it = m_TypeClass.find(t); if (it != m_TypeClass.end()) return it->second;
    int c = 0; const uint8_t* vt = *(const uint8_t* const*)impl;
    if (vt == ExeAt(kCounterVt)) c = Event::kCounter; else if (vt == ExeAt(kContactVt)) c = Event::kContact;
    else if (t->m_pInterfaceData) for (const SInterfaceData& d : *t->m_pInterfaceData) {
        if (!d.m_Type) continue; const IType* ti = d.m_Type->GetTypeInfo(); if (!ti || !ti->pszTypeName) continue;
        const char* n = ti->pszTypeName;
        if (HasName(n, "SingleDoor") || HasName(n, "DoubleDoor") || !std::strcmp(n, "ZHM5Door") || HasName(n, "ZDoorEntity")) { c = 1; break; }
        if (!std::strcmp(n, "ZSubaction")) { c = 4; break; }
        if (HasName(n, "ImpulseListener")) { c = 5; break; }
        if (HasName(n, "ShotListener")) c = 3;
        else if (c == 0 && (HasName(n, "SplashDamage") || HasName(n, "DamageCounter") || HasName(n, "DamageAccumulator") || HasName(n, "ZExplosion") || HasName(n, "ExplodingProp"))) c = 2;
    }
    { static int s_Logged = 0; bool interesting = false; std::string all;
      if (s_Logged < 60 && t->m_pInterfaceData) { for (const SInterfaceData& d : *t->m_pInterfaceData) { if (!d.m_Type) continue; const IType* ti = d.m_Type->GetTypeInfo(); if (!ti || !ti->pszTypeName) continue;
            all += ti->pszTypeName; all += ' '; if (HasName(ti->pszTypeName, "Closet") || HasName(ti->pszTypeName, "HM5Action") || HasName(ti->pszTypeName, "Subaction") || HasName(ti->pszTypeName, "BodyContainer") || HasName(ti->pszTypeName, "HideIn")) interesting = true; }
        if (interesting) { ++s_Logged; uint64_t key = 0; __try { key = EntityKey(e); } __except (EXCEPTION_EXECUTE_HANDLER) {} FileLog("[GL-DISC] type %p key=%016llx interfaces: %s", (const void*)t, (unsigned long long)key, all.c_str()); } } }
    if (m_TypeClass.size() > 100000) m_TypeClass.clear();
    m_TypeClass[t] = c; return c;
}
static bool DoorPlaceSeh(const ZEntityRef& e, float at[3]) {
    __try { auto* sp = e ? e.QueryInterface<ZSpatialEntity>() : nullptr; if (!sp) return false; const SMatrix m = sp->GetObjectToWorldMatrix(); at[0] = m.Trans.x; at[1] = m.Trans.y; at[2] = m.Trans.z; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool SehTyped(ZEntityType** e) { __try { const uintptr_t t = (uintptr_t)*e; return t > 0xffff && t < 0x7fffffffffffull && !(t & 7); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static int SehClassify(GhostSync* g, const ZEntityRef* e) { __try { return g->Classify(*e); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
static bool SehKey(const ZEntityRef* e, uint64_t* out) { __try { *out = EntityKey(*e); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static int SehData(const ZObjectRef* d, uint8_t* kind, uint32_t* val) {
    __try {
        *kind = 0; *val = 0;
        if (const STypeID* tid = d->GetTypeID()) { const IType* ti = tid->GetTypeInfo(); const char* n = ti ? ti->pszTypeName : nullptr; void* p = d->GetData();
            if (n && p) { if (!std::strcmp(n, "bool")) { *kind = 1; *val = *(bool*)p ? 1 : 0; } else if (!std::strcmp(n, "int32")) { *kind = 2; std::memcpy(val, p, 4); }
                          else if (!std::strcmp(n, "float32")) { *kind = 3; std::memcpy(val, p, 4); } } }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

static bool SehTypeNames(const ZEntityRef* e, char* out, size_t cap, uint64_t* key) {
    __try {
        out[0] = 0; *key = EntityKey(*e); const auto* impl = e->GetEntity(); if (!impl) return false; const ZEntityType* t = impl->GetType(); if (!t || !t->m_pInterfaceData) return false;
        int n = 0; for (const SInterfaceData& d : *t->m_pInterfaceData) { if (!d.m_Type) continue; const IType* ti = d.m_Type->GetTypeInfo(); if (!ti || !ti->pszTypeName) continue; if (n++ >= 6) break; strncat_s(out, cap, ti->pszTypeName, _TRUNCATE); strncat_s(out, cap, " ", _TRUNCATE); }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool UseShared(const ZEntityRef* e, int32_t* type) {
    __try {
        const uint8_t* o = (const uint8_t*)e->QueryInterface<ZSubaction>(); if (!o) return false; *type = *(const int32_t*)(o + 0x184);
        constexpr uint32_t own = 1u | 2u | 4u | 32u | 64u | 128u | 256u | 1024u | 2048u | 4096u | 8192u | 65536u | 131072u | 262144u | 524288u | 1048576u | 2097152u | 4194304u | 16777216u | 536870912u;
        return ((uint32_t)*type & own) == 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool IsExit(const ZEntityRef* e) {
    __try {
        ZEntityRef up = *e;
        for (int level = 0; level < Exit::kLevels; ++level) {
            up = up.GetLogicalParent(); if (!up) return false; const auto* ut = up->GetType(); if (ut && ut->m_nEntityID == Exit::kSceneRoot) return false;
            auto* f = up.GetBlueprintFactory(); if (!f) continue; const int64_t n = f->GetSubEntitiesCount(); if (n <= 0) continue; if (n > Exit::kMostParts) return false;
            for (int i = 0; i < n; ++i) {
                ZEntityRef s(f->GetSubEntity(up.m_pObj, i)); const auto* impl = s ? s.GetEntity() : nullptr; const ZEntityType* t = impl ? impl->GetType() : nullptr; if (!t || !t->m_pInterfaceData) continue;
                for (const SInterfaceData& d : *t->m_pInterfaceData) { const IType* ti = d.m_Type ? d.m_Type->GetTypeInfo() : nullptr; if (ti && ti->pszTypeName && HasName(ti->pszTypeName, "ContractsExitEntity")) return true; }
            }
        }
        return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static bool IsAreaExit(const ZEntityRef* e, uint32_t pin) {
    __try { const auto* t = (*e)->GetType(); const ZEntityRef up = e->GetLogicalParent(); const auto* ut = up ? up->GetType() : nullptr; return t && ut && Exit::AreaPin(pin, t->m_nEntityID, ut->m_nEntityID); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static int SehUse(const ZEntityRef* e, uint32_t pin) { __try { ZObjectRef none; e->SignalOutputPin(pin, none); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static void WatchPin(const char* dir, const ZEntityRef& entity, uint32_t pinId, bool applying) {
    static const uint32_t kWatch[] = { Crc32("Explode"), Crc32("Explosion"), Crc32("ExplosionAtPos"), Crc32("OnExplosion"), Crc32("ExplosionKill"), Crc32("ItemShot"), Crc32("OnDestroyed"), Crc32("OnActorHit"), Crc32("OnHearExplosion") };
    bool hit = false; for (uint32_t w : kWatch) if (w == pinId) hit = true; if (!hit) return;
    static int s_N = 0; if (s_N >= 300) return; ++s_N;
    char names[400]; uint64_t key = 0; if (!SehTypeNames(&entity, names, sizeof names, &key)) { names[0] = '?'; names[1] = 0; }
    FileLog("[GL-EXPL] %s pin %08x%s key=%016llx types: %s", dir, pinId, applying ? " (our replay)" : "", (unsigned long long)key, names);
}
static void ShotSignal(const ZEntityRef* e) {
    uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr);
    uint8_t* ent = (uint8_t*)e->GetEntity();
    if (ent && base[0xf41080_rva] == 0x48 && base[0xf41080_rva + 1] == 0x83 && base[0xf41080_rva + 2] == 0xEC) {
        auto fire = (void(*)(void*, uint32_t))(base + 0xf41080_rva);
        fire(ent, kShotOnHit);
        fire(ent, kShotPin28);
        if (ent[0x32]) ent[0x38] = 1;
        return;
    }
    ZObjectRef none; e->SignalOutputPin(kShotOnHit, none); e->SignalOutputPin(kShotPin28, none);
}
static int SehBlown(const ZEntityRef* e) {
    __try {
        uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr); uint8_t* ent = (uint8_t*)e->GetEntity();
        if (!ent || *(uint8_t**)ent != base + 0x1edf7b0_rva || !ent[0x20] || !ent[0x21]) return 2;
        ((void(*)(void*, uint32_t))(base + 0xf41080_rva))(ent, kBlown); return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int SehResult(const ZEntityRef* e, uint32_t pin) {
    __try {
        uint8_t* ent = (uint8_t*)e->GetEntity(); if (!ent) return 2;
        const bool contact = pin == Event::kTouched;
        if (*(uint8_t**)ent != ExeAt(contact ? kContactVt : kCounterVt) || (contact && !ent[0x30])) return 2;
        ((void(*)(void*, uint32_t))ExeAt(0xf41080_rva))(ent, pin);
        if (pin == Event::kReached) ((void(*)(void*))ExeAt(kRing))(ent + 0x20);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int SehShotSignal(const ZEntityRef* e) { __try { ShotSignal(e); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
DEFINE_DETOUR_WITH_CONTEXT(GhostSync, bool, OnInPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data) {
    GL::Perf::Scope perf_(GL::Perf::InPin);
    if (m_Active && entity) WatchPin("in", entity, pinId, t_Applying);
    if (t_Applying || !m_Active || !entity) return HookResult<bool>(HookAction::Continue());
    const int c = SehClassify(this, &entity);
    if (c != 1) return HookResult<bool>(HookAction::Continue());
    uint64_t key = 0; if (!SehKey(&entity, &key)) return HookResult<bool>(HookAction::Continue());
    std::lock_guard l(m_Mx);
    m_DoorsByKey[key] = entity; m_DoorKeyByEnt[entity.GetEntity()] = key;
    const uint64_t now = GetTickCount64() * 1000ull;
    auto sup = m_DoorSuppress.find(key);
    if (sup != m_DoorSuppress.end() && now < sup->second) {
        ++m_DoorEchoBlocked; if (m_DoorEchoBlocked < 200) FileLog("[GL-12B] door IN pin %08x(%s) key=%016llx NOT sent: echo guard (remote apply %llu ms ago)", pinId, PinName(pinId), (unsigned long long)key, (unsigned long long)((sup->second - now) / 1000));
        return HookResult<bool>(HookAction::Continue());
    }
    PinEventPayload p{ 1, 0, key, pinId, 0 }; SehData(&data, &p.DataKind, &p.Data);
    if (m_OutDoor.size() < 512) m_OutDoor.push_back(p);
    FileLog("[GL-12B] door IN pin captured key=%016llx pin=%08x(%s) data kind=%u val=%08x ent=%p -> queued", (unsigned long long)key, pinId, PinName(pinId), p.DataKind, p.Data, (void*)entity.GetEntity());
    return HookResult<bool>(HookAction::Continue());
}
DEFINE_DETOUR_WITH_CONTEXT(GhostSync, bool, OnOutPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data) {
    GL::Perf::Scope perf_(GL::Perf::OutPin);
    if (m_Active && entity) WatchPin("out", entity, pinId, t_Applying);
    if (pinId == kEndFire && m_Active && entity) WeaponReplayOnEndFire(entity);
    if (m_Active && entity && SetPieceOut(entity, pinId, data, t_Applying)) return HookResult<bool>(HookAction::Return(), false);
    if (const Event::Kind kind = Event::Of(pinId); m_Active && entity && Event::Direct(kind) && SehClassify(this, &entity) == kind) {
        uint64_t key = 0; if (!SehKey(&entity, &key) || !key) return HookResult<bool>(HookAction::Continue());
        std::lock_guard l(m_Mx); s_ShotByKey[key] = entity;
        if (t_Applying) return HookResult<bool>(HookAction::Continue());
        const auto act = s_Twins[Event::Slot(key, pinId)].Own(GetTickCount64(), kind == Event::kContact ? Event::kContactGapMs : Event::kCounterGapMs);
        if (act == Event::Twin::Send && s_OutShot.size() < 256) { s_OutShot.push_back(PinEventPayload{ 2, 0, key, pinId, 0 }); ++s_ResultTx; }
        if (act == Event::Twin::Swallow) ++s_ResultHeld;
        static int s_L = 0; if (act != Event::Twin::Keep && s_L++ < 200) FileLog("[GL-EXPL] here: %016llx %s -> %s", (unsigned long long)key, kind == Event::kContact ? "was touched" : "took enough damage", act == Event::Twin::Send ? "sent" : "already done for the other player's hit");
        return act == Event::Twin::Swallow ? HookResult<bool>(HookAction::Return(), false) : HookResult<bool>(HookAction::Continue());
    }
    if (m_Active && entity && ((pinId == kShotOnHit && SehClassify(this, &entity) == 3) || (pinId == kBlown && SehClassify(this, &entity) == 5))) {
        uint64_t skey = 0;
        if (SehKey(&entity, &skey) && skey) {
            std::lock_guard l(m_Mx);
            const uint64_t now = GetTickCount64() * 1000ull;
            s_ShotByKey[skey] = entity;
            if (!t_Applying) {
                s_ShotLocalUs[skey] = now;
                auto ap = s_ShotApplyUs.find(skey);
                const bool echo = ap != s_ShotApplyUs.end() && now - ap->second < 1500000;
                if (!echo && s_OutShot.size() < 256) s_OutShot.push_back(PinEventPayload{ 2, 0, skey, pinId, 0 });
                static int s_L = 0; if (s_L++ < 40) FileLog("[GL-EXPL] local shot listener OnHit key=%016llx%s", (unsigned long long)skey, echo ? " (echo of a remote apply, not sent)" : " -> queued");
            }
        }
        return HookResult<bool>(HookAction::Continue());
    }
    if (t_Applying || !m_Active || !entity) return HookResult<bool>(HookAction::Continue());
    if (pinId == Exit::kOnCurrent && m_ExitBoth && m_SharedExit && IsAreaExit(&entity, pinId)) {
        std::lock_guard l(m_Mx);
        if (s_Exit.Use(true)) { s_ExitUse.area = entity; FileLog("[GL-EXIT] this player walked into the exit (%d of 2)", s_Exit.Theirs() ? 2 : 1); return HookResult<bool>(HookAction::Return(), false); }
    }
    if (const char* use = UsePin(pinId); use && SehClassify(this, &entity) == 4) {
        uint64_t ukey = 0; int32_t type = 0;
        if (SehKey(&entity, &ukey) && ukey && !ReviveActionOwns(entity)) {
            const bool shared = UseShared(&entity, &type), exit = shared && IsExit(&entity);
            if ((type & 4) && (pinId == 0x7b2baf46u || pinId == 0x5a55c687u)) GL::ItemSyncQueueLocalPickup(entity, pinId == 0x7b2baf46u);
            std::lock_guard l(m_Mx); s_UseByKey[ukey] = entity;
            if ((type & 0x40000) && pinId == 0x003fb459u) GL::NpcSyncLeavingCloset();
            const bool native = SetPieceNative(entity); bool send = shared && !exit && native; const char* exitWhy = "";
            if (exit && s_Exit.Leaving()) exitWhy = ": both players are leaving";
            else
            if (exit) {
                const uint64_t nowUs = GetTickCount64() * 1000ull;
                if (!m_SharedExit) exitWhy = ": an exit, not sent (coop_shared_exit=0)";
                else if (!ExitDonePin(pinId)) exitWhy = ": an exit, only its completion is sent";
                else if (s_ExitTakenUs && nowUs - s_ExitTakenUs > 1000000) exitWhy = ": an exit, but this game already took one";
                else { if (!s_ExitTakenUs) s_ExitTakenUs = nowUs; send = native; exitWhy = ": an exit -> sent, the other player leaves too"; }
            }
            if (send && !exit) SetPieceUse(entity, pinId);
            if (native) HeroGateUsed(entity, false);
            static int s_U = 0; if (native && s_U++ < 300) FileLog("[GL-USE] this player: %s on %016llx (action type 0x%X)%s", use, (unsigned long long)ukey, (unsigned)type, exit ? exitWhy : shared ? " -> sent" : ": has its own sync");
            if (exit && s_ExitTakenUs) SceneLeaving(); else if (send) SceneLocalUse(GetTickCount64());
            if (send && s_OutUse.size() < 64) s_OutUse.push_back(PinEventPayload{ 3, 0, ukey, pinId, 0 });
        }
        return HookResult<bool>(HookAction::Continue());
    }
    if (SehClassify(this, &entity) != 1) return HookResult<bool>(HookAction::Continue());
    static const uint32_t kOpen = Crc32("DoorOpen"), kClose = Crc32("DoorClose"), kIn = Crc32("DoorOpenByAnyIn"), kOut = Crc32("DoorOpenByAnyOut"),
        kAnyOpen = Crc32("DoorOpenByAny"), kAnyClose = Crc32("DoorCloseByAny"), kClosed = Crc32("DoorClosed");
    uint64_t key = 0; SehKey(&entity, &key);
    static uint32_t s_N = 0; if (s_N++ < 3000)
        FileLog("[GL-13A] door OUT pin key=%016llx pin=%08x(%s) ent=%p", (unsigned long long)key, pinId, PinName(pinId), (void*)entity.GetEntity());
    if (!key) return HookResult<bool>(HookAction::Continue());
    std::lock_guard l(m_Mx);
    m_DoorsByKey[key] = entity; m_DoorKeyByEnt[entity.GetEntity()] = key;
    if (pinId == kAnyOpen) m_DoorLocalState[key] = 1; else if (pinId == kAnyClose || pinId == kClosed) m_DoorLocalState[key] = 0;
    if (pinId == kOpen || pinId == kClose) m_HeroDoorUs[key] = GetTickCount64() * 1000ull;
    if (pinId == kIn || pinId == kOut) m_DoorLastDir[key] = pinId == kIn ? 0 : 1;
    if (pinId == kOpen) { m_DoorPendingOpen[key] = 1; FileLog("[GL-13A] door key=%016llx: local HITMAN open -> waiting for direction pin", (unsigned long long)key); }
    else if ((pinId == kIn || pinId == kOut) && !m_DoorPendingOpen.count(key)) {
        float at[3]; const bool mine = m_IsHost || (DoorPlaceSeh(entity, at) && NpcSyncRunsNearby(at, 3.f));
        if (mine) { PinEventPayload p{ 1, 0, key, Crc32(pinId == kIn ? "NpcOpenIn" : "NpcOpenOut"), 0 };
            if (m_OutDoor.size() < 512) m_OutDoor.push_back(p); ++m_NpcDoorTx;
            FileLog("[GL-13B] door key=%016llx: NPC open %s, it lives in this game -> queued", (unsigned long long)key, pinId == kIn ? "IN" : "OUT"); }
        else FileLog("[GL-13B] door key=%016llx: NPC open %s by one that lives in the other game -> local only", (unsigned long long)key, pinId == kIn ? "IN" : "OUT");
    }
    else if (pinId == kAnyClose) { m_DoorPendNpcClose[key] = 1; }
    else if ((pinId == kIn || pinId == kOut) && m_DoorPendingOpen.erase(key)) {
        PinEventPayload p{ 1, 0, key, Crc32(pinId == kIn ? "OpenIn" : "OpenOut"), 0 };
        if (m_OutDoor.size() < 512) m_OutDoor.push_back(p);
        FileLog("[GL-13A] door key=%016llx: local HITMAN open %s -> queued", (unsigned long long)key, pinId == kIn ? "IN" : "OUT");
    } else if (pinId == kClose) {
        m_DoorPendingOpen.erase(key); m_DoorPendNpcClose.erase(key);
        PinEventPayload p{ 1, 0, key, Crc32("Close"), 0 };
        if (m_OutDoor.size() < 512) m_OutDoor.push_back(p);
        FileLog("[GL-13A] door key=%016llx: local HITMAN close -> queued", (unsigned long long)key);
    }
    return HookResult<bool>(HookAction::Continue());
}

void GhostSync::OnClearScene() {
    std::lock_guard l(m_Mx);
    FileLog("[GL-12B] clear scene: index reset (doors=%u) stats door tx/rx/applied/unres/echo=%u/%u/%u/%u/%u",
            m_Doors, m_DoorTx, m_DoorRx, m_DoorApplied, m_DoorUnresolved, m_DoorEchoBlocked);
    m_DoorsByKey.clear(); m_DoorKeyByEnt.clear(); m_DoorSuppress.clear(); m_DoorPendingOpen.clear(); m_DoorLocalState.clear(); m_DoorPendNpcClose.clear(); m_DoorLastDir.clear(); m_DoorReopenTxUs.clear(); m_OutDoor.clear(); m_TypeClass.clear();
    FileLog("[GL-EXPL] clear scene: shot listeners %zu, tx/rx/applied/deduped/unresolved = %u/%u/%u/%u/%u", s_ShotByKey.size(), s_ShotTx, s_ShotRx, s_ShotApplied, s_ShotDeduped, s_ShotUnres);
    FileLog("[GL-EXPL] clear scene: results (enough damage, touched) sent %u, received %u, done here %u, happened here too %u, held back here %u, switched off here %u", s_ResultTx, s_ResultRx, s_ResultApplied, s_ResultSame, s_ResultHeld, s_ResultOff);
    s_Twins.clear(); s_Roots.clear(); s_RootsUs = 0; s_ShotByKey.clear(); s_ShotLocalUs.clear(); s_ShotApplyUs.clear(); s_ShotPend.clear(); s_OutShot.clear();
    FileLog("[GL-USE] clear scene: %zu usable objects, pins tx/rx/applied/unknown here = %u/%u/%u/%u", s_UseByKey.size(), s_UseTx, s_UseRx, s_UseApplied, s_UseUnres); s_UseByKey.clear(); s_ExitTakenUs = 0; s_OutUse.clear(); s_UseLocks.clear(); s_Exit = {}; s_ExitUse = {}; SceneShareClear(); SetPieceClear(); HeroGateClear();
    FileLog("[GL-WORLD] clear scene: door checks same %u, different %u, corrected here %u, left alone (player near / used it) %u, moving %u, not here %u",
            m_CmpSame, m_CmpDiff, m_CmpFixed, m_CmpHeld, m_CmpMoving, m_CmpMissing);
    m_DoorCmp.clear(); m_HeroDoorUs.clear(); m_StatesTxUs = 0; m_CmpSame = m_CmpDiff = m_CmpFixed = m_CmpMoving = m_CmpMissing = m_CmpHeld = 0;
    m_Queue.clear(); m_QueueHead = 0; m_IndexDone = false; m_IndexStartUs = 0; m_Doors = 0; m_Visited = 0; m_Active = false;
}

static int SehFactory(const ZEntityRef* e, ZEntityBlueprintFactoryBase** out) { __try { *out = e->GetBlueprintFactory(); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static int SehCount(ZEntityBlueprintFactoryBase* f, int64_t* n) { __try { *n = f->GetSubEntitiesCount(); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static int SehSub(ZEntityBlueprintFactoryBase* f, ZEntityType** root, int i, ZEntityType*** out, ZEntityBlueprintFactoryBase** outF) {
    __try { *out = f->GetSubEntity(root, i); *outF = f->GetSubEntityBlueprint(i); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static void SehListExplosive(const ZEntityRef* e) {
    static int s_N = 0; if (s_N >= 250) return;
    __try {
        char names[400]; uint64_t key = 0; if (!SehTypeNames(e, names, sizeof names, &key)) return;
        ++s_N; float p[3] = { 0, 0, 0 }; bool hasPos = false;
        if (auto* sp = e->QueryInterface<ZSpatialEntity>()) { const SMatrix m = sp->GetObjectToWorldMatrix(); p[0] = m.Trans.x; p[1] = m.Trans.y; p[2] = m.Trans.z; hasPos = true; }
        const uint8_t* o = (const uint8_t*)e->GetEntity(); unsigned f[4] = { 0, 0, 0, 0 };
        if (std::strstr(names, "ShotListener")) for (int i = 0; i < 4; ++i) f[i] = o[0x30 + i];
        FileLog("[GL-EXPL] scene entity key=%016llx obj=%p at (%.2f,%.2f,%.2f)%s flags30..33=%u,%u,%u,%u types: %s", (unsigned long long)key, (const void*)o, p[0], p[1], p[2], hasPos ? "" : " (no spatial)", f[0], f[1], f[2], f[3], names);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}
void GhostSync::IndexStep(uint64_t now) {
    auto* ctx = Globals::Hitman5Module ? Globals::Hitman5Module->m_pEntitySceneContext : nullptr;
    if (!ctx || !ctx->m_pScene) return;
    if (ctx->GetLoadingStage() != ESceneLoadingStage::eLoading_ScenePlaying) return;
    static std::unordered_set<const void*> s_Seen;
    if (!m_IndexStartUs) {
        m_IndexStartUs = now; m_Queue.clear(); m_QueueHead = 0; s_Seen.clear();
        for (const auto& b : ctx->m_aLoadedBricks) { if (!b.m_EntityRef || !s_Roots.insert(b.m_EntityRef.m_pObj).second) continue; ZEntityBlueprintFactoryBase* f = nullptr;
            if (SehFactory(&b.m_EntityRef, &f) && f) m_Queue.emplace_back((void*)f, b.m_EntityRef); }
        FileLog("[GL-12B] index: start, %zu brick roots", m_Queue.size());
    }
    int budget = 6000;
    while (m_QueueHead < m_Queue.size() && budget > 0) {
        auto [fv, root] = m_Queue[m_QueueHead++]; auto* f = (ZEntityBlueprintFactoryBase*)fv;
        int64_t n = 0; if (!SehCount(f, &n) || n <= 0 || n > 200000) { if (n > 200000 || n < 0) ++m_IndexFaults; continue; }
        for (int i = 0; i < n; ++i, --budget) {
            ZEntityType** sub = nullptr; ZEntityBlueprintFactoryBase* sf = nullptr;
            if (!SehSub(f, root.m_pObj, i, &sub, &sf)) { ++m_IndexFaults; continue; }
            ZEntityRef e(sub); if (!sub || !e.GetEntity()) continue;
            if (!s_Seen.insert(e.GetEntity()).second) { if (sf) { int64_t sn = 0; if (SehCount(sf, &sn) && sn > 0 && m_Queue.size() < 3000000) m_Queue.emplace_back((void*)sf, e); } continue; }
            if (!SehTyped(sub)) { if (sf && m_Queue.size() < 3000000) { int64_t sn = 0; if (SehCount(sf, &sn) && sn > 0) m_Queue.emplace_back((void*)sf, e); } continue; }
            ++m_Visited; GL::NpcSyncOnEntity((void*)&e); GL::SetPieceIndex(e);
            const int c = SehClassify(this, &e);
            if (c < 0) ++m_IndexFaults;
            else if (c == 1) {
                uint64_t key = 0;
                if (SehKey(&e, &key)) { m_DoorsByKey[key] = e; m_DoorKeyByEnt[e.GetEntity()] = key; ++m_Doors; }
            }
            else if (c == 4) { uint64_t uk = 0; if (SehKey(&e, &uk) && uk) s_UseByKey.emplace(uk, e); }
            else if (c == 5 || Event::Direct((Event::Kind)c)) { uint64_t sk = 0; if (SehKey(&e, &sk) && sk) s_ShotByKey[sk] = e; }
            else if (c == 2 || c == 3) {
                SehListExplosive(&e);
                if (c == 3) { uint64_t sk = 0; if (SehKey(&e, &sk) && sk) s_ShotByKey[sk] = e; }
            }
            if (sf && m_Queue.size() < 3000000) { int64_t sn = 0; if (SehCount(sf, &sn) && sn > 0) m_Queue.emplace_back((void*)sf, e); }
        }
    }
    if (m_QueueHead >= m_Queue.size()) {
        m_IndexDone = true; m_Queue.clear(); m_Queue.shrink_to_fit(); m_QueueHead = 0; s_Seen.clear();
        FileLog("[GL-12B] index: DONE in %llu ms, visited %llu entities, doors=%u faults=%u", (unsigned long long)((now - m_IndexStartUs) / 1000), (unsigned long long)m_Visited, m_Doors, m_IndexFaults);
    }
}

static bool NewBricks() {
    auto* ctx = Globals::Hitman5Module ? Globals::Hitman5Module->m_pEntitySceneContext : nullptr;
    if (!ctx || !ctx->m_pScene || ctx->GetLoadingStage() != ESceneLoadingStage::eLoading_ScenePlaying) return false;
    for (const auto& b : ctx->m_aLoadedBricks) if (b.m_EntityRef && !s_Roots.count(b.m_EntityRef.m_pObj)) return true;
    return false;
}
void GhostSync::InstallUseGate() {
    void** slot = (void**)ExeAt(kUseSlot); DWORD old;
    if (*slot != (void*)ExeAt(kUseEntry) || !VirtualProtect(slot, 8, PAGE_READWRITE, &old)) { FileLog("[GL-USE] use gate: slot moved, not installed"); return; }
    o_UseEntry = (UseEntryFn)*slot; InterlockedExchangePointer(slot, (void*)&H_UseEntry); VirtualProtect(slot, 8, old, &old); s_UseGateOn = true;
    void** start = slot - 2;
    if (*start == (void*)ExeAt(kUseStart) && VirtualProtect(start, 8, PAGE_READWRITE, &old)) { o_UseStart = (UseStartFn)*start; InterlockedExchangePointer(start, (void*)&H_UseStart); VirtualProtect(start, 8, old, &old); }
    else { m_ExitBoth = false; FileLog("[GL-USE] use gate: the start of an action is not where expected, exits do not wait for both players"); }
    FileLog("[GL-USE] use gate installed (exits need both players: %d, whole use on both sides: %d)", (int)m_ExitBoth, (int)m_FullUse);
}
bool GhostSync::OnLocalStart(void* self) {
    if (!m_Active || t_Applying || !m_ExitBoth || !m_SharedExit) return true;
    ZEntityRef e; if (!UseRefSeh(self, &e) || !IsExit(&e)) return true;
    std::lock_guard l(m_Mx); return s_Exit.Leaving();
}
bool GhostSync::OnLocalUse(void* self, void* who, uint32_t how) {
    if (!m_Active || t_Applying) return true;
    ZEntityRef e; if (!UseRefSeh(self, &e)) return true;
    uint64_t key = 0; if (!SehKey(&e, &key) || !key) return true;
    const bool exit = m_ExitBoth && m_SharedExit && IsExit(&e);
    std::lock_guard l(m_Mx);
    if (s_UseLocks.count(key)) { FileLog("[GL-USE] %016llx is in use by the other player: not used here", (unsigned long long)key); return false; }
    if (!exit || s_Exit.Leaving()) return true;
    HeroAt(s_ExitUse.at); WhoSeh(who); s_ExitUse.self = self; s_ExitUse.how = how;
    const bool again = s_Exit.Mine(); s_Exit.Use(false);
    if (!again) FileLog("[GL-EXIT] this player is ready to leave through %016llx (%d of 2)", (unsigned long long)key, s_Exit.Theirs() ? 2 : 1);
    return false;
}
bool GhostSync::ExitLeaving() { std::lock_guard l(m_Mx); return s_Exit.Leaving(); }
const char* GhostSync::ExitText() { std::lock_guard l(m_Mx); return m_Active ? s_Exit.Text() : nullptr; }
void GhostSync::ExitStep(const SendFn& send) {
    if (s_Exit.Mine() && !s_Exit.Area()) {
        float p[3]; if (HeroAt(p)) { const float x = p[0] - s_ExitUse.at[0], y = p[1] - s_ExitUse.at[1], z = p[2] - s_ExitUse.at[2]; if (x * x + y * y + z * z > Exit::kNear2 && s_Exit.WalkedAway()) FileLog("[GL-EXIT] this player walked away from the exit"); }
    }
    const bool leave = s_Exit.Leave(m_IsHost);
    for (uint32_t word; s_Exit.Next(word);) { const PinEventPayload p{ 4, 0, 0, 0, word }; send(PacketType::DoorPin, &p, sizeof p, true); }
    if (!leave) return;
    s_ExitTakenUs = GetTickCount64() * 1000ull; SceneLeaving();
    const int done = s_ExitUse.area ? SehUse(&s_ExitUse.area, Exit::kOnCurrent) : UseStartSeh(s_ExitUse.self) && UseEntrySeh(s_ExitUse.self, s_ExitUse.who, s_ExitUse.how);
    FileLog("[GL-EXIT] both players are ready: leaving%s -> %d", s_ExitUse.area ? " through the area" : "", done);
}

void GhostSync::Tick(bool p_Active, uint64_t now, const SendFn& send) {
    if (p_Active != m_Active) { FileLog("[GL-12B] ghost sync %s", p_Active ? "ACTIVE (doors)" : "inactive"); m_Active = p_Active; if (!p_Active) SetPiecePeerGone(); }
    if (!m_Enabled) return;
    std::lock_guard l(m_Mx);
    if (m_IndexDone && now - s_RootsUs > 2000000) { s_RootsUs = now; if (NewBricks()) { m_IndexDone = false; m_IndexStartUs = 0; FileLog("[GL-12B] index: a new part of the level was loaded"); } }
    if (!m_IndexDone) IndexStep(now);
    if (!p_Active) return;
    for (auto& kv : m_DoorPendNpcClose) {
        if (!m_AutoCloseSync) break;
        PinEventPayload p{ 1, 0, kv.first, Crc32("AutoClose"), 0 }; if (m_OutDoor.size() < 512) m_OutDoor.push_back(p); ++m_NpcDoorTx;
        FileLog("[GL-13B] door key=%016llx: NPC/auto close on %s -> queued", (unsigned long long)kv.first, m_IsHost ? "HOST" : "CLIENT");
    }
    m_DoorPendNpcClose.clear();
    for (const PinEventPayload& sp : s_OutShot) { send(PacketType::DoorPin, &sp, sizeof(sp), true); ++s_ShotTx; }
    s_OutShot.clear();
    for (const PinEventPayload& up : s_OutUse) { send(PacketType::DoorPin, &up, sizeof(up), true); ++s_UseTx; }
    s_OutUse.clear();
    SetPieceSetHost(m_IsHost); SetPieceTick([&](const PinEventPayload& sp) { send(PacketType::DoorPin, &sp, sizeof(sp), true); });
    if (!s_UseLocks.empty()) { const uint64_t t = GetTickCount64() * 1000ull; std::vector<uint64_t> late; for (const auto& [k, v] : s_UseLocks) if (t > v.untilUs) late.push_back(k); for (uint64_t k : late) UnlockUse(k, "no end arrived"); }
    ExitStep(send);
    if (m_IndexDone) DoorStatesTx(send);
    const uint64_t snow = GetTickCount64() * 1000ull;
    for (size_t i = 0; i < s_ShotPend.size();) {
        const PendShot ps = s_ShotPend[i];
        if (snow < ps.dueUs) { ++i; continue; }
        s_ShotPend.erase(s_ShotPend.begin() + i);
        auto lo = s_ShotLocalUs.find(ps.key);
        if (lo != s_ShotLocalUs.end() && lo->second + 400000 >= ps.rxUs) { ++s_ShotDeduped; FileLog("[GL-EXPL] remote shot listener hit key=%016llx: the replayed bullet registered here already -> dropped", (unsigned long long)ps.key); continue; }
        auto it = s_ShotByKey.find(ps.key);
        if (it == s_ShotByKey.end() || !it->second) { ++s_ShotUnres; continue; }
        ZEntityRef e = it->second;
        t_Applying = true;
        const int ok = ps.pin == kBlown ? SehBlown(&e) : SehShotSignal(&e);
        t_Applying = false;
        s_ShotApplyUs[ps.key] = snow; if (ok) ++s_ShotApplied;
        FileLog("[GL-EXPL] remote shot listener hit key=%016llx: %s signalled %s (total applied %u)", (unsigned long long)ps.key, ps.pin == kBlown ? "blast" : "shot", ok == 2 ? "not needed, it reacted already" : ok ? "ok" : "FAULT", s_ShotApplied);
    }
    std::vector<PinEventPayload> out; out.swap(m_OutDoor);
    if (now - m_SecStartUs > 1000000) { m_SecStartUs = now; m_SecTx = 0; }
    for (size_t i = 0; i < out.size(); ++i) { const PinEventPayload& p = out[i];
        if (++m_SecTx > 60) { m_OutDoor.insert(m_OutDoor.begin(), out.begin() + i, out.end()); break; }
        send(PacketType::DoorPin, &p, sizeof(p), true); ++m_DoorTx;
        FileLog("[GL-12B] door tx key=%016llx pin=%08x(%s)", (unsigned long long)p.Key, p.Pin, PinName(p.Pin)); }
}

static void SignalPin(const ZEntityRef* e, uint32_t pin, uint8_t kind, uint32_t val) {
    ZObjectRef d;
    if (kind == 1) d = ZObjectRef::From<bool>(val != 0);
    else if (kind == 2) { int32_t v; std::memcpy(&v, &val, 4); d = ZObjectRef::From<int32_t>(v); }
    else if (kind == 3) { float v; std::memcpy(&v, &val, 4); d = ZObjectRef::From<float>(v); }
    e->SignalInputPin(pin, d);
}
static uintptr_t ExeBase() { static uintptr_t b = (uintptr_t)GetModuleHandleW(nullptr); return b; }
static int SehDoorApply(void* ent, int op, char* why, size_t whyCap) {
    __try {
        const uintptr_t B = ExeBase(); uint8_t* d = (uint8_t*)ent;
        const uintptr_t vt0 = *(uintptr_t*)d, vtI = *(uintptr_t*)(d + 0xB8);
        const bool single = vt0 == B + 0x1d78350_rva && vtI == B + 0x1d78250_rva, dbl = vt0 == B + 0x1d78090_rva && vtI == B + 0x1d77f90_rva;
        if (!single && !dbl) { snprintf(why, whyCap, "not a door object (vt=exe+%llx ivt=exe+%llx)", (unsigned long long)(vt0 - B), (unsigned long long)(vtI - B)); return 0; }
        if (op == 0 || op == 1) {
            void* iface = d + 0xB8; uintptr_t fn = ((uintptr_t*)vtI)[op == 0 ? 0xE0 / 8 : 0xE8 / 8];
            if (fn != B + (op == 0 ? 0x1aaaf0_rva : 0x1aab30_rva)) { snprintf(why, whyCap, "OpenIn/Out slot moved (exe+%llx)", (unsigned long long)(fn - B)); return 0; }
            reinterpret_cast<void(*)(void*)>(fn)(iface);
            snprintf(why, whyCap, "%s %s via IHM5Door vt+0x%X", single ? "SingleDoor2" : "DoubleDoor2", op == 0 ? "OpenIn" : "OpenOut", op == 0 ? 0xE0 : 0xE8); return 1;
        }
        static const uint8_t kPro[] = { 0x40,0x53,0x57,0x48,0x83,0xec,0x48,0x48,0x89,0x6c,0x24,0x68 };
        uint8_t* fn = (uint8_t*)(B + 0x1b9e20_rva);
        if (memcmp(fn, kPro, sizeof kPro)) { snprintf(why, whyCap, "close fn prologue mismatch"); return 0; }
        alignas(16) uint64_t nullRef[2] = { 0, 0 };
        reinterpret_cast<void(*)(void*, void*)>(fn)(d, nullRef);
        snprintf(why, whyCap, "%s Close via exe+1d0470", single ? "SingleDoor2" : "DoubleDoor2"); return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { snprintf(why, whyCap, "SEH fault %08lx", GetExceptionCode()); return 0; }
}
static int SehDoorLive(void* ent) {
    __try {
        const uintptr_t B = ExeBase(); const uint8_t* d = (const uint8_t*)ent; if (!d) return -1;
        const uintptr_t vt0 = *(const uintptr_t*)d, vtI = *(const uintptr_t*)(d + 0xB8);
        if (!((vt0 == B + 0x1d78350_rva && vtI == B + 0x1d78250_rva) || (vt0 == B + 0x1d78090_rva && vtI == B + 0x1d77f90_rva))) return -1;
        const int32_t s = *(const int32_t*)(d + 0x25C); return s >= 0 && s <= 3 ? s : -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
constexpr float kDoorHoldM = 2.0f;
static float SehHeroDistTo(const ZEntityRef* e) {
    __try {
        auto h = SDK()->GetLocalPlayer(); if (!h || !h.m_entityRef) return -1.f;
        auto* hs = h.m_entityRef.QueryInterface<ZSpatialEntity>(); auto* ds = e->QueryInterface<ZSpatialEntity>();
        if (!hs || !ds) return -1.f;
        const SMatrix a = hs->GetObjectToWorldMatrix(), b = ds->GetObjectToWorldMatrix();
        const float x = a.Trans.x - b.Trans.x, y = a.Trans.y - b.Trans.y, z = a.Trans.z - b.Trans.z;
        return std::sqrt(x * x + y * y + z * z);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1.f; }
}
static int SehSignal(const ZEntityRef* e, uint32_t pin, uint8_t kind, uint32_t val) { __try { SignalPin(e, pin, kind, val); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }

void GhostSync::DoorStatesTx(const SendFn& send) {
    const uint64_t now = GetTickCount64() * 1000ull;
    if (now - m_StatesTxUs < 5000000) return;
    m_StatesTxUs = now;
    std::vector<DoorStateEntry> all; all.reserve(m_DoorsByKey.size());
    for (auto& [key, e] : m_DoorsByKey) {
        if (!e) continue; const int s = SehDoorLive((void*)e.GetEntity());
        if (s == 0 || s == 1) all.push_back(DoorStateEntry{ key, (uint8_t)s });
    }
    constexpr size_t kPer = Link::PerPacket(sizeof(DoorStatesHeader), sizeof(DoorStateEntry)); const size_t parts = (all.size() + kPer - 1) / kPer; ++m_StatesSeq;
    for (size_t i = 0; i < parts; ++i) {
        const size_t n = std::min(kPer, all.size() - i * kPer);
        uint8_t buf[sizeof(DoorStatesHeader) + kPer * sizeof(DoorStateEntry)];
        DoorStatesHeader h{ m_StatesSeq, (uint16_t)n, (uint8_t)i, (uint8_t)parts }; std::memcpy(buf, &h, sizeof h);
        std::memcpy(buf + sizeof h, all.data() + i * kPer, n * sizeof(DoorStateEntry));
        send(PacketType::DoorStates, buf, sizeof h + n * sizeof(DoorStateEntry), false);
    }
}
void GhostSync::DoorStatesRx(const uint8_t* b, size_t n) {
    if (n < sizeof(DoorStatesHeader)) return;
    DoorStatesHeader h; std::memcpy(&h, b, sizeof h); if (n != sizeof h + h.Count * sizeof(DoorStateEntry)) return;
    const uint64_t now = GetTickCount64() * 1000ull;
    for (size_t i = 0; i < h.Count; ++i) {
        DoorStateEntry en; std::memcpy(&en, b + sizeof h + i * sizeof en, sizeof en); if (en.Open > 1) continue;
        auto it = m_DoorsByKey.find(en.Key);
        if (it == m_DoorsByKey.end() || !it->second) { ++m_CmpMissing; continue; }
        void* ent = (void*)it->second.GetEntity(); const int s = SehDoorLive(ent);
        if (s < 0) { ++m_CmpMissing; continue; }
        if (s >= 2) { ++m_CmpMoving; continue; }
        DoorCmp& c = m_DoorCmp[en.Key];
        if (s == en.Open) { ++m_CmpSame; c.sinceUs = 0; continue; }
        ++m_CmpDiff;
        if (!c.sinceUs || c.peer != en.Open) { c.sinceUs = now; c.peer = en.Open; continue; }
        const uint64_t forUs = now - c.sinceUs; if (forUs < 4000000) continue;
        if (m_IsHost) {
            if (forUs < 4500000 || (now - m_CmpLogUs) > 2000000) { m_CmpLogUs = now; FileLog("[GL-WORLD] door %016llx: open %d here, %d in the client's game for %.0f s (the client corrects)", (unsigned long long)en.Key, s, en.Open, forUs / 1e6); }
            continue;
        }
        auto hd = m_HeroDoorUs.find(en.Key); ZEntityRef e = it->second; const float dist = SehHeroDistTo(&e);
        if ((hd != m_HeroDoorUs.end() && now - hd->second < 8000000) || (dist >= 0.f && dist < kDoorHoldM)) {
            ++m_CmpHeld; FileLog("[GL-WORLD] door %016llx differs from the host (here %d, host %d) but our player %s: left alone", (unsigned long long)en.Key, s, en.Open,
                                 dist >= 0.f && dist < kDoorHoldM ? "stands in it" : "used it just now");
            c.sinceUs = now; continue;
        }
        const int dir = m_DoorLastDir.count(en.Key) ? m_DoorLastDir[en.Key] : 0, op = en.Open ? dir : 2;
        char why[160] = ""; m_DoorSuppress[en.Key] = now + 1500000;
        t_Applying = true; const int ok = SehDoorApply(ent, op, why, sizeof why); t_Applying = false;
        if (ok) { ++m_CmpFixed; m_DoorLocalState[en.Key] = en.Open; c.sinceUs = 0; }
        FileLog("[GL-WORLD] door %016llx: %s here, %s in the host's game for %.0f s -> %s: %s", (unsigned long long)en.Key, s ? "open" : "closed", en.Open ? "open" : "closed", forUs / 1e6,
                ok ? (en.Open ? "opened here" : "closed here") : "FAILED", why);
    }
    static uint64_t s_SumUs = 0;
    if (h.Part + 1 == h.Parts && now - s_SumUs > 30000000) {
        s_SumUs = now;
        FileLog("[GL-WORLD] doors so far: same %u, different %u, corrected here %u, left alone %u, moving %u, not here %u", m_CmpSame, m_CmpDiff, m_CmpFixed, m_CmpHeld, m_CmpMoving, m_CmpMissing);
    }
}

void GhostSync::OnPacket(PacketType t, const uint8_t* b, size_t n) {
    if (!m_Active) { FileLog("[GL-12B] rx %u ignored: ghost sync inactive", (unsigned)t); return; }
    std::lock_guard l(m_Mx);
    const uint64_t now = GetTickCount64() * 1000ull;
    if (t == PacketType::DoorStates) { DoorStatesRx(b, n); return; }
    if (t == PacketType::DoorPin && n >= sizeof(PinEventPayload)) {
        PinEventPayload p; std::memcpy(&p, b, sizeof(p));
        if (p.Cat == 4) {
            s_Exit.Heard(p.Data); FileLog("[GL-EXIT] the other player %s", p.Data == Exit::kGo ? "leaves now" : p.Data == Exit::kReady ? "is ready to leave" : "is no longer at the exit"); return;
        }
        if (p.Cat == 5 || p.Cat == 6) { SetPieceOnPacket(p); return; }
        if (p.Cat == 3) {
            ++s_UseRx; const char* use = UsePin(p.Pin); if (!use) return;
            const auto u = s_UseByKey.find(p.Key); static int s_A = 0;
            if (u == s_UseByKey.end() || !u->second) { ++s_UseUnres; if (s_A++ < 300) FileLog("[GL-USE] other player: %s on %016llx: no such object here", use, (unsigned long long)p.Key); return; }
            ZEntityRef ue = u->second;
            if (IsExit(&ue)) {
                const uint64_t nowUs = GetTickCount64() * 1000ull;
                if (!m_SharedExit) { if (s_A++ < 300) FileLog("[GL-USE] the other player took exit %016llx: not followed here (coop_shared_exit=0)", (unsigned long long)p.Key); return; }
                if (s_ExitTakenUs && nowUs - s_ExitTakenUs > 1000000) { if (s_A++ < 300) FileLog("[GL-USE] the other player took exit %016llx: dropped, this game already took an exit", (unsigned long long)p.Key); return; }
                if (!s_ExitTakenUs) s_ExitTakenUs = nowUs;
                SceneLeaving();
                FileLog("[GL-USE] the other player took exit %016llx (%s): taking the same exit here", (unsigned long long)p.Key, use);
            }
            else { ScenePeerUse(GetTickCount64()); SetPiecePeerUse(); HeroGateUsed(ue, true); }
            const bool started = p.Pin == 0x7b2baf46u, done = ExitDonePin(p.Pin);
            if (started && !s_UseLocks.count(p.Key)) {
                UseLock k{}; k.untilUs = GetTickCount64() * 1000ull + kUseLockUs; const int r = PromptShow(&ue, &k.action, false); if (r != 1) k.action = ZEntityRef(); s_UseLocks[p.Key] = k;
                static int n = 0; if (n++ < 60) FileLog("[GL-USE] the other player is using %016llx: prompt off here (%d)", (unsigned long long)p.Key, r);
            }
            if (done || p.Pin == 0x5a55c687u) {
                std::vector<uint64_t> all; if (done || s_UseLocks.count(p.Key)) for (const auto& [lk, lv] : s_UseLocks) all.push_back(lk);
                for (uint64_t lk : all) UnlockUse(lk, done ? "done" : "stopped");
            }
            if (p.Pin == 0x003fb459u && m_FullUse && UseNativeOk() && !IsExit(&ue)) {
                t_Applying = true; const int r = UseDoneHere(&ue); t_Applying = false; if (r > 0) ++s_UseApplied;
                if (s_A++ < 300) FileLog("[GL-USE] other player: %s on %016llx -> %s", use, (unsigned long long)p.Key, r > 0 ? "the game's own routine ran here too" : r < 0 ? "FAULT" : "could not run");
                if (r) return;
            }
            t_Applying = true; const int ok = SehUse(&ue, p.Pin); t_Applying = false; s_UseApplied += ok;
            if (s_A++ < 300) FileLog("[GL-USE] other player: %s on %016llx -> %s", use, (unsigned long long)p.Key, ok ? "done here too" : "FAULT");
            return;
        }
        if (p.Cat == 2) {
            const uint64_t sn = GetTickCount64() * 1000ull;
            if (Event::Direct(Event::Of(p.Pin))) {
                ++s_ResultRx; const auto r = s_ShotByKey.find(p.Key); static int s_D = 0;
                if (r == s_ShotByKey.end() || !r->second) { ++s_ShotUnres; if (s_D++ < 200) FileLog("[GL-EXPL] other game: %016llx reached its limit or was touched: no such object here", (unsigned long long)p.Key); return; }
                if (!s_Twins[Event::Slot(p.Key, p.Pin)].Theirs(sn / 1000)) { ++s_ResultSame; if (s_D++ < 200) FileLog("[GL-EXPL] other game: %016llx pin %08x: happened here too", (unsigned long long)p.Key, p.Pin); return; }
                ZEntityRef re = r->second; t_Applying = true; const int ok = SehResult(&re, p.Pin); t_Applying = false;
                if (ok == 1) ++s_ResultApplied; else ++s_ResultOff;
                if (s_D++ < 200) FileLog("[GL-EXPL] other game: %016llx %s -> %s", (unsigned long long)p.Key, p.Pin == Event::kTouched ? "was touched" : "took enough damage", ok == 1 ? "done here too" : ok ? "switched off here" : "FAULT");
                return;
            }
            ++s_ShotRx;
            if (s_ShotByKey.find(p.Key) == s_ShotByKey.end()) { ++s_ShotUnres; static int s_U = 0; if (s_U++ < 10) FileLog("[GL-EXPL] rx shot listener hit key=%016llx: not in the local index", (unsigned long long)p.Key); return; }
            if (s_ShotPend.size() < 256) s_ShotPend.push_back(PendShot{ p.Key, sn, sn + 500000, p.Pin });
            static int s_R = 0; if (s_R++ < 40) FileLog("[GL-EXPL] rx shot listener hit key=%016llx -> pending 500 ms (waits for the replayed bullet)", (unsigned long long)p.Key);
            return;
        }
        ++m_DoorRx;
        auto it = m_DoorsByKey.find(p.Key);
        if (it == m_DoorsByKey.end() || !it->second) { ++m_DoorUnresolved; FileLog("[GL-12B] door rx key=%016llx pin=%08x(%s) UNRESOLVED (door not in local index; index done=%d doors=%u)", (unsigned long long)p.Key, p.Pin, PinName(p.Pin), (int)m_IndexDone, m_Doors); return; }
        ZEntityRef e = it->second;
        m_DoorSuppress[p.Key] = now + 1500000;
        if (p.Pin == Crc32("AutoClose")) {
            ++m_NpcDoorRx;
            const float dist = SehHeroDistTo(&e);
            if (dist >= 0.f && dist < kDoorHoldM) {
                const int dir = m_DoorLastDir.count(p.Key) ? m_DoorLastDir[p.Key] : 0;
                const bool open = m_DoorLocalState.count(p.Key) && m_DoorLocalState[p.Key] == 1;
                auto& last = m_DoorReopenTxUs[p.Key];
                if (open && now - last > 3000000) {
                    last = now; PinEventPayload r{ 1, 0, p.Key, Crc32(dir == 0 ? "OpenIn" : "OpenOut"), 0 };
                    if (m_OutDoor.size() < 512) m_OutDoor.push_back(r);
                }
                FileLog("[GL-13B] door rx key=%016llx AutoClose: KEPT OPEN, our hero is %.1f m away%s", (unsigned long long)p.Key, dist, open ? " (re-open sent)" : "");
                return;
            }
            p.Pin = Crc32("NpcClose");
            m_DoorSuppress[p.Key] = now + 1500000;
        }
        const bool npc = p.Pin == Crc32("NpcOpenIn") || p.Pin == Crc32("NpcOpenOut") || p.Pin == Crc32("NpcClose");
        if (npc && p.Pin != Crc32("NpcClose")) { ++m_NpcDoorRx; if (m_IsHost) { FileLog("[GL-13B] door rx key=%016llx %s IGNORED: we are host (NPC authority)", (unsigned long long)p.Key, PinName(p.Pin)); return; } }
        const int op = (p.Pin == Crc32("OpenIn") || p.Pin == Crc32("NpcOpenIn")) ? 0 : (p.Pin == Crc32("OpenOut") || p.Pin == Crc32("NpcOpenOut")) ? 1 : (p.Pin == Crc32("Close") || p.Pin == Crc32("NpcClose")) ? 2 : -1;
        if (op >= 0) {
            void* ent = (void*)e.GetEntity(); const int live = SehDoorLive(ent);
            auto st = m_DoorLocalState.find(p.Key); const int cur = live >= 0 ? (live == 1 || live == 2 ? 1 : 0) : st == m_DoorLocalState.end() ? -1 : st->second;
            if ((op <= 1 && cur == 1) || (op == 2 && cur == 0)) { ++m_DoorSkipSame;
                FileLog("[GL-13A] door rx key=%016llx %s: SKIP, already %s here (live state %d)", (unsigned long long)p.Key, PinName(p.Pin), cur ? "open" : "closed", live); return; }
            char why[160] = "";
            t_Applying = true; const int ok = SehDoorApply(ent, op, why, sizeof why); t_Applying = false;
            if (ok) { ++m_DoorApplied; ++m_DoorNativeOk; m_DoorLocalState[p.Key] = op <= 1 ? 1 : 0; } else ++m_DoorNativeFail;
            if (npc) FileLog("[GL-13B] NPC door rx key=%016llx %s -> %s", (unsigned long long)p.Key, PinName(p.Pin), ok ? "APPLIED" : "FAILED");
            FileLog("[GL-13A] door rx key=%016llx %s ent=%p state-before=%d -> %s: %s", (unsigned long long)p.Key, PinName(p.Pin), ent, cur, ok ? "APPLIED" : "FAILED", why);
            return;
        }
        t_Applying = true; const int ok = SehSignal(&e, p.Pin, p.DataKind, p.Data); t_Applying = false;
        if (ok) ++m_DoorApplied;
        FileLog("[GL-12B] door rx key=%016llx pin=%08x(%s) kind=%u val=%08x -> SignalInputPin %s", (unsigned long long)p.Key, p.Pin, PinName(p.Pin), p.DataKind, p.Data, ok ? "applied" : "SEH FAULT (skipped)");
    }
}

void GhostSync::DrawUI() {
    if (!ImGui::CollapsingHeader("Glacier Link Multiplayer sync (doors)")) return;
    ImGui::Text("enabled=%d active=%d index %s: doors %u (faults %u)", (int)m_Enabled, (int)m_Active, m_IndexDone ? "done" : "building", m_Doors, m_IndexFaults);
    ImGui::Text("doors tx %u rx %u applied %u unresolved %u echo-blocked %u", m_DoorTx, m_DoorRx, m_DoorApplied, m_DoorUnresolved, m_DoorEchoBlocked);
    ImGui::Text("NPC doors: role %s tx %u rx %u", m_IsHost ? "HOST" : "CLIENT", m_NpcDoorTx, m_NpcDoorRx);
    ImGui::Text("Native door apply ok %u failed %u skipped(same state) %u", m_DoorNativeOk, m_DoorNativeFail, m_DoorSkipSame);
}
}
