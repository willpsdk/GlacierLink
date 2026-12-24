#include "MapSelect.h"
#include "MapSelectData.inc"
#include "MapSelectBricks.inc"
#include "LocalSteamShim.h"
#include "FileLog.h"
#include "Gameplay.h"
#include "imgui.h"
#include <Windows.h>
#include <cstring>
#include <string>
#include <vector>
#include <cctype>
#include <Glacier/ZString.h>
#include <Globals.h>
#include <Glacier/ZContract.h>
#include <Glacier/ZObject.h>
#include <Functions.h>
#include <functional>

namespace GL {
static MapSelect g_Maps;
MapSelect& Maps() { return g_Maps; }

static uint64_t NowUs() {
    LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c);
    return uint64_t(c.QuadPart / f.QuadPart) * 1000000ull + uint64_t(c.QuadPart % f.QuadPart) * 1000000ull / uint64_t(f.QuadPart);
}
static bool CiContains(const char* h, const char* n) {
    if (!h || !n) return false;
    for (; *h; ++h) {
        size_t i = 0;
        while (n[i] && h[i] && (char)tolower((unsigned char)h[i]) == (char)tolower((unsigned char)n[i])) ++i;
        if (!n[i]) return true;
    }
    return false;
}
static bool IsVersusBrick(const char* b) {
    return CiContains(b, "versus") || CiContains(b, "vs_race") || CiContains(b, "ui_versus");
}

MapSelect::~MapSelect() {
    if (Hooks::ZUserChannelContractsProxyBase_GetForPlay2)
        Hooks::ZUserChannelContractsProxyBase_GetForPlay2->RemoveDetoursWithContext(this);
}
void MapSelect::Init() {
    if (Hooks::ZUserChannelContractsProxyBase_GetForPlay2)
        Hooks::ZUserChannelContractsProxyBase_GetForPlay2->AddDetour(this, &MapSelect::OnGetForPlay2);
    FileLog("[GL-MS] MapSelect init: destinations=%zu GetForPlay2 detour=%d",
            MapSelectData::kDestCount, Hooks::ZUserChannelContractsProxyBase_GetForPlay2 ? 1 : 0);
}
void MapSelect::OnClearScene() {  }

bool MapSelect::RealMissionActive() const { return m_HaveDest && m_DestId[0]; }
const char* MapSelect::DestId() const { return m_DestId; }
const char* MapSelect::DestScene() const { return m_Scene; }
const char* MapSelect::DestCodeHint() const { return m_Code; }
const char* MapSelect::DestEntranceId() const { return m_Entrance; }
const char* MapSelect::DestLocation() const { return m_Location; }

void MapSelect::RefreshFromLobby() {
    std::string d = LocalGhost::GetGlDest();
    if (d.empty()) {
        if (m_HaveDest) FileLog("[GL-MS] gl_dest cleared");
        m_HaveDest = false; m_DestId[0] = 0; return;
    }
    if (m_HaveDest && d == m_DestId) return;
    for (size_t i = 0; i < MapSelectData::kDestCount; ++i) {
        if (d == MapSelectData::kDests[i].Id) {
            m_Sel = (int)i;
            strncpy_s(m_DestId, d.c_str(), _TRUNCATE);
            strncpy_s(m_Scene, MapSelectData::kDests[i].ScenePath, _TRUNCATE);
            strncpy_s(m_Code, MapSelectData::kDests[i].CodeHint, _TRUNCATE);
            strncpy_s(m_Entrance, MapSelectData::kDests[i].EntranceId, _TRUNCATE);
            strncpy_s(m_Location, MapSelectData::kDests[i].Location, _TRUNCATE);
            m_HaveDest = true;
            FileLog("[GL-MS] gl_dest=%s scene=%s entrance=%s", m_DestId, m_Scene, m_Entrance);
            FileLog("[GL-LS] %s gl_dest applied=%s loc=%s scene=%s entrance=%s", LocalGhost::IsLobbyOwner() ? "host" : "client", m_DestId, m_Location, m_Scene, m_Entrance);
            return;
        }
    }
    strncpy_s(m_DestId, d.c_str(), _TRUNCATE);
    m_Scene[0] = m_Code[0] = m_Entrance[0] = m_Location[0] = 0;
    m_HaveDest = true;
    FileLog("[GL-MS] gl_dest unknown catalog id=%s (still rewriting GetForPlay2)", m_DestId);
    FileLog("[GL-LS] %s gl_dest NOT in catalog id=%s (GetForPlay2 still rewritten)", LocalGhost::IsLobbyOwner() ? "host" : "client", m_DestId);
}

