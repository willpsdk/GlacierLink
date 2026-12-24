#include "ReviveAction.h"
#include <atomic>
#include <cstring>
#include <Windows.h>
#include "Globals.h"
#include "Functions.h"
#include "FileLog.h"
#include <Glacier/ZScene.h>
#include <Glacier/ZSpatialEntity.h>
#include <Glacier/ZModule.h>
#include <Glacier/EntityFactory.h>
#include <Glacier/ZResource.h>
#include <Glacier/SExternalReferences.h>
#include <Glacier/Reflection.h>

namespace GL {
namespace {
constexpr uint64_t kTemp = 0x00dfe6f696d67486ull;
constexpr float kParkZ = -3000.f;

TResourcePtr<ZTemplateEntityFactory> s_Res;
ZEntityRef s_Ent;
bool s_ResReq = false, s_Spawned = false, s_Failed = false, s_Parked = true, s_Configured = false;
float s_Placed[3] = { 0, 0, 0 };
uint64_t s_ReqUs = 0, s_LastLogUs = 0;
uint32_t s_Pins = 0, s_PinLogged = 0;
std::atomic<bool> s_Press{ false };
const char* s_Status = "idle";

uint32_t Crc(const char* s) { return Hash::Crc32(s, std::strlen(s)); }
uint64_t NowUs() { return GetTickCount64() * 1000ull; }

bool ResidentSeh(const TResourcePtr<ZTemplateEntityFactory>& r) {
    __try {
        if (r.m_nResourceIndex.val < 0) return false;
        return r.GetResourceInfo().status == RESOURCE_STATUS_VALID && r.GetResourceData() != nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
int SpawnSeh(ZEntityRef& out, TResourcePtr<ZTemplateEntityFactory>& res, ZEntityRef scene) {
    __try {
        SExternalReferences ext;
        Functions::ZEntityManager_NewEntity->Call(Globals::EntityManager, out, "", res, scene, ext, -1);
        return out ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
int PlaceSeh(ZEntityRef e, const float* p) {
    __try {
        auto* sp = e.QueryInterface<ZSpatialEntity>(); if (!sp) return 0;
        SMatrix m = sp->GetObjectToWorldMatrix();
        m.Trans.x = p[0]; m.Trans.y = p[1]; m.Trans.z = p[2];
        sp->SetObjectToWorldMatrixFromEditor(m);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
bool IsChildSeh(ZEntityRef e) {
    __try { return e.GetEntity() == s_Ent.GetEntity() || e.IsAnyParent(s_Ent); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
template <class T> bool SetP(const char* name, const T& v) {
    bool ok = false;
    __try { ok = s_Ent.SetProperty(Crc(name), v); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    FileLog("[GL-REV] set %s -> %s", name, ok ? "ok" : "no such property / failed");
    return ok;
}
bool SetStr(const char* name, const char* text) {
    bool ok = false;
    __try { ok = s_Ent.SetProperty(Crc(name), ZString::AllocateFromCStr(text)); } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    FileLog("[GL-REV] set %s='%s' -> %s", name, text, ok ? "ok" : "no such property / failed");
    return ok;
}
void Configure() {
    SetStr("m_sPromptText", "Revive player");
    SetP<bool>("m_bRequiresHitmanFacing", false);
    SetP<bool>("m_bRequiresHitmanInFront", false);
    SetP<bool>("m_bOverrideInteractionRange", true);
    SetP<float>("m_fOverrideInteractionRangeValue", 3.0f);
    SetP<bool>("m_bIgnoreCollision", true);
    SetP<bool>("m_bValueuseonce", false);
    s_Configured = true;
}
}

const char* ReviveActionStatus() { return s_Status; }

void ReviveActionReset() {
    s_Ent = ZEntityRef(); s_Res = TResourcePtr<ZTemplateEntityFactory>(); s_ResReq = s_Spawned = s_Failed = s_Configured = false; s_Parked = true;
    s_Press.store(false); s_Pins = s_PinLogged = 0; s_ReqUs = 0; s_Status = "idle";
}

bool ReviveActionOwns(ZEntityRef entity) { return s_Spawned && IsChildSeh(entity); }
bool ReviveActionConsume() { return s_Press.exchange(false); }

void ReviveActionOnOutPin(ZEntityRef entity, uint32_t pinId) {
    if (!s_Spawned || s_Parked) return;
    static const uint32_t kStarted = Crc("Started"), kCompleted = Crc("Completed"), kUsed = Crc("ItemUsed");
    if (pinId != kStarted && pinId != kCompleted && pinId != kUsed) return;
    if (!IsChildSeh(entity)) return;
    ++s_Pins;
    if (s_PinLogged++ < 12) FileLog("[GL-REV] prompt pin %s fired -> revive request", pinId == kStarted ? "Started" : pinId == kCompleted ? "Completed" : "ItemUsed");
    s_Press.store(true);
}

bool ReviveActionTick(bool want, const float pos[3]) {
    if (s_Failed) { s_Status = "failed (ImGui fallback)"; return false; }
    if (!want) {
        if (s_Spawned && !s_Parked) { const float pk[3] = { s_Placed[0], s_Placed[1], kParkZ }; PlaceSeh(s_Ent, pk); s_Parked = true; s_Placed[2] = kParkZ; FileLog("[GL-REV] prompt parked"); }
        s_Status = s_Spawned ? "parked" : "idle";
        return false;
    }
    const uint64_t now = NowUs();
    if (!s_Spawned) {
        if (!Globals::Hitman5Module || !Globals::Hitman5Module->m_pEntitySceneContext || !Globals::EntityManager || !Globals::ResourceManager) { s_Status = "no scene"; return false; }
        const auto scene = Globals::Hitman5Module->m_pEntitySceneContext->m_pScene;
        if (!scene) { s_Status = "no scene"; return false; }
        if (!s_ResReq) {
            Globals::ResourceManager->GetResourcePtr(s_Res, ZRuntimeResourceID(kTemp), 0);
            s_ResReq = true; s_ReqUs = now;
            FileLog("[GL-REV] requested prefab TEMP %016llx (resource index %d)", (unsigned long long)kTemp, s_Res.m_nResourceIndex.val);
        }
        if (!ResidentSeh(s_Res)) {
            s_Status = "loading prefab";
            if (now - s_ReqUs > 20000000ull) { s_Failed = true; FileLog("[GL-REV] prefab did not become resident in 20 s -> ImGui fallback"); }
            return false;
        }
        const int r = SpawnSeh(s_Ent, s_Res, scene.m_entityRef);
        if (r != 1) { s_Failed = true; FileLog("[GL-REV] NewEntity(prefab) failed (%d) -> ImGui fallback", r); return false; }
        s_Spawned = true; s_Parked = true; s_Placed[0] = pos[0]; s_Placed[1] = pos[1]; s_Placed[2] = kParkZ;
        FileLog("[GL-REV] spawned native revive prompt entity %p", (void*)s_Ent.GetEntity());
        Configure();
    }
    const float want3[3] = { pos[0], pos[1], pos[2] + 0.6f };
    const float dx = want3[0] - s_Placed[0], dy = want3[1] - s_Placed[1], dz = want3[2] - s_Placed[2];
    if (s_Parked || dx * dx + dy * dy + dz * dz > 0.0025f) {
        const int r = PlaceSeh(s_Ent, want3);
        if (r != 1) { s_Failed = true; FileLog("[GL-REV] prompt root is not a spatial entity / move faulted (%d) -> ImGui fallback", r); return false; }
        if (s_Parked) FileLog("[GL-REV] prompt placed at (%.2f %.2f %.2f)", want3[0], want3[1], want3[2]);
        s_Placed[0] = want3[0]; s_Placed[1] = want3[1]; s_Placed[2] = want3[2]; s_Parked = false;
    }
    s_Status = "native prompt active";
    return true;
}
}
