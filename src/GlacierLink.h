#pragma once
#include "LocalSteamShim.h"
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <Glacier/ZScene.h>
class ZInputAction;

#include "IPluginInterface.h"
#include "Hooks.h"
#include "Glacier/SOnlineEvent.h"
#include "Glacier/ZActor.h"
class ZLevelManager;
#include "Glacier/ZEntity.h"
#include "Glacier/ZMath.h"
#include "Transport.h"
#include "Packet.h"
#include "LeaveLogic.h"
#include "Link.h"
#include "RemoteAvatar.h"
#include "MissionParity.h"
#include "MapSelect.h"

class GlacierLink : public IPluginInterface {
public:
    ~GlacierLink() override;
    void Init() override;
    void OnEngineInitialized() override;
    void OnDrawMenu() override;
    void OnDrawUI(bool p_HasFocus) override;
    void OnDraw3D(IRenderer* p_Renderer) override;

private:
    void OnFrameUpdate(const SGameUpdateEvent& p_UpdateEvent);
    bool m_StaleLogged = false;
    DECLARE_PLUGIN_DETOUR(GlacierLink, bool, OnLoadScene, ZEntitySceneContext*, SSceneInitParameters&);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, OnClearScene, ZEntitySceneContext* th, bool p_KeepLoaded);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, OnCreateScene, ZEntitySceneContext* th, bool p_Reset);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, OnStartGame, ZLevelManager* th);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, GtActorCtor, ZActor*, ZComponentCreateInfo*);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, GtActivateEntity, ZEntityManager* th, ZEntityRef* entity, void* a3);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, RegActivateEntity, ZEntityManager* th, ZEntityRef* entity, void* a3);
    DECLARE_PLUGIN_DETOUR(GlacierLink, ZEntityRef*, GtNewUninitEntity, ZEntityManager* th, ZEntityRef& result, const ZString& sDebugName, IEntityFactory* pEntityFactory, const ZEntityRef& logicalParent, uint64_t entityID, const SExternalReferences& externalRefs, bool unk0);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, GtDeleteEntity, ZEntityManager* th, const ZEntityRef& entityRef, const SExternalReferences& externalRefs);
    DECLARE_PLUGIN_DETOUR(GlacierLink, ZTemplateEntityBlueprintFactory*, GtTemplateBpFactory, ZTemplateEntityBlueprintFactory* th, STemplateEntityBlueprint* bp, ZResourcePending& pending);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, GtCreateScene, ZEntitySceneContext* th, bool bResetScene);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, GtSetLoadingStage, ZEntitySceneContext* th, ESceneLoadingStage stage);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, GtOnlineEvent, ZAchievementManagerSimple* th, const SOnlineEvent& event);
    DECLARE_PLUGIN_DETOUR(GlacierLink, bool, RecOutPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data);
    DECLARE_PLUGIN_DETOUR(GlacierLink, bool, OnFireProjectiles, ZHM5ItemWeapon* th, bool bMayStartSound);
    DECLARE_PLUGIN_DETOUR(GlacierLink, bool, OnActorYouGotHit, IBaseCharacter* th, const SHitInfo& hitInfo);
    DECLARE_PLUGIN_DETOUR(GlacierLink, float, OnInputAnalog, ZInputAction* th, int32_t controllerId);
    DECLARE_PLUGIN_DETOUR(GlacierLink, bool, RecInPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, GtAISignals1, ZGameStatsManager* th);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, GtAISignals2, ZGameStatsManager* th);
    DECLARE_PLUGIN_DETOUR(GlacierLink, bool, GtTryOpenMenu, ZGameUIManagerEntity* th, EGameUIMenu menu, bool force);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, GtSetTension, ZKnowledge* th, EGameTension t);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void*, GtLoadingScreen, void* th, void* a1);
    DECLARE_PLUGIN_DETOUR(GlacierLink, bool, GtSignalOutputPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data);
    DECLARE_PLUGIN_DETOUR(GlacierLink, bool, GtSignalInputPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, GtActorSetOutfit, ZActor* th, TEntityRef<ZGlobalOutfitKit> rOutfit, int32_t charset, int32_t variation, bool bNude);
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, GtHitmanSetOutfit, ZHitman5* th, TEntityRef<ZGlobalOutfitKit> rOutfitKit, int32_t nCharset, int32_t nVariation, bool bEnableOutfitModifiers, bool bIgnoreOutifChange);
    void GtTick(uint64_t now);

    void HandleMessage(const GL::Link::In& m);
    void DeliverHeld();
    void LinkTick(uint64_t now);
    void LinkOpen();
    GL::Link m_Link;
    struct HeldMessage { uint8_t Type, Run; uint32_t Scene, Seq; uint64_t TimeUs; std::vector<uint8_t> Body; };
    std::deque<HeldMessage> m_Held;
    std::vector<GL::LinkStatsEntry> m_PeerCounts; uint64_t m_LinkStatsTxUs = 0, m_LinkLogUs = 0; GL::Link::Totals m_LinkLast{}; float m_KbOut = 0, m_KbIn = 0;
    void SendPacket(GL::PacketType p_Type, const void* p_Payload, size_t p_Len, bool p_Reliable);
    uint64_t CurrentSceneHash() const;
    static uint64_t NowUs();
    bool MonitorGhostReplica();
    bool m_GhostLite = false, m_RealMissionCoop = false, m_AutoLinked = false; uint64_t m_AutoLinkTryUs = 0; int m_AutoLinkTries = 0;
    void TickGhostLiteNoLink(uint64_t now);
    void SpawnListTick(uint64_t now, const char* forceReason = nullptr);
    std::string m_LastScene; uint64_t m_LoadSceneUs = 0;
    bool GhostLiteAllowed(GL::PacketType t) const;
    bool m_GhostFollowActive = false, m_GfMatOk = false; uint64_t m_GfAspect = 0, m_GfLastUs = 0; float m_GfLastPos[3] = {}, m_GfLastYaw = 0, m_GfSpeed = 0;

    std::unique_ptr<GL::ITransport> m_Transport;
    char m_RoomInput[7]{}, m_RoomPending[7]{};
    char m_HostPort[8] = "27777";
    char m_JoinTarget[96] = "127.0.0.1:27777";
    std::string m_LastError;
    float m_SendHz = 25.f;
    uint64_t m_LastSendUs = 0, m_LastPingUs = 0;
    uint32_t m_Rejected = 0;
    enum class Pending { None, Host, Join, Auto, Close, EosHost, EosJoin, EosFind } m_Pending = Pending::None;
    bool m_ShowWindow = false;
    int m_RoomMap=0, m_MapRequest=-1;
    bool m_RoomBusy=false;
    uint64_t m_RoomScreen=0;
    std::atomic<uint64_t> m_RoomTypingUntil{0};
    bool RoomIsOver(uint64_t now);
    bool m_RoomPlayed=false; uint64_t m_RoomLobby=0, m_RoomEmptyUs=0;
    bool m_EscWas=false, m_PauseOpened=false;
    DECLARE_PLUGIN_DETOUR(GlacierLink, void, OnKeyboardUpdate, ZKeyboardWindows* th, bool a2);
    bool m_Initialized = false;
    bool m_DrawWireframe = true;
    float m_LastSentYaw = 0.f;
    uint32_t m_TransformsRx = 0;
    uint64_t m_LastStatUs = 0;
    bool m_LastTxReady = false;
    uint64_t m_LastSceneTxUs = 0, m_PeerSceneHash = 0, m_PeerSceneRxUs = 0, m_LocalReadySinceUs = 0;
    uint32_t m_PeerRun = 0;
    GL::Leave::Watch m_Leave; bool m_PeerBye = false;
    void TickLeave(uint64_t now, bool here, bool connected, uint64_t scene);
    bool m_PeerLoaded = false, m_SyncReady = false, m_SceneMismatchLogged = false;
    bool LocalLoaded() const;
    std::vector<uint8_t> m_HostSceneMsg; uint64_t m_LastSceneMsgTxUs = 0;
    std::string m_LobbyScene, m_LobbyCode, m_LobbyType; std::vector<std::string> m_LobbyBricks; bool m_LobbyStartGame = true;
    bool m_LobbyHave = false, m_LobbyLoadRequested = false, m_AutoLoad = true, m_LoadingFromLobby = false, m_LobbyLoadOnce = false;
    SSceneInitParameters* m_LobbyParams = nullptr;
    void TickLobby(uint64_t now);
    uint64_t m_LobbyLoadAtUs = 0;
    void LobbyLoadNow();
    void RequestFollowLoad(const char* why);
    void TickReadyDefer(uint64_t now);
    bool m_ReadyDeferPending = false, m_ReadyDeferReplaying = false;
    uint64_t m_ReadyDeferAtUs = 0;
    uint64_t m_ReadyDeferBeginUs = 0;
    ZEntitySceneContext* m_ReadyDeferCtx = nullptr;
    std::string m_ReadyDeferScene, m_ReadyDeferType, m_ReadyDeferCode;
    std::vector<std::string> m_ReadyDeferBricks; bool m_ReadyDeferStartGame = true;
    std::string m_ReadyDeferContract, m_ReadyDeferLocation;
    bool m_PeerForceLoading = false;
    bool m_PeerForceQueued = false;
    uint64_t m_PeerForceAtUs = 0;
    GL::LocalGhost::StartSceneInfo m_PeerForceInfo{};
    int m_PeerForceAttempts = 0;
    bool m_MissionStartDone = false;
    std::string m_MissionStartScene;
    bool m_NativeLoadAccepted = false;
    bool m_StartGameSuppressed = false;
    bool m_StartGameReplaying = false;
    ZLevelManager* m_StartGameLm = nullptr;
    uint64_t m_LoadWatchStartUs = 0;
    bool m_LoadWatchLogged = false;

    bool m_AutoRawLoad = false;
    bool m_FollowDisabled = false;
    bool m_PendingRawLoad = false, m_PendingPlanStart = false;
    uint64_t m_FollowRetryAtUs = 0;
    bool m_FollowPrompt = false;
    uint64_t m_SentinelSetUs = 0;
    char m_PromptText[256] = {};
    void UpdateHandshake(uint64_t now);
    float m_LastSentPos[2] = {0, 0};
    uint32_t m_HostLoadSeq = 0, m_LobbySeq = 0, m_LobbyDoneSeq = 0; bool m_LobbyFirstMsg = true;
    GL::LevelSyncHdr m_LobbyCtx{};
    uint64_t m_FollowStartUs = 0, m_FollowDeadlineUs = 0, m_ClientLoadSeenUs = 0, m_SceneLoadStartUs = 0;
    bool m_ContractPathTried = false; char m_FollowStatus[160] = "idle";
    bool StartContractViaEntity(const char* p_ContractId);
    bool m_SkipSync = true; uint32_t m_SkipSeqTx = 0, m_SkipSeqRx = 0, m_SkipsRx = 0, m_SkipsTx = 0;
    uint64_t m_PendingSkipUntilUs = 0, m_PendingSkipScene = 0; int m_IntroActive = 0; bool m_IntroGateLogged = false;
    bool m_RestartStay = false, m_RestartInPlace = false, m_KeepRole = false, m_JoinIn = false; uint64_t m_LevelSeed = 0;
    void SetupRun(bool menu); void SetupRole(); void SetupStoryStart(const char* scene, const char* where); void BeginRestartedRun(); bool CompleteLevelRequest(SSceneInitParameters& p);
    bool m_SkipRoleKnown = false, m_SkipOwner = false; unsigned m_HostSkipHeld = 0; uint64_t m_HostSkipHeldScene = 0, m_HostSkipHeldUntilUs = 0;
    bool m_PeerDowned = false, m_SentDowned = false; uint32_t m_PlayerStateSeq = 0; uint64_t m_PlayerStateTxUs = 0;
    void TickDowned(uint64_t now, bool linked);
    bool m_ReviveNative = true, m_ReviveNativeActive = false, m_RevivePrompt = false, m_EWas = false, m_ReviveFreeLook = true; uint32_t m_ReviveSeq = 0; uint64_t m_ReviveTxUs = 0, m_LookLastUs = 0;
    float m_AnalogYaw = 0.f, m_AnalogPitch = 0.f; bool m_AnalogKbm = true;
    float m_SpawnOffsetM = 1.0f; bool m_SpawnOffsetDone = false, m_SawIntro = false;
    void TickSpawnOffset(uint64_t now);
    int m_AiResends = 0; bool m_SawIntroForAi = false;
    void TickAiResend(uint64_t now);
    std::string IniSetting(const char* key, const char* def);
    bool m_DefaultEntranceSet = false, m_MissionSuitSet = false;
    bool m_LoadHoldInline = false;
    bool m_AiWakeFix = true;
    bool m_NpcSyncOn = true;
    bool m_ItemSyncOn = true, m_WeaponReplayOn = true, m_BreakablesOn = true, m_CrowdOn = true;
    void TickDefaultEntrance(int loadingStage);
    bool SkipLeader() const { return m_GhostLite ? m_SkipOwner : (m_Transport && m_Transport->IsHost()); }

    mutable std::mutex m_Mutex;
    GL::TransformSnapshot m_Prev{}, m_Last{};
    int m_SnapshotCount = 0;
    float m_PingMs = -1.f;
    GL::LinkState m_StateCache = GL::LinkState::Idle;
    std::string m_DescCache;
    float m_InterpDelayMs = 100.f;

    std::string m_AvatarError;
};

DECLARE_ZHM_PLUGIN(GlacierLink)