bool MapSelect::OwnerSetDest(int index) {
    if (index < 0 || (size_t)index >= MapSelectData::kDestCount) return false;
    if (!LocalGhost::IsLobbyOwner()) { FileLog("[GL-MS] OwnerSetDest: not lobby owner"); return false; }
    m_Sel = index;
    const auto& d = MapSelectData::kDests[index];
    if (!LocalGhost::SetGlDest(d.Id)) return false;
    strncpy_s(m_DestId, d.Id, _TRUNCATE);
    strncpy_s(m_Scene, d.ScenePath, _TRUNCATE);
    strncpy_s(m_Code, d.CodeHint, _TRUNCATE);
    strncpy_s(m_Entrance, d.EntranceId, _TRUNCATE);
    strncpy_s(m_Location, d.Location, _TRUNCATE);
    m_HaveDest = true;
    __try {
        if (Globals::ContractsManager && d.EntranceId[0]) {
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return true;
}

void MapSelect::Tick() {
    const uint64_t now = NowUs();
    if (now - m_LastPollUs < 250000) return;
    m_LastPollUs = now;
    if (LocalGhost::InLobby()) RefreshFromLobby();
}

static bool g_AllMaps = true, g_MissionSpawn = true;
static const char* const kGhostPlayerBricks[] = { "assembly:/_PRO/Scenes/bricks/ui_versus.brick",
                                                  "assembly:/_PRO/Scenes/bricks/vs_race_multiplayer.brick" };

void ConfigureGhostMaps(bool allMaps, bool missionSpawn) {
    g_AllMaps = allMaps; g_MissionSpawn = missionSpawn;
    FileLog("[GL-AM] Ghost Mode maps: %s, spawn: %s", allMaps ? "ALL mission scenes" : "Miami/Colombia only",
            missionSpawn ? "mission entrance" : "Ghost Mode spawn points");
}
bool MissionSpawnEnabled() { return g_MissionSpawn; }

static bool IsSeason2GhostScene(const char* s) { return CiContains(s, "/missions/miami/") || CiContains(s, "/missions/colombia/"); }

bool GhostPlayerBricksFor(const char* s) {
    if (!kInjectGhostBricks || !s || !*s) return false;
    return g_AllMaps || IsSeason2GhostScene(s);
}

const char* GhostEntranceBrick(const char* s) {
    if (!kInjectGhostBricks || !s || g_MissionSpawn) return nullptr;
    if (CiContains(s, "/missions/miami/")) return "assembly:/_pro/scenes/missions/miami/versus_entrance_miami.brick";
    if (CiContains(s, "/missions/colombia/")) return "assembly:/_PRO/Scenes/Missions/colombia/versus_entrance_colombia.brick";
    return nullptr;
}

static bool PerPcBrick(const char* destId, const char* brick) {
    if (!destId || !*destId || !brick || !*brick) return false;
    if (CiContains(brick, "cores.brick") && CiContains(brick, "scenario_")) return true;
    return CiContains(brick, "vr_setup.brick") || CiContains(brick, "vr_overrides_");
}

static unsigned AddMissionBricks(const char* destId, const char* scene, std::vector<std::string>& cur) {
    if ((!destId || !*destId) && scene)
        for (const auto& d : MapSelectData::kDests) if (_stricmp(d.ScenePath, scene) == 0) { destId = d.Id; break; }
    if (!destId || !*destId) return 0;
    unsigned n = 0;
    for (const auto& b : MapSelectData::kDestBricks) {
        if (_stricmp(b.Id, destId) != 0) continue;
        bool have = false;
        for (const auto& k : cur) if (_stricmp(k.c_str(), b.Brick) == 0) { have = true; break; }
        if (!have) { cur.emplace_back(b.Brick); ++n; FileLog("[GL-MB] add contract brick '%s'", b.Brick); }
    }
    return n;
}

unsigned MapSelect::AddGhostBricks(SSceneInitParameters& p) {
    const char* scene = p.m_SceneResource.c_str();
    if (!GhostPlayerBricksFor(scene)) { FileLog("[GR-5] scene '%s': Ghost Mode limited to Miami/Colombia (ghost_all_maps=0) -> no ghost bricks, Normal mode", scene ? scene : ""); return 0; }
    std::vector<const char*> kGhostBricks(std::begin(kGhostPlayerBricks), std::end(kGhostPlayerBricks));
    if (const char* ent = GhostEntranceBrick(scene)) kGhostBricks.push_back(ent);
    std::vector<std::string> cur;
    for (const auto& b : p.m_aAdditionalBrickResources) cur.emplace_back(b.c_str() ? b.c_str() : "");
    unsigned n = 0;
    for (const char* gb : kGhostBricks) {
        bool have = false;
        for (const auto& k : cur) if (_stricmp(k.c_str(), gb) == 0) { have = true; break; }
        if (!have) { cur.emplace_back(gb); ++n; ++m_BrickAdded; FileLog("[GR-2] add Ghost Mode brick '%s' (lobby mission, no gl_dest)", gb); }
    }
    n += AddMissionBricks(nullptr, scene, cur);
    if (n) { p.m_aAdditionalBrickResources.clear(); for (const auto& s : cur) p.m_aAdditionalBrickResources.push_back(ZString::AllocateFromCStr(s.c_str())); }
    return n;
}

void MapSelect::ApplyLoadScene(SSceneInitParameters& p) {
    if (!RealMissionActive()) return;
    const char* scene = m_Scene[0] ? m_Scene : p.m_SceneResource.c_str();
    const bool ghost = kGhostRealMission && GhostPlayerBricksFor(scene);
    const char* gEnt = ghost ? GhostEntranceBrick(scene) : nullptr;
    if (!ghost) EnsureGameModeNormal();
    else FileLog("[GR-1] ApplyLoadScene: keeping game mode id=%d (Ghost Mode player system; no SetGameMode(0))", GameModeId());
    p.m_Type = ZString::AllocateFromCStr("mission");
    if (m_Code[0]) p.m_CodeNameHint = ZString::AllocateFromCStr(m_Code);
    else p.m_CodeNameHint = ZString::AllocateFromCStr("GlacierLinkMission");
    if (m_Scene[0]) p.m_SceneResource = ZString::AllocateFromCStr(m_Scene);
    std::vector<std::string> kept;
    for (const auto& b : p.m_aAdditionalBrickResources) {
        const char* s = b.c_str();
        if (IsVersusBrick(s) && !(kGhostRealMission && (CiContains(s, "ui_versus.brick") || CiContains(s, "vs_race_multiplayer.brick")))) { ++m_BrickStripped; FileLog("[GL-MS] strip brick '%s'", s ? s : ""); continue; }
        if (PerPcBrick(m_DestId, s)) { ++m_BrickStripped; FileLog("[GL-MB] part '%s' depends on this PC: left out, so both games load the same level", s); continue; }
        kept.emplace_back(s ? s : "");
    }
    if (ghost) {
        std::vector<const char*> kGhostBricks(std::begin(kGhostPlayerBricks), std::end(kGhostPlayerBricks));
        if (gEnt) kGhostBricks.push_back(gEnt);
        for (const char* gb : kGhostBricks) {
            bool have = false;
            for (const auto& k : kept) if (_stricmp(k.c_str(), gb) == 0) { have = true; break; }
            if (!have) { kept.emplace_back(gb); ++m_BrickAdded; FileLog("[GR-1] add Ghost Mode brick '%s'", gb); }
        }
    }
    m_BrickAdded += AddMissionBricks(m_DestId, scene, kept);
    p.m_aAdditionalBrickResources.clear();
    for (const auto& s : kept) p.m_aAdditionalBrickResources.push_back(ZString::AllocateFromCStr(s.c_str()));
    ++m_LoadSceneApplies;
    for (const auto& s : kept) FileLog("[GL-MB] loading part '%s'", s.c_str());
    FileLog("[GL-MS] ApplyLoadScene dest=%s type=mission bricks_kept=%u stripped=%u added=%u ghost=%d",
            m_DestId, (unsigned)p.m_aAdditionalBrickResources.size(), m_BrickStripped, m_BrickAdded, (int)kGhostRealMission);
}

static ZDynamicObject* DynFind(ZDynamicObject* o, const char* key) {
    if (!o || !o->IsObject()) return nullptr;
    auto* kv = o->As<TArray<SDynamicObjectKeyValuePair>>(); if (!kv) return nullptr;
    for (auto& e : *kv) if (e.sKey.c_str() && _stricmp(e.sKey.c_str(), key) == 0) return &e.value;
    return nullptr;
}
static int HideObjectivesBody(ZDynamicObject* root, int* total) {
    ZDynamicObject* c = DynFind(root, "Contract"); ZDynamicObject* d = DynFind(c, "Data");
    ZDynamicObject* ob = DynFind(d, "Objectives");
    if (!ob || !ob->IsArray()) return -1;
    auto* arr = ob->As<TArray<ZDynamicObject>>(); if (!arr) return -1;
    if (!Functions::ZDynamicObject_Set) return -3;
    ZDynamicObject t; t = true; int n = 0;
    for (auto& o : *arr) { ++*total; if (!o.IsObject()) continue; Functions::ZDynamicObject_Set->Call(&o, ZString("IsHidden"), t); ++n; }
    return n;
}
static int HideObjectivesSeh(ZDynamicObject* root, int* total) {
    __try { return HideObjectivesBody(root, total); } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}

DEFINE_DETOUR_WITH_CONTEXT(MapSelect, void, OnGetForPlay2,
    const ZString& id, const ZString& locationId, const ZDynamicObject& extraGameChangedIds, int difficulty,
    const std::function<void(const ZDynamicObject&)>& onOk, const std::function<void(int)>& onError,
    ZAsyncContext* ctx, const SHttpRequestBehavior& behavior) {
    RefreshFromLobby();
    if (RealMissionActive() && m_DestId[0]) {
        const char* cur = id.c_str();
        if (!cur || strcmp(cur, m_DestId) != 0) {
            ZString& mut = const_cast<ZString&>(id);
            mut = ZString::AllocateFromCStr(m_DestId);
            ++m_GetForPlayRewrites;
            if (m_LogN < 30) FileLog("[GL-MS] GetForPlay2 rewrite '%s' -> '%s' (loc='%s')", cur ? cur : "", m_DestId,
                                     locationId.c_str() ? locationId.c_str() : "");
            ++m_LogN;
        }
        if (m_Location[0]) {
            ZString& loc = const_cast<ZString&>(locationId);
            loc = ZString::AllocateFromCStr(m_Location);
        }
        if (kGhostRealMission && kHideObjectives) {
            std::function<void(const ZDynamicObject&)> okCopy = onOk;
            std::function<void(const ZDynamicObject&)> wrapped = [okCopy](const ZDynamicObject& r) {
                int total = 0; const int n = HideObjectivesSeh(const_cast<ZDynamicObject*>(&r), &total);
                FileLog("[GR-6] GetForPlay2 response: objectives hidden=%d of %d (%s)", n, total,
                        n >= 0 ? "ok" : n == -1 ? "no Contract.Data.Objectives" : n == -3 ? "no ZDynamicObject_Set" : "SEH");
                if (okCopy) okCopy(r);
            };
            FileLog("[GR-6] GetForPlay2: wrapping onOk to hide objectives");
            p_Hook->CallOriginal(id, locationId, extraGameChangedIds, difficulty, wrapped, onError, ctx, behavior);
            return HookResult<void>(HookAction::Return());
        }
    }
    return HookResult<void>(HookAction::Continue());
}

void MapSelect::DrawUI() {
    if (!ImGui::CollapsingHeader("Destination (real mission)")) return;
    ImGui::TextDisabled("Lobby owner picks after join; writes gl_dest. Both rewrite GetForPlay2.");
    ImGui::Text("gl_dest: %s", m_HaveDest ? m_DestId : "(none)");
    if (m_HaveDest) ImGui::TextDisabled("scene %s | entrance %s", m_Scene, m_Entrance[0] ? m_Entrance : "(default)");
    ImGui::TextDisabled("GetForPlay rewrites %u | LoadScene applies %u | bricks stripped %u",
                        m_GetForPlayRewrites, m_LoadSceneApplies, m_BrickStripped);
    const bool owner = LocalGhost::IsLobbyOwner();
    if (!LocalGhost::InLobby()) { ImGui::TextDisabled("Join a lobby to pick a destination."); return; }
    if (!owner) { ImGui::TextDisabled("Waiting for lobby owner to pick…"); return; }
    static int s_Pick = 0;
    s_Pick = m_Sel;
    if (ImGui::BeginCombo("Mission", MapSelectData::kDests[s_Pick].CodeHint)) {
        for (int i = 0; i < (int)MapSelectData::kDestCount; ++i) {
            bool sel = (i == s_Pick);
            char label[128];
            snprintf(label, sizeof(label), "%s (%s)", MapSelectData::kDests[i].CodeHint, MapSelectData::kDests[i].Location);
            if (ImGui::Selectable(label, sel)) { s_Pick = i; OwnerSetDest(i); }
            if (sel) ImGui::SetItemDefaultFocus();
        }
        ImGui::EndCombo();
    }
    if (ImGui::Button("Apply destination")) OwnerSetDest(s_Pick);
    ImGui::SameLine();
    if (ImGui::Button("Clear")) { LocalGhost::SetGlDest(""); m_HaveDest = false; m_DestId[0] = 0; }
}
}
