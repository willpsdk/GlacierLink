#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include "Hooks.h"
#include "Glacier/ZScene.h"

namespace GL {

static constexpr bool kGhostRealMission = true;
static constexpr bool kInjectGhostBricks = true;
constexpr bool kHideObjectives = false;
void ConfigureGhostMaps(bool allMaps, bool missionSpawn);
bool MissionSpawnEnabled();
bool GhostPlayerBricksFor(const char* scene);
const char* GhostEntranceBrick(const char* scene);
class MapSelect {
public:
    ~MapSelect();
    void Init();
    void OnClearScene();
    void Tick();
    void DrawUI();
    bool RealMissionActive() const;
    const char* DestId() const;
    const char* DestScene() const;
    const char* DestCodeHint() const;
    const char* DestEntranceId() const;
    const char* DestLocation() const;
    void ApplyLoadScene(SSceneInitParameters& p);
    unsigned AddGhostBricks(SSceneInitParameters& p);
    bool OwnerSetDest(int index);
    int SelectedIndex() const { return m_Sel; }
    uint32_t m_GetForPlayRewrites = 0, m_LoadSceneApplies = 0, m_BrickStripped = 0, m_BrickAdded = 0;

private:
    DECLARE_DETOUR_WITH_CONTEXT(MapSelect, void, OnGetForPlay2,
        const ZString& id, const ZString& locationId, const ZDynamicObject& extraGameChangedIds, int difficulty,
        const std::function<void(const ZDynamicObject&)>& onOk, const std::function<void(int)>& onError,
        ZAsyncContext* ctx, const SHttpRequestBehavior& behavior);

    void RefreshFromLobby();
    int m_Sel = 0;
    char m_DestId[64]{};
    char m_Scene[160]{};
    char m_Code[64]{};
    char m_Entrance[64]{};
    char m_Location[64]{};
    bool m_HaveDest = false;
    uint64_t m_LastPollUs = 0;
    uint32_t m_LogN = 0;
};

MapSelect& Maps();

}
