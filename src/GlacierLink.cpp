#include "GlacierLink.h"
#include "Pumped.h"
#include "GameAddress.h"
#include "LauncherGate.h"

#include <cmath>
#include <unordered_map>
#include <mutex>
#include <atomic>
#include <cstring>
#include <Windows.h>

#include "Hooks.h"
#include "Perf.h"
#include "Logging.h"
#include "Globals.h"
#include "IconsMaterialDesign.h"
#include <Glacier/ZGameLoopManager.h>
#include <Glacier/SGameUpdateEvent.h>
#include <Glacier/ZHitman5.h>
#include <Glacier/ZItem.h>
#include "SharedWorld.h"
#include "MissionParity.h"
#include "MapSelect.h"
#include "MapSelectData.inc"
namespace GL::LocalGhost { int RoomAction(); }
#include <Glacier/ZSpatialEntity.h>
#include <Glacier/ZModule.h>
#include <Glacier/ZScene.h>
#include <Glacier/ZCameraEntity.h>
#include "Functions.h"
#include "NearPages.h"
#include "FileLog.h"
#include "Version.h"
#include <Glacier/ZActor.h>
#include "EntityKey.h"
#include "GhostTrace.h"
#include "WeaponReplay.h"
#include "Breakables.h"
#include "CrowdSync.h"
#include "GhostFall.h"
#include "HeroGate.h"
#include "HudSync.h"
#include "ImpactAudio.h"
#include "NpcVoice.h"
#include "SceneShare.h"
#include "SequenceSync.h"
#include "StorySync.h"
#include "RoomLayout.h"
#include "ContractEvents.h"
#include "ItemSync.h"
#include "Loadout.h"
#include "NpcSync.h"
#include "NpcPose.h"
#include "NpcBrain.h"
#include "AiWake.h"
static bool GtSehEntityInfo(const ZEntityRef* ref, uint64_t* id, float* x, float* y, float* z) {
    __try {
        if (!ref || !*ref) return false;
        if (const auto* t = (*ref)->GetType()) *id = t->m_nEntityID;
        if (auto* sp = ref->QueryInterface<ZSpatialEntity>()) { const SMatrix m = sp->GetObjectToWorldMatrix(); *x = m.Trans.x; *y = m.Trans.y; *z = m.Trans.z; }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
alignas(16) static uint8_t s_GtActCopy[sizeof(ZActor)];
static bool GtSafeActor(const ZActor* a, char* name, size_t cap, int* alive, float* hp) {
    name[0] = 0; *alive = -1; *hp = 0;
    if (!a || GhostTrace::SafeCopy(s_GtActCopy, a, sizeof(ZActor)) != sizeof(ZActor)) { snprintf(name, cap, "<unreadable>"); return false; }
    const ZActor* c = reinterpret_cast<const ZActor*>(s_GtActCopy); *alive = (int)c->m_bAlive; *hp = c->m_fCurrentHitPoints;
    GhostTrace::SafeZStr((const uint8_t*)a + offsetof(ZActor, m_sActorName), name, cap); return true;
}
static void GtDumpActors(const char* why) {
    if (!GhostTrace::Enabled() || !Globals::ActorManager) return;
    auto* am = Globals::ActorManager; int n = 0;
    for (const auto& ref : am->m_activatedActors) {
        ZActor* a = ref.m_pInterfaceRef; if (!a) continue;
        uint64_t id = 0; float x = 0, y = 0, z = 0; const bool ei = GtSehEntityInfo(&ref.m_entityRef, &id, &x, &y, &z);
        char nm[64]; int alive; float hp; GtSafeActor(a, nm, sizeof(nm), &alive, &hp);
        char tg[96]; GhostTrace::TagPtr(a, tg, sizeof(tg));
        GhostTrace::Event("actor[%s] #%d ptr=%p id=0x%llx name='%s' alive=%d hp=%.1f pos=(%.2f,%.2f,%.2f)%s tag=%s", why, n++, (void*)a,
                          (unsigned long long)id, nm, alive, hp, x, y, z, ei ? "" : " <entity unreadable>", tg);
    }
    GhostTrace::Event("actors[%s]: %d activated (list cap 500)", why, n);
}
static int GtRebuildMap() {
    if (!GhostTrace::Enabled()) return 0;
    auto s_H = SDK()->GetLocalPlayer(); void* hero = s_H ? (void*)s_H.m_pInterfaceRef : nullptr;
    void* hm[16]; int hn = 0; GhostTrace::HitmenSnapshot(hm, 16, &hn);
    GhostTrace::ActorsBegin();
    if (hero) GhostTrace::ActorAdd(hero, 1, "hero");
    for (int k = 0; k < hn; k++) if (hm[k] != hero) GhostTrace::ActorAdd(hm[k], 2, "hitman5");
    if (Globals::ActorManager) for (const auto& ref : Globals::ActorManager->m_activatedActors) { ZActor* a = ref.m_pInterfaceRef;
        if (a) { char nm[48]; GhostTrace::SafeZStr((const uint8_t*)a + offsetof(ZActor, m_sActorName), nm, sizeof(nm)); GhostTrace::ActorAdd(a, 0, nm); } }
    const int n = GhostTrace::ActorsEnd();
    GhostTrace::Event("actormap rebuilt: %d actors (hero=%p hitmen=%d) tagBusySkips=%u", n, hero, hn, GhostTrace::TagBusyCount());
    return n;
}
static uint64_t s_GtDumpAtUs = 0, s_GtLastRebuildUs = 0; static int s_GtDumpN = 0;
#include "EnginePatch.h"
#include "Gameplay.h"
#include "MissionUi.h"
#include "SpawnPatch.h"
#include "Downed.h"
#include "RestartKeep.h"
#include "TestDrive.h"
#include "ReviveAction.h"
#include "AiProbe.h"
#include "LocalSteamShim.h"
#include "GhostTrace.h"
#include "HeroTrace.h"
#include <Glacier/ZActor.h>
#include <Glacier/ZGameUIManager.h>
#include <Glacier/ZContract.h>
#include <Glacier/ZResource.h>
#include <Glacier/ZEntityManager.h>
#include <Glacier/Hash.h>
#include <Glacier/SExternalReferences.h>
#include <Glacier/ZResourceID.h>
#include <Glacier/CompileReflection.h>
#include "GhostSync.h"
#include "SafeMem.h"
#include "OwnLobby.h"
#include <Glacier/ZAIGameState.h>
static int g_TestRunSec = 0; static bool g_TestRunQuit = true; static uint64_t g_TestRunDoneFor = 0;
static void SentinelSet(bool on);
static bool SentinelExists();

using namespace GL;
static const char* MissionGate();

static const char* StateName(LinkState s) {
    switch (s) {
    case LinkState::Idle: return "Idle";
    case LinkState::Listening: return "Listening";
    case LinkState::Connecting: return "Connecting";
    case LinkState::Connected: return "Connected";
    default: return "Failed";
    }
}

static bool g_SupportedGame = false;
GlacierLink::~GlacierLink() {
    if (!g_SupportedGame) return;
    const ZMemberDelegate<GlacierLink, void(const SGameUpdateEvent&)> s_Delegate(this, &GlacierLink::OnFrameUpdate);
    if (Globals::GameLoopManager)
        Globals::GameLoopManager->UnregisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdateAlways);
    m_Transport.reset();
    NetThread::Stop();
    RemoveSkipHook();
    GL::RemoveMissionSpawnPatch();
    GL::RemoveHudSync();
    GL::RemoveDownedHooks();
    GL::RemoveAiProbe();
    GhostTrace::Shutdown();
    RemoveCrashHandlers();
    GL::LocalGhost::Shutdown();
}

void GlacierLink::Init() {
    HANDLE request=GL::LauncherRequest();
    if(!request)return;
    SetEnvironmentVariableW(L"GLACIERLINK_LAUNCH",nullptr);
    const auto& exe = GL::Address::Own();
    if (!exe.known) {
        FileLog("[GL-EXE] another build of the game: stamp 0x%08x, size 0x%x, %d of %d places found, %d missing, %d unclear, %d out of order", exe.stamp, exe.size, exe.found, exe.wanted, exe.missing, exe.conflicts, exe.disordered);
        for (size_t i = 0, e; i < exe.text.size(); i = e + 1) { e = exe.text.find('\n', i); if (e == std::string::npos) e = exe.text.size(); FileLog("[GL-EXE]   %s", exe.text.substr(i, e - i).c_str()); }
        if (!exe.readable || exe.missing || exe.conflicts) {
            CloseHandle(request);
            MessageBoxW(nullptr, L"Glacier Link does not support this version of HITMAN yet. Nothing was changed, the game runs without it.", L"Glacier Link", MB_OK | MB_ICONWARNING);
            return;
        }
    }
    g_SupportedGame = true;
    SetEvent(request); CloseHandle(request);
    if (!GL::NearPages::Hold((const uint8_t*)GetModuleHandleW(nullptr))) FileLog("[GL-HOOK] no memory could be set aside next to the game program");
    GL::LocalGhost::InstallAll();
    Hooks::ZEntitySceneContext_ClearScene->AddDetour(this, &GlacierLink::OnClearScene);
    Hooks::ZEntitySceneContext_LoadScene->AddDetour(this, &GlacierLink::OnLoadScene);
    Hooks::ZEntitySceneContext_CreateScene->AddDetour(this, &GlacierLink::OnCreateScene);
    InstallCrashHandlers();
    GhostTrace::Install();
    FileLog("[GL-12B] capture hooks: %s (active=%d)", GhostTrace::CaptureReport(), (int)GhostTrace::CaptureActive());
    Hooks::ZGameStatsManager_SendAISignals01->AddDetour(this, &GlacierLink::GtAISignals1);
    Hooks::ZGameStatsManager_SendAISignals02->AddDetour(this, &GlacierLink::GtAISignals2);
    Hooks::ZKnowledge_SetGameTension->AddDetour(this, &GlacierLink::GtSetTension);
    Hooks::ZKeyboardWindows_Update->AddDetour(this, &GlacierLink::OnKeyboardUpdate);
    if (GhostTrace::Enabled()) {
        Hooks::ZActor_ZActor->AddDetour(this, &GlacierLink::GtActorCtor);
        Hooks::ZEntityManager_ActivateEntity->AddDetour(this, &GlacierLink::GtActivateEntity);
        Hooks::ZEntityManager_NewUninitializedEntity->AddDetour(this, &GlacierLink::GtNewUninitEntity);
        Hooks::ZEntityManager_DeleteEntity->AddDetour(this, &GlacierLink::GtDeleteEntity);
        Hooks::ZTemplateEntityBlueprintFactory_ZTemplateEntityBlueprintFactory->AddDetour(this, &GlacierLink::GtTemplateBpFactory);
        Hooks::ZEntitySceneContext_CreateScene->AddDetour(this, &GlacierLink::GtCreateScene);
        Hooks::ZEntitySceneContext_SetLoadingStage->AddDetour(this, &GlacierLink::GtSetLoadingStage);
        Hooks::ZAchievementManagerSimple_OnEventReceived->AddDetour(this, &GlacierLink::GtOnlineEvent);
        Hooks::ZGameUIManagerEntity_TryOpenMenu->AddDetour(this, &GlacierLink::GtTryOpenMenu);
        Hooks::ZLoadingScreenVideo_ActivateLoadingScreen->AddDetour(this, &GlacierLink::GtLoadingScreen);
        Hooks::SignalOutputPin->AddDetour(this, &GlacierLink::GtSignalOutputPin);
        Hooks::SignalInputPin->AddDetour(this, &GlacierLink::GtSignalInputPin);
        Hooks::ZActor_SetOutfit->AddDetour(this, &GlacierLink::GtActorSetOutfit);
        Hooks::ZHitman5_SetOutfit->AddDetour(this, &GlacierLink::GtHitmanSetOutfit);
    }
    Hooks::ZEntityManager_ActivateEntity->AddDetour(this, &GlacierLink::RegActivateEntity);
    Hooks::SignalOutputPin->AddDetour(this, &GlacierLink::RecOutPin);
    Hooks::SignalInputPin->AddDetour(this, &GlacierLink::RecInPin);
    GL::InstallAiProbe();
    InstallSkipHook(); InstallContractProbe(); InstallPlanningCapture();
    Hooks::ZLevelManager_StartGame->AddDetour(this, &GlacierLink::OnStartGame);
    Hooks::ZHM5ItemWeapon_FireProjectiles->AddDetour(this, &GlacierLink::OnFireProjectiles);
    Hooks::ZActor_YouGotHit->AddDetour(this, &GlacierLink::OnActorYouGotHit);
    if (Hooks::ZInputAction_Analog) Hooks::ZInputAction_Analog->AddDetour(this, &GlacierLink::OnInputAnalog);
    GL::InstallHudSync(); GL::InstallImpactAudio(); GL::InstallNpcVoice(); GL::InstallSequenceSync(IniSetting("coop_shared_clock", "1") != "0"); GL::InstallSceneShare(); GL::InstallGhostFall(); GL::InstallWeaponReplay(); GL::ItemSyncInit(); GL::InstallPickupGuard(); GL::InstallLoadout(); GL::InstallFuses(); GL::InstallAiWake();
    GL::Ghost().Init();
    GL::Parity().Init();
    GL::InstallStorySync();
    GL::Events().Init();
    GL::InstallSharedWorld(IniSetting("coop_shared_dice", "1") != "0", IniSetting("coop_shared_zones", "1") != "0");
    GL::Maps().Init();
    FileLog("GlacierLink init launcher=%s packet=v%u", GL_LAUNCHER, (unsigned)GL::kVersion);
    auto s_Join = GetSetting("GlacierLink", "join", "127.0.0.1:27777");
    strncpy_s(m_JoinTarget, s_Join.c_str(), _TRUNCATE);
    auto s_Port = GetSetting("GlacierLink", "port", "27777");
    strncpy_s(m_HostPort, s_Port.c_str(), _TRUNCATE);
    const std::string s_AllMapsV = IniSetting("ghost_all_maps", "1"), s_SpawnV = IniSetting("ghost_spawn", "mission");
    const std::string s_DownedV = IniSetting("coop_downed", "1"), s_OffsetV = IniSetting("coop_spawn_offset", "1.0");
    FileLog("settings: ghost_all_maps=%s ghost_spawn=%s coop_downed=%s coop_spawn_offset=%s",
            s_AllMapsV.c_str(), s_SpawnV.c_str(), s_DownedV.c_str(), s_OffsetV.c_str());
    const bool s_AllMaps = s_AllMapsV != "0", s_MissionSpawn = s_SpawnV != "ghost";
    GL::ConfigureGhostMaps(s_AllMaps, s_MissionSpawn);
    if (s_MissionSpawn) GL::InstallMissionSpawnPatch();
    if (s_DownedV != "0") GL::InstallDownedHooks();
    GL::RestartKeepInstall([this] {
        if (!m_Transport) return;
        SendPacket(PacketType::LevelRestart, nullptr, 0, true); m_Link.Flush(NowUs(), [this](const void* d, size_t n) { m_Transport->Send(d, n, false); });
    }, [this](void* p) { return CompleteLevelRequest(*(SSceneInitParameters*)p); });
    m_SpawnOffsetM = (float)atof(s_OffsetV.c_str());
    m_LoadHoldInline = IniSetting("coop_load_hold", "replay") == "inline";
    FileLog("settings: coop_load_hold=%s", m_LoadHoldInline ? "inline" : "replay");
    m_AiWakeFix = IniSetting("coop_ai_wake", "1") != "0";
    if (IniSetting("coop_walk_wait", "1") != "0") GL::InstallWalkWait();
    if (IniSetting("coop_ai_hold", "0") == "1") GL::InstallAiHold(); else FileLog("settings: NPC start hold off (coop_ai_hold=1 turns it on)");
    m_ItemSyncOn = IniSetting("coop_item_sync", "1") != "0";
    m_NpcSyncOn = IniSetting("coop_npc_sync", "1") != "0";
    { const int n = atoi(IniSetting("coop_npc_shown", "500").c_str()); GL::NpcSyncSetShown(n); FileLog("settings: coop_npc_shown=%d (how many NPCs that live in the other game are shown here at once, 0 = off)", n); }
    GL::AiWakeSetStopOrders(IniSetting("coop_ai_stop_orders", "0") == "1");
    m_ReviveFreeLook = IniSetting("coop_downed_look", "1") != "0";
    m_WeaponReplayOn = IniSetting("coop_weapon_replay", "1") != "0";
    m_CrowdOn = IniSetting("coop_crowd", "1") != "0"; if (m_CrowdOn) GL::InstallCrowdSync(); else FileLog("settings: coop_crowd=0: people of the crowd die only in the game that killed them");
    m_BreakablesOn = IniSetting("coop_breakables", "1") != "0";
    FileLog("settings: coop_breakables=%d (0: windows, bottles and glass break only in the game that hit them)", (int)m_BreakablesOn);
    GL::Ghost().m_AutoCloseSync = IniSetting("coop_door_autoclose", "1") != "0";
    GL::Ghost().m_SharedExit = IniSetting("coop_shared_exit", "1") != "0";
    GL::Ghost().m_ExitBoth = IniSetting("coop_exit_both", "1") != "0"; GL::Ghost().m_FullUse = IniSetting("coop_full_use", "1") != "0"; GL::Ghost().InstallUseGate();
    FileLog("settings: coop_shared_exit=%d (1: when one player completes an exit, the other game takes the same exit, so both missions end together)", (int)GL::Ghost().m_SharedExit);
    if (IniSetting("test_drive", "0") == "1") { char n[8] = {}; const DWORD k = GetEnvironmentVariableA("GLACIERLINK_TEST_COPY", n, sizeof n); GL::TestDriveInstall(k && k < sizeof n ? atoi(n) : GL::LocalGhost::InstanceIndex()); }
    g_TestRunSec = atoi(IniSetting("test_run_seconds", "0").c_str());
    g_TestRunQuit = IniSetting("test_run_quit", "1") != "0";
    if (g_TestRunSec > 0) FileLog("[GL-TEST] test run ON: %d s after the mission is loaded, write the pin CSV%s", g_TestRunSec, g_TestRunQuit ? ", then close the game" : "");
    FileLog("settings: coop_ai_wake=%d coop_item_sync=%d coop_weapon_replay=%d coop_door_autoclose=%d", (int)m_AiWakeFix, (int)m_ItemSyncOn,
            (int)m_WeaponReplayOn, (int)GL::Ghost().m_AutoCloseSync);
}

std::string GlacierLink::IniSetting(const char* key, const char* def) {
    char path[MAX_PATH] = {}; HMODULE me = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&FileLog, &me);
    GetModuleFileNameA(me, path, MAX_PATH);
    std::string ini(path); ini = ini.substr(0, ini.find_last_of("\\/") + 1) + "glacierlink.ini";
    char v[128] = {};
    GetPrivateProfileStringA("glacierlink", key, "\x01", v, sizeof(v), ini.c_str());
    if (v[0] != '\x01') return v;
    auto s = GetSetting("GlacierLink", ZString::AllocateFromCStr(key), ZString::AllocateFromCStr(def));
    return s.c_str() ? s.c_str() : def;
}

void GlacierLink::OnEngineInitialized() {
    if (!g_SupportedGame) return;
    GL::InstallHeroGate(IniSetting("coop_own_body", "1") != "0");
    const ZMemberDelegate<GlacierLink, void(const SGameUpdateEvent&)> s_Delegate(this, &GlacierLink::OnFrameUpdate);
    Globals::GameLoopManager->RegisterFrameUpdate(s_Delegate, 1, EUpdateMode::eUpdateAlways);
    m_Initialized = true;
}

uint64_t GlacierLink::NowUs() {
    static LARGE_INTEGER s_Freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    LARGE_INTEGER c; QueryPerformanceCounter(&c);
    return (uint64_t)(c.QuadPart * 1000000.0 / s_Freq.QuadPart);
}

bool GlacierLink::LocalLoaded() const {
    if (!CurrentSceneHash()) return false;
    if (!Globals::Hitman5Module || !Globals::Hitman5Module->m_pEntitySceneContext ||
        !Globals::Hitman5Module->m_pEntitySceneContext->m_pScene) return false;
    if (Globals::Hitman5Module->m_pEntitySceneContext->GetLoadingStage() != ESceneLoadingStage::eLoading_ScenePlaying) return false;
    if (!Globals::ActorManager) return false;
    auto s_H = SDK()->GetLocalPlayer();
    return s_H && s_H.m_pInterfaceRef && s_H.m_entityRef;
}

bool IsFrontendScene(const std::string& s);
static void DumpContractContext(const char* why);
static void StartPinRecording(const char* tag, uint64_t now);
static void FinishPinRecording(const char* why);
static void TickPinRecording(uint64_t now);
static void TickTestRun(uint64_t now, uint64_t readySinceUs, bool inMission, const std::string& scene) {
    if (g_TestRunSec <= 0 || !inMission || !readySinceUs || g_TestRunDoneFor == readySinceUs) return;
    if (now - readySinceUs < (uint64_t)g_TestRunSec * 1000000ull) return;
    g_TestRunDoneFor = readySinceUs;
    FinishPinRecording("test run");
    FileLog("[GL-TEST] test run complete: %d s in '%s'%s", g_TestRunSec, scene.c_str(), g_TestRunQuit ? " -> closing the game" : "");
    if (!g_TestRunQuit) return;
    FileLogFlush(2000);
    TerminateProcess(GetCurrentProcess(), 0);
}
void GlacierLink::UpdateHandshake(uint64_t now) {
    const bool s_Connected = m_Transport && m_Transport->State() == LinkState::Connected;
    const bool s_Loaded = LocalLoaded();
    if (!s_Loaded) m_LocalReadySinceUs = 0;
    else if (!m_LocalReadySinceUs) {
        m_LocalReadySinceUs = now;
        if (!IsFrontendScene(m_LastScene)) {
            DumpContractContext(m_GhostLite ? "co-op mission" : "solo mission");
            StartPinRecording(m_GhostLite ? "coop" : "solo", now);
        }
        if (GhostTrace::Enabled()) {
            auto s_H = SDK()->GetLocalPlayer(); float x = 0, y = 0, z = 0;
            uint64_t hid = 0; if (s_H) GtSehEntityInfo(&s_H.m_entityRef, &hid, &x, &y, &z);
            GhostTrace::Event("Spawn local hitman=%p scene=0x%llx pos=(%.2f,%.2f,%.2f) host=%d", (void*)s_H.m_pInterfaceRef, (unsigned long long)CurrentSceneHash(), x, y, z, m_Transport ? (int)m_Transport->IsHost() : -1);
            GhostTrace::OpenWindow(10000, "spawn"); GtDumpActors("spawn");
        }
    }
    m_IntroActive = s_Loaded ? ActiveSkippables() : 0;
    const bool s_IntroGate = m_IntroActive > 0 && (!m_SceneLoadStartUs || now - m_SceneLoadStartUs < 180000000);
    if (s_IntroGate != m_IntroGateLogged) { FileLog("handshake: intro cutscene %s (skippables=%d)", s_IntroGate ? "PLAYING -> not ready" : "done", m_IntroActive); m_IntroGateLogged = s_IntroGate; }
    const bool s_LocalReady = s_Loaded && !s_IntroGate && now - m_LocalReadySinceUs > 250000;
    const uint64_t s_Scene = CurrentSceneHash();
    if (s_Connected && (now - m_LastSceneTxUs > 500000 || s_LocalReady != m_LastTxReady)) {
        m_LastTxReady = s_LocalReady;
        m_LastSceneTxUs = now;
        SceneStatePayload p{ s_Scene, (uint8_t)s_LocalReady, {}, GL::RestartRun() };
        SendPacket(PacketType::SceneState, &p, sizeof(p), false);
    }
    const bool s_PeerFresh = now - m_PeerSceneRxUs < 3000000;
    const char* s_Gate = MissionGate();
    { static const char* s_LastGate = "init"; if (s_Gate != s_LastGate) { FileLog("[GL] mission gate: %s", s_Gate ? s_Gate : "OPEN (mission scene, hero present)"); s_LastGate = s_Gate; } }
    const bool s_Ready = s_Connected && s_LocalReady && s_PeerFresh && m_PeerLoaded && m_PeerSceneHash == s_Scene && s_Scene && m_PeerRun == GL::RestartRun() && !s_Gate;
    if (s_Ready != m_SyncReady) {
        FileLog("handshake: sync %s (local loaded=%d scene=%016llx, peer loaded=%d scene=%016llx fresh=%d)",
                s_Ready ? "READY" : "STOPPED", (int)s_LocalReady, (unsigned long long)s_Scene,
                (int)m_PeerLoaded, (unsigned long long)m_PeerSceneHash, (int)s_PeerFresh);
        m_SyncReady = s_Ready;
        if (s_Ready) m_SceneMismatchLogged = false;
        else { std::lock_guard l(m_Mutex); m_SnapshotCount = 0; }
    }
    TickLeave(now, s_Loaded && !s_Gate, s_Connected, s_Scene);
}

static uint8_t* MenuOfSeh(int kind, bool open) {
    __try {
        uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr); uint8_t* m = *(uint8_t**)(base + 0x3166eb0_rva); if (!m) return nullptr;
        const uint64_t n = *(uint64_t*)(m + 0x28); const bool local = (n >> 62) & 1;
        uint8_t** a = local ? (uint8_t**)(m + 0x18) : *(uint8_t***)(m + 0x18); uint8_t** e = local ? a + (n & 0xff) * 2 : *(uint8_t***)(m + 0x20);
        for (; a < e; a += 2) {
            uint8_t* c = a[1]; if (!c || *(int*)(c + 0x54) != kind) continue;
            if (open && !c[0x18]) ((uint64_t(*)(void*, int, char))(base + 0x9f47a0_rva))(m, kind, 0);
            return *(uint8_t**)(c + 0x48);
        }
        return nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
static const char* ExitToMenuSeh(int attempt) {
    __try {
        uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr); uint8_t* m = *(uint8_t**)(base + 0x3166eb0_rva);
        if (!m) return "no menu system"; if (!m[0x40]) return "the game is not in a level";
        if (attempt == 1) { if (!MenuOfSeh(2, false)) return "the menu is not there"; ((void(*)())(base + 0x9f4230_rva))(); return "asked for"; }
        uint8_t* c = MenuOfSeh(attempt == 2 ? 1 : 2, true); if (!c) return "the menu could not be opened";
        ((void(*)(void*, char, char))(base + 0xa7e4d0_rva))(c, 0, 0); return "asked for with the menu open";
    } __except (EXCEPTION_EXECUTE_HANDLER) { return "FAULT"; }
}
void GlacierLink::TickLeave(uint64_t now, bool here, bool connected, uint64_t scene) {
    const bool level = here && m_RealMissionCoop && !m_LastScene.empty() && !IsFrontendScene(m_LastScene);
    if (m_SyncReady) m_PeerBye = false;
    const GL::Leave::In in{ level, !m_LastScene.empty() && IsFrontendScene(m_LastScene), level && m_SyncReady, connected, connected && now - m_PeerSceneRxUs < 3000000, m_PeerBye, GL::Events().Finished(), scene, m_PeerSceneHash, m_PeerSceneRxUs };
    const GL::Leave::Why was = m_Leave.why; const int go = m_Leave.Step(now, in);
    if (m_Leave.why != was) FileLog("[GL-LEFT] %s", m_Leave.why == GL::Leave::Why::Left ? "the other player left the level: back to the main menu" : m_Leave.why == GL::Leave::Why::Lost ? "the connection to the other player is gone: back to the main menu" : in.menu ? "back in the main menu" : "the other player is here again");
    if (go) FileLog("[GL-LEFT] main menu, try %d: %s", go, ExitToMenuSeh(go));
}

bool IsFrontendScene(const std::string& s);
static bool FrontendRaw(const char* c, size_t n) { return IsFrontendScene(std::string(c ? c : "", c ? n : 0)); }
static const char* MissionGate() {
    __try {
        if (!Globals::Hitman5Module || !Globals::Hitman5Module->m_pEntitySceneContext) return "no scene context";
        const ZString& r = Globals::Hitman5Module->m_pEntitySceneContext->m_SceneInitParameters.m_SceneResource;
        if (FrontendRaw(r.c_str(), r.size())) return "frontend/menu/boot scene";
        auto h = SDK()->GetLocalPlayer();
        if (!h || !h.m_entityRef || !h.m_pInterfaceRef) return "no local hero";
        if (!Globals::ActorManager) return "no actor manager";
        return nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return "SEH reading scene/hero"; }
}
uint64_t GlacierLink::CurrentSceneHash() const {
    if (!Globals::Hitman5Module || !Globals::Hitman5Module->m_pEntitySceneContext) return 0;
    const ZString& s_Res = Globals::Hitman5Module->m_pEntitySceneContext->m_SceneInitParameters.m_SceneResource;
    return Fnv1a64Lower(s_Res.c_str(), s_Res.size());
}

const char* PacketName(PacketType t) {
    switch (t) {
    case PacketType::Hello: return "Hello"; case PacketType::Transform: return "Transform"; case PacketType::Ping: return "Ping"; case PacketType::Pong: return "Pong";
    case PacketType::Bye: return "Bye"; case PacketType::SceneState: return "SceneState"; case PacketType::LevelRestart: return "LevelRestart";
    case PacketType::SceneLoad: return "SceneLoad"; case PacketType::CutsceneSkip: return "CutsceneSkip";
    case PacketType::DoorPin: return "DoorPin"; case PacketType::DoorStates: return "DoorStates"; case PacketType::Sequences: return "Sequences"; case PacketType::MissionPin: return "MissionPin"; case PacketType::Objective: return "Objective"; case PacketType::MissionEvent: return "MissionEvent"; case PacketType::StoryState: return "StoryState"; case PacketType::MissionEnd: return "MissionEnd"; case PacketType::Score: return "Score";
    case PacketType::GhostShot: return "GhostShot"; case PacketType::ItemTaken: return "ItemTaken"; case PacketType::ItemClaim: return "ItemClaim"; case PacketType::ItemPlaced: return "ItemPlaced";
    case PacketType::NpcClaim: return "NpcClaim"; case PacketType::NpcVoice: return "NpcVoice"; case PacketType::CrowdDeath: return "CrowdDeath"; case PacketType::ItemClang: return "ItemClang"; case PacketType::ItemStick: return "ItemStick"; case PacketType::ItemFuse: return "ItemFuse"; case PacketType::NpcShot: return "NpcShot"; case PacketType::NpcBones: return "NpcBones"; case PacketType::NpcSeen: return "NpcSeen"; case PacketType::LinkStats: return "LinkStats"; case PacketType::BreakImpact: return "BreakImpact"; case PacketType::NpcBrain: return "NpcBrain"; case PacketType::Revive: return "Revive"; case PacketType::NpcState: return "NpcState"; case PacketType::ItemImpact: return "ItemImpact"; case PacketType::NpcPose: return "NpcPose"; case PacketType::NpcContainer: return "NpcContainer"; case PacketType::NpcCloset: return "NpcCloset"; case PacketType::NpcSound: return "NpcSound"; case PacketType::NpcAct: return "NpcAct"; case PacketType::NpcOrder: return "NpcOrder"; case PacketType::NpcWalk: return "NpcWalk"; case PacketType::NpcAlert: return "NpcAlert"; case PacketType::NpcTension: return "NpcTension"; case PacketType::NpcDumpRoot: return "NpcDumpRoot"; case PacketType::NpcSeq: return "NpcSeq"; case PacketType::PlayerState: return "PlayerState";
    default: return "type?";
    }
}
static uint32_t s_TxN[256], s_RxN[256], s_SkipN[256];
static bool LogNth(uint32_t n) { return n <= 20 || n % 500 == 0; }
void RxSkip(PacketType t, const char* why) { const uint32_t n = ++s_SkipN[(uint8_t)t]; if (LogNth(n)) FileLog("[GL] rx skip %s: %s (n=%u)", PacketName(t), why, n); }
void GlacierLink::SendPacket(PacketType p_Type, const void* p_Payload, size_t p_Len, bool p_Reliable) {
    if (!m_Transport) { RxSkip(p_Type, "tx dropped: no transport"); return; }
    if (!GhostLiteAllowed(p_Type))
    { RxSkip(p_Type, "[GL-12B] tx blocked: not on the ghost-lite allow-list"); return; }
    { const uint32_t n = ++s_TxN[(uint8_t)p_Type]; if (LogNth(n)) FileLog("[GL] tx %s len=%zu rel=%d n=%u", PacketName(p_Type), p_Len, (int)p_Reliable, n); }
    if (p_Len > (p_Reliable ? Link::kMaxMessage : Link::kMaxLoose)) {
        FileLog("[GL-LINK] BUG: %s of %zu bytes is too long for %s message and was NOT sent", PacketName(p_Type), p_Len, p_Reliable ? "a" : "an unconfirmed"); return;
    }
    if (!m_Link.Send((uint8_t)p_Type, (uint8_t)GL::RestartRun(), Link::SceneTag(CurrentSceneHash()), p_Payload, p_Len, p_Reliable, PacketPriority(p_Type)))
        RxSkip(p_Type, "tx dropped: the link is closed");
}

void GlacierLink::LinkOpen() {
    LARGE_INTEGER c; QueryPerformanceCounter(&c); uint64_t x = (uint64_t)c.QuadPart ^ ((uint64_t)GetCurrentProcessId() << 32) ^ GetTickCount64() * 0x9E3779B97F4A7C15ull; x ^= x >> 31; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 29;
    m_Link.Open((uint32_t)x | 1u, kMagic, kVersion); m_Held.clear(); m_LinkLast = {}; m_LinkStatsTxUs = m_LinkLogUs = NowUs();
    { std::lock_guard l(m_Mutex); m_PeerCounts.clear(); }
    FileLog("[GL-LINK] open, conversation %08x", (uint32_t)x | 1u);
}

void GlacierLink::DeliverHeld() {
    if (!m_SyncReady || m_Held.empty()) return;
    std::deque<HeldMessage> q; q.swap(m_Held); FileLog("[GL-LINK] %zu events that came before this game was ready are handled now", q.size());
    for (const HeldMessage& h : q) HandleMessage({ h.Type, true, h.Run, h.Scene, h.Seq, h.TimeUs, h.Body.data(), h.Body.size() });
}

void GlacierLink::LinkTick(uint64_t now) {
    if (m_Link.TakePeerRestarted()) {
        FileLog("[GL-LINK] the other game was started again: new conversation"); m_Held.clear(); m_PeerSceneRxUs = 0; m_PeerLoaded = false;
        std::lock_guard l(m_Mutex); m_SnapshotCount = 0; m_PeerCounts.clear();
    }
    if (m_Transport->State() == LinkState::Connected && now - m_LinkStatsTxUs > 10000000) {
        m_LinkStatsTxUs = now; std::vector<LinkStatsEntry> e;
        for (int t = 0; t < 256; ++t) if (const Link::Count c = m_Link.Of((uint8_t)t); c.Tx || c.Rx) e.push_back({ (uint8_t)t, c.Tx, c.Rx, c.TxRel });
        SendPacket(PacketType::LinkStats, e.data(), e.size() * sizeof(LinkStatsEntry), true);
    }
    m_Link.Flush(now, [this](const void* d, size_t n) { m_Transport->Send(d, n, false); });
    if (now - m_LinkLogUs < 30000000) return;
    const float secs = (now - m_LinkLogUs) / 1e6f; m_LinkLogUs = now; const Link::Totals t = m_Link.Total(), o = m_LinkLast; m_LinkLast = t;
    std::string line; std::vector<LinkStatsEntry> peer; { std::lock_guard l(m_Mutex); peer = m_PeerCounts; m_KbOut = (t.BytesOut - o.BytesOut) / secs / 1024.f; m_KbIn = (t.BytesIn - o.BytesIn) / secs / 1024.f; }
    for (int k = 0; k < 256; ++k) {
        const Link::Count c = m_Link.Of((uint8_t)k); if (!c.Tx && !c.Rx) continue;
        uint32_t ptx = 0, prx = 0; for (const LinkStatsEntry& e : peer) if (e.Type == k) { ptx = e.Tx; prx = e.Rx; }
        char b[128]; snprintf(b, sizeof b, " | %s %u>%u %u<%u", PacketName((PacketType)k), c.Tx, prx, c.Rx, ptx); line += b;
    }
    FileLog("[GL-LINK] %.0f s: ping %.1f ms, out %.1f KB/s in %u datagrams, in %.1f KB/s; lost on the way here %u, sent again %u, repeats ignored %u, given up %u, unconfirmed %zu (oldest %.1f s)", secs, m_PingMs,
            (t.BytesOut - o.BytesOut) / secs / 1024.f, t.DatagramsOut - o.DatagramsOut, (t.BytesIn - o.BytesIn) / secs / 1024.f, t.Lost - o.Lost, t.Resent - o.Resent, t.Duplicates + t.Repeated - o.Duplicates - o.Repeated,
            t.Dropped - o.Dropped, m_Link.Waiting(), m_Link.OldestWaitUs(now) / 1e6f);
    for (size_t at = 0; at < line.size(); at += 700) FileLog("[GL-LINK] since the link opened (sent>arrived there, arrived here<sent there)%s", line.substr(at, 700).c_str());
}

void GlacierLink::HandleMessage(const Link::In& m) {
    const PacketType s_Type = (PacketType)m.Type; const uint8_t* s_Body = m.Body; const size_t s_BodyLen = m.Len;
    if (!GhostLiteAllowed(s_Type)) { RxSkip(s_Type, "[GL-12B] rx blocked: not on the ghost-lite allow-list"); return; }
    if (SceneBound(s_Type)) {
        if (m.Scene != Link::SceneTag(CurrentSceneHash())) { RxSkip(s_Type, "belongs to another scene"); return; }
        if (m.Run != (uint8_t)GL::RestartRun()) { RxSkip(s_Type, "belongs to another run of this mission"); return; }
        if (m.Reliable && !m_SyncReady) {
            if (m_Held.size() < 8192) m_Held.push_back({ m.Type, m.Run, m.Scene, m.Seq, m.TimeUs, std::vector<uint8_t>(m.Body, m.Body + m.Len) });
            else RxSkip(s_Type, "too many events while this game was not ready");
            return;
        }
    }
    { const uint32_t n = ++s_RxN[m.Type]; if (LogNth(n)) FileLog("[GL] rx %s len=%zu seq=%u n=%u", PacketName(s_Type), s_BodyLen, m.Seq, n); }

    switch (s_Type) {
    case PacketType::DoorPin: case PacketType::DoorStates:
        if (!m_SyncReady) { RxSkip(s_Type, "sync not ready"); break; }
        GL::Ghost().OnPacket(s_Type, s_Body, s_BodyLen); break;
    case PacketType::Sequences: GL::SequenceOnPacket(s_Body, s_BodyLen); break;
    case PacketType::LinkStats: {
        std::vector<LinkStatsEntry> e(s_BodyLen / sizeof(LinkStatsEntry)); if (!e.empty()) std::memcpy(e.data(), s_Body, e.size() * sizeof(LinkStatsEntry));
        for (const LinkStatsEntry& x : e) if (const uint32_t got = m_Link.Of(x.Type).RxRel; got < x.TxRel && x.Type != (uint8_t)PacketType::LinkStats)
            FileLog("[GL-LINK] LOST EVENTS: the other game sent %u reliable %s, %u arrived here", x.TxRel, PacketName((PacketType)x.Type), got);
        std::lock_guard l(m_Mutex); m_PeerCounts = std::move(e); break;
    }
    case PacketType::GhostShot: GL::WeaponReplayOnPacket(s_Body, s_BodyLen); break;
    case PacketType::ItemTaken: GL::ItemSyncOnTaken(s_Body, s_BodyLen); break;
    case PacketType::ItemClaim: GL::ItemSyncOnClaim(s_Body, s_BodyLen); break;
    case PacketType::ItemPlaced: GL::ItemSyncOnPlaced(s_Body, s_BodyLen); break;
    case PacketType::Revive:
        if (GL::LocalDowned()) { FileLog("[GL-DN] rx Revive from peer -> reviving"); GL::DownedRequestRevive(); }
        else FileLog("[GL-DN] rx Revive ignored: local hero is not down");
        break;
    case PacketType::NpcState: GL::NpcSyncOnPacket(s_Body, s_BodyLen); break;
    case PacketType::ItemImpact: GL::ItemSyncOnImpact(s_Body, s_BodyLen); break;
    case PacketType::ItemStick: GL::ItemSyncOnStick(s_Body, s_BodyLen); break;
    case PacketType::ItemFuse: GL::ItemSyncOnFuse(s_Body, s_BodyLen); break;
    case PacketType::NpcPose: GL::NpcSyncOnPose(s_Body, s_BodyLen); break;
    case PacketType::NpcContainer: GL::NpcSyncOnContainer(s_Body, s_BodyLen); break;
    case PacketType::NpcCloset: GL::NpcSyncOnCloset(s_Body, s_BodyLen); break;
    case PacketType::NpcSound: GL::NpcSyncOnSound(s_Body, s_BodyLen); break;
    case PacketType::NpcAct: GL::NpcSyncOnAct(s_Body, s_BodyLen); break;
    case PacketType::NpcSeq: GL::NpcSyncOnSeq(s_Body, s_BodyLen); break;
    case PacketType::NpcOrder: GL::NpcSyncOnOrder(s_Body, s_BodyLen); break;
    case PacketType::NpcWalk: GL::NpcSyncOnWalk(s_Body, s_BodyLen); break;
    case PacketType::NpcAlert: GL::NpcSyncOnAlert(s_Body, s_BodyLen); break;
    case PacketType::NpcTension: GL::NpcSyncOnTension(s_Body, s_BodyLen); break;
    case PacketType::NpcDumpRoot: GL::NpcSyncOnDumpRoot(s_Body, s_BodyLen); break;
    case PacketType::NpcClaim: GL::NpcSyncOnClaim(s_Body, s_BodyLen); break;
    case PacketType::NpcVoice: GL::NpcVoiceOnPacket(s_Body, s_BodyLen); break;
    case PacketType::NpcShot: GL::NpcSyncOnShot(s_Body, s_BodyLen); break;
    case PacketType::NpcBones: GL::NpcPoseOnPacket(s_Body, s_BodyLen); break;
    case PacketType::NpcSeen: GL::NpcPoseOnSeen(s_Body, s_BodyLen); break;
    case PacketType::NpcBrain: GL::NpcBrainOnPacket(s_Body, s_BodyLen); break;
    case PacketType::BreakImpact: GL::BreakablesOnPacket(s_Body, s_BodyLen); break;
    case PacketType::CrowdDeath: GL::CrowdOnPacket(s_Body, s_BodyLen); break;
    case PacketType::ItemClang: GL::ImpactAudioOnPacket(s_Body, s_BodyLen); break;
    case PacketType::PlayerState:
        if (s_BodyLen >= sizeof(PlayerStatePayload)) {
            PlayerStatePayload p; std::memcpy(&p, s_Body, sizeof(p));
            const bool d = p.Downed != 0;
            if (d != m_PeerDowned) FileLog("[GL-DN] peer is %s (seq %u)", d ? "DOWN" : "up", p.Seq);
            m_PeerDowned = d; GL::NpcSyncPeerDowned(d); GL::GhostFallPeerDown(d);
        }
        break;
    case PacketType::CutsceneSkip:
        if (m_Transport && !SkipLeader() && s_BodyLen >= sizeof(CutsceneSkipPayload)) {
            CutsceneSkipPayload p; std::memcpy(&p, s_Body, sizeof(p));
            if (p.Seq != m_SkipSeqRx) {
                m_SkipSeqRx = p.Seq; ++m_SkipsRx;
                m_PendingSkipUntilUs = NowUs() + 30000000; m_PendingSkipScene = p.SceneHash;
                FileLog("skip: host skipped cutscene (seq %u) -> replay pending (30 s window)", p.Seq);
            }
        }
        break;
    case PacketType::Hello:
        { std::lock_guard l(m_Mutex); m_SnapshotCount = 0; }
        m_LobbyFirstMsg = true;
        SendPacket(PacketType::Ping, nullptr, 0, false);
        break;
    case PacketType::Ping: {
        PingPayload s_P{ m.TimeUs };
        SendPacket(PacketType::Pong, &s_P, sizeof(s_P), false);
        break;
    }
    case PacketType::Pong:
        if (s_BodyLen >= sizeof(PingPayload)) {
            PingPayload s_P; std::memcpy(&s_P, s_Body, sizeof(s_P));
            std::lock_guard l(m_Mutex);
            const float s_Rtt = (NowUs() - s_P.EchoTimestampUs) / 1000.f;
            m_PingMs = m_PingMs < 0 ? s_Rtt : m_PingMs * 0.8f + s_Rtt * 0.2f; m_Link.SetRtt((uint64_t)(m_PingMs * 1000.f)); GL::NpcVoicePing(m_PingMs); GL::NpcPosePing(s_Rtt);
        }
        break;
    case PacketType::SceneState:
        if (s_BodyLen >= sizeof(SceneStatePayload)) {
            SceneStatePayload p; std::memcpy(&p, s_Body, sizeof(p));
            if (p.SceneHash != m_PeerSceneHash || (p.Loaded != 0) != m_PeerLoaded)
                FileLog("handshake: peer scene %016llx loaded=%d", (unsigned long long)p.SceneHash, (int)p.Loaded);
            m_PeerSceneHash = p.SceneHash; m_PeerLoaded = p.Loaded != 0; m_PeerSceneRxUs = NowUs(); m_PeerRun = p.Run; if (p.SceneHash) GL::RestartPeerRun(p.Run);
        }
        break;
    case PacketType::SceneLoad:
        if (m_Transport && !m_Transport->IsHost() && s_BodyLen >= sizeof(LevelSyncHdr) + 3) {
            LevelSyncHdr hdr; std::memcpy(&hdr, s_Body, sizeof(hdr));
            hdr.ContractId[sizeof(hdr.ContractId) - 1] = 0; hdr.LocationId[sizeof(hdr.LocationId) - 1] = 0;
            const uint8_t* s_B = s_Body + sizeof(hdr); const size_t s_BL = s_BodyLen - sizeof(hdr);
            const uint8_t n = s_B[0]; const bool sg = s_B[1] != 0;
            std::vector<std::string> f; const char* p = (const char*)s_B + 2; const char* e = (const char*)s_B + s_BL;
            while (p < e && f.size() < 3u + n) { const char* z = (const char*)memchr(p, 0, e - p); if (!z) break; f.emplace_back(p, z); p = z + 1; }
            if (f.size() >= 3) {
                if (!m_LobbyHave || hdr.LoadSeq != m_LobbySeq) {
                    FileLog("lobby: host load #%u scene '%s' code='%s' type='%s' bricks=%u contract='%s' location='%s' ctx=%d",
                            hdr.LoadSeq, f[0].c_str(), f[2].c_str(), f[1].c_str(), (unsigned)(f.size() - 3), hdr.ContractId, hdr.LocationId, (int)hdr.HaveCtx);
                    m_LobbyLoadRequested = false;
                }
                m_LobbySeq = hdr.LoadSeq; m_LobbyCtx = hdr;
                m_LobbyScene = f[0]; m_LobbyType = f[1]; m_LobbyCode = f[2];
                m_LobbyBricks.assign(f.begin() + 3, f.end()); m_LobbyStartGame = sg; m_LobbyHave = true;
            }
        }
        break;
    case PacketType::Transform:
        if (!m_SyncReady) { RxSkip(s_Type, "sync not ready"); break; }
        if (s_BodyLen >= sizeof(TransformPayload)) {
            std::lock_guard l(m_Mutex);
            if (m_SnapshotCount > 0 && (int32_t)(m.Seq - m_Last.Seq) <= 0) break;
            m_Prev = m_Last;
            m_Last.RecvUs = NowUs(); m_Last.Seq = m.Seq;
            std::memcpy(&m_Last.T, s_Body, sizeof(TransformPayload));
            ++m_SnapshotCount;
            ++m_TransformsRx;
        }
        break;
    case PacketType::LevelRestart:
        if (m.Scene != Link::SceneTag(CurrentSceneHash()) || m.Run != (uint8_t)GL::RestartRun()) { RxSkip(s_Type, "belongs to another level or run"); break; }
        GL::RestartKeepFollow("the other player restarted it"); break;
    case PacketType::Bye: {
        FileLog("peer Bye"); m_PeerBye = true;
        std::lock_guard l(m_Mutex); m_SnapshotCount = 0;
        break;
    }
    case PacketType::MissionPin:
        if (!m_SyncReady) { RxSkip(s_Type, "sync not ready"); break; }
        GL::Parity().OnPacket(s_Type, s_Body, s_BodyLen);
        break;
    case PacketType::StoryState: GL::StoryOnPacket(s_Body, s_BodyLen); break;
    case PacketType::Objective: case PacketType::MissionEvent: case PacketType::MissionEnd: case PacketType::Score:
        GL::Events().OnPacket(s_Type, s_Body, s_BodyLen);
        break;
    default:
        break;
    }
}

static bool GfMatOk(const float* m) {
    for (int k = 0; k < 16; k++) if (!(m[k] == m[k]) || m[k] > 1e6f || m[k] < -1e6f) return false;
    for (int r = 0; r < 3; r++) { const float l = m[r*4]*m[r*4] + m[r*4+1]*m[r*4+1] + m[r*4+2]*m[r*4+2]; if (l < 0.8f || l > 1.2f) return false; }
    return !(m[12] == 0.f && m[13] == 0.f && m[14] == 0.f);
}
static void DescribeGhostCharacter(uint64_t arg) {
    __try {
        const uint64_t base = (uint64_t)GetModuleHandleA(nullptr);
        uint64_t w[2] = {}; if (!GhostTrace::GhostCharacter(&w[0], &w[1]) || !w[0]) { FileLog("[GL-12A] ghost character pair not captured (%p)", (void*)arg); return; }
        ZEntityRef r((ZEntityType**)w[0]); std::string all; uint64_t key = 0;
        if (const auto* impl = r.GetEntity()) if (const ZEntityType* t = impl->GetType()) if (t->m_pInterfaceData)
            for (const SInterfaceData& d : *t->m_pInterfaceData) { if (!d.m_Type) continue; const IType* ti = d.m_Type->GetTypeInfo(); if (ti && ti->pszTypeName) { all += ti->pszTypeName; all += ' '; } }
        key = GL::EntityKey(r);
        uint64_t vt = 0; if (w[1]) GhostTrace::SafeReadPub(&vt, (void*)w[1], 8);
        FileLog("[GL-12A] ghost character entity %p key=%016llx linked-entity ghost %p vtable exe+0x%llX; interfaces: %s", (void*)w[0], (unsigned long long)key, (void*)w[1], (unsigned long long)(vt ? vt - base : 0), all.c_str());
        ZEntityRef p = r.GetLogicalParent();
        for (int i = 0; p && i < 4; ++i, p = p.GetLogicalParent()) {
            std::string pa; if (const auto* impl = p.GetEntity()) if (const ZEntityType* t = impl->GetType()) if (t->m_pInterfaceData)
                for (const SInterfaceData& d : *t->m_pInterfaceData) { if (!d.m_Type) continue; const IType* ti = d.m_Type->GetTypeInfo(); if (ti && ti->pszTypeName) { pa += ti->pszTypeName; pa += ' '; } }
            FileLog("[GL-12A]   ghost character parent %d: %s", i + 1, pa.c_str());
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-12A] ghost character description faulted"); }
}
bool GlacierLink::MonitorGhostReplica() {
    static uint64_t s_LastWhyLog = 0; static const char* s_LastWhy = nullptr;
    auto why = [&](const char* w) { const uint64_t n = GetTickCount64(); if (w != s_LastWhy || n - s_LastWhyLog > 10000) { FileLog("[GL-12A] ghost replica idle: %s", w); s_LastWhy = w; s_LastWhyLog = n; } m_AvatarError = w; };
    if (!GhostTrace::CaptureActive()) { why("ghost replica capture hooks NOT installed (see GhostTrace install lines)"); return false; }
    if (const char* g = MissionGate()) { why(g); m_GfMatOk = false; return false; }
    if (!m_LocalReadySinceUs || NowUs() - m_LocalReadySinceUs < 3000000) { why("scene not fully loaded (3 s settle)"); return false; }
    uint8_t* dest = (uint8_t*)GhostTrace::GhostDest();
    const uint64_t lastTick = GhostTrace::GhostDestLastTick(), nowMs = GetTickCount64();
    if (!dest || !lastTick) { why("no opponent ghost replica yet (dest vf4 not called)"); return false; }
    if (nowMs - lastTick > 2500) {
        if (m_GfMatOk) FileLog("[GL-12A] opponent replica stream stopped %llu ms ago (player left / despawned)", (unsigned long long)(nowMs - lastTick));
        why("opponent replica stale (left?)"); m_GfMatOk = false; return false;
    }
    uint64_t asp = 0;
    if (GhostTrace::SafeReadPub(&asp, dest + 0x20, 8) != 8 || asp < 0x10000) { why("dest+0x20 aspect unreadable"); return false; }
    const uint64_t aspHook = (uint64_t)GhostTrace::GhostAspect();
    if (asp != m_GfAspect) { FileLog("[GL-12A] opponent aspect=%p (dest=%p, aspectUpdate hook saw %p%s)", (void*)asp, dest, (void*)aspHook, aspHook && aspHook != asp ? " MISMATCH" : ""); m_GfAspect = asp; }
    float m[16]; uint8_t dirty = 0;
    if (GhostTrace::SafeReadPub(m, (void*)(asp + 0x90), 64) != 64) { why("aspect+0x90 matrix unreadable"); return false; }
    GhostTrace::SafeReadPub(&dirty, (void*)(asp + 0xD0), 1);
    if (!GfMatOk(m)) {
        static uint64_t s_L = 0; if (nowMs - s_L > 3000) { s_L = nowMs; char h[300]; GhostTrace::HexDump(h, sizeof(h), m, 64); FileLog("[GL-12A] opponent matrix invalid [%s]", h); }
        why("opponent matrix invalid"); return false;
    }
    const uint64_t nUs = NowUs(); TransformPayload t{};
    t.Pos[0] = m[12]; t.Pos[1] = m[13]; t.Pos[2] = m[14];
    for (int k = 0; k < 3; k++) { t.XAxis[k] = m[k]; t.YAxis[k] = m[4+k]; t.ZAxis[k] = m[8+k]; }
    t.Yaw = atan2f(m[5], m[4]);
    if (m_GfMatOk && nUs > m_GfLastUs) {
        const float dt = (float)((nUs - m_GfLastUs) / 1e6);
        if (dt > 0.001f && dt < 0.5f) {
            const float vx = (m[12] - m_GfLastPos[0]) / dt, vy = (m[13] - m_GfLastPos[1]) / dt;
            const float sp = sqrtf(vx*vx + vy*vy);
            m_GfSpeed += (sp - m_GfSpeed) * 0.25f;
            t.MoveLocal[0] = (vx*m[0] + vy*m[1]); t.MoveLocal[1] = (vx*m[4] + vy*m[5]);
            float dy = t.Yaw - m_GfLastYaw; while (dy > 3.14159f) dy -= 6.28318f; while (dy < -3.14159f) dy += 6.28318f; t.YawRate = dy / dt;
        }
    }
    t.Speed = m_GfSpeed;
    m_GfLastPos[0] = m[12]; m_GfLastPos[1] = m[13]; m_GfLastPos[2] = m[14]; m_GfLastYaw = t.Yaw; m_GfLastUs = nUs;
    GL::NpcSyncNoteGhost(m_GfLastPos);
    if (!m_GfMatOk) FileLog("[GL-12A] first valid opponent matrix pos=(%.2f,%.2f,%.2f) yaw=%.2f dirty=%d", m[12], m[13], m[14], t.Yaw, (int)dirty);
    { static uint64_t s_ArgLogged = 0; uint64_t cr = 0; GhostTrace::GhostCharacter(&cr, nullptr);
      if (cr && cr != s_ArgLogged) { s_ArgLogged = cr; DescribeGhostCharacter(cr); } }
    m_GfMatOk = true;
    m_AvatarError.clear();
    static uint64_t s_Lp = 0; if (nowMs - s_Lp > 1000) { s_Lp = nowMs;
        FileLog("[GL-12A] follow pos=(%.2f,%.2f,%.2f) yaw=%.2f speed=%.2f local=(%.2f,%.2f) yawRate=%.2f dirty=%d destCalls=%llu",
                m[12], m[13], m[14], t.Yaw, t.Speed, t.MoveLocal[0], t.MoveLocal[1], t.YawRate, (int)dirty, (unsigned long long)GhostTrace::GhostDestCalls()); }
    return true;
}

static bool SpawnPos(void* typePP, float* out) {
    __try { ZEntityRef r((ZEntityType**)typePP); auto* sp = r.QueryInterface<ZSpatialEntity>(); if (!sp) return false;
            const SMatrix m = sp->GetObjectToWorldMatrix(); out[0] = m.Trans.x; out[1] = m.Trans.y; out[2] = m.Trans.z; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
static uint64_t SpawnEntId(void* typePP) {
    __try { ZEntityRef r((ZEntityType**)typePP); return (r && r->GetType()) ? r->GetType()->m_nEntityID : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
void GlacierLink::SpawnListTick(uint64_t now, const char* forceReason) {
    static uint64_t s_SeenCalls = 0, s_DumpedForReady = 0;
    void* th = nullptr; uint32_t chosen = 0; uint64_t tick = 0;
    const uint64_t calls = GhostTrace::SpawnSelectInfo(&th, &chosen, &tick);
    const bool picked = !forceReason && calls != s_SeenCalls;
    const bool readyEdge = !forceReason && m_LocalReadySinceUs && s_DumpedForReady != m_LocalReadySinceUs;
    if (!picked && !readyEdge && !forceReason) return;
    s_SeenCalls = calls; if (readyEdge) s_DumpedForReady = m_LocalReadySinceUs;
    const char* scene = m_LastScene.c_str();
    if (picked) FileLog("[GL-12B] infil: SPAWN CHOSEN id=%u (this=%p, pick #%llu) at %.2f s after LoadScene, sceneLoaded=%d, scene=%s",
                        chosen, th, (unsigned long long)calls, m_LoadSceneUs ? (now - m_LoadSceneUs) / 1e6 : -1.0, (int)(m_LocalReadySinceUs != 0), scene);
    const uint8_t* base = (const uint8_t*)GetModuleHandleA(nullptr);
    uint64_t flagq = 0, q0 = 0, q1 = 0;
    GhostTrace::SafeReadPub(&flagq, base + 0x31663d8_rva, 8); GhostTrace::SafeReadPub(&q0, base + 0x31663c8_rva, 8); GhostTrace::SafeReadPub(&q1, base + 0x31663d0_rva, 8);
    const uint8_t* b; size_t n;
    if (flagq & (1ull << 62)) { b = base + 0x31663c8_rva; n = flagq & 0xFF; } else { b = (const uint8_t*)q0; n = q1 > q0 ? (size_t)((q1 - q0) / 16) : 0; }
    uint64_t ent[2] = {}; GhostTrace::SafeReadPub(ent, base + 0x3166530_rva, 16);
    FileLog("[GL-12B] infil: spawn list (%s) %zu entries, reason=%s, flag=0x%llx, contract entrance=%016llx%016llx", (flagq & (1ull << 62)) ? "inline" : "heap", n,
            forceReason ? forceReason : picked ? "spawn pick" : "scene ready", (unsigned long long)flagq, (unsigned long long)ent[1], (unsigned long long)ent[0]);
    if (n > 64) { FileLog("[GL-12B] infil: count %zu looks wrong, dumping first 64", n); n = 64; }
    for (size_t k = 0; k < n; ++k) {
        uint64_t e[2] = {}; if (GhostTrace::SafeReadPub(e, b + k * 16, 16) != 16) { FileLog("[GL-12B] infil:  #%zu unreadable", k); break; }
        const uint8_t* hs = (const uint8_t*)e[1];
        uint32_t id = 0, player = 0; uint64_t sid[2] = {}; uint8_t def = 0, spawned = 0, picked81 = 0;
        GhostTrace::SafeReadPub(&id, hs + 0x64, 4); GhostTrace::SafeReadPub(&player, hs + 0x60, 4); GhostTrace::SafeReadPub(sid, hs + 0x28, 16);
        GhostTrace::SafeReadPub(&def, hs + 0x38, 1); GhostTrace::SafeReadPub(&spawned, hs + 0x80, 1); GhostTrace::SafeReadPub(&picked81, hs + 0x81, 1);
        float p[3] = {}; const bool hp = e[0] && SpawnPos((void*)e[0], p);
        FileLog("[GL-12B] infil:  #%zu set=%d player=%d m_sId=%016llx%016llx default=%u spawned=%u versusPick=%u entity=%016llx pos=%s(%.2f, %.2f, %.2f)%s%s", k, (int)id, (int)player,
                (unsigned long long)sid[1], (unsigned long long)sid[0], def, spawned, picked81, (unsigned long long)(e[0] ? SpawnEntId((void*)e[0]) : 0),
                hp ? "" : "unknown ", p[0], p[1], p[2], (picked && id == chosen) ? "  <== CHOSEN" : "", (sid[0] == ent[0] && sid[1] == ent[1]) ? "  <== ENTRANCE" : "");
    }
}
bool GlacierLink::GhostLiteAllowed(PacketType t) const {
    switch (t) { case PacketType::Hello: case PacketType::Ping: case PacketType::Pong: case PacketType::Bye: case PacketType::SceneState: case PacketType::LevelRestart:
                 case PacketType::DoorPin: case PacketType::DoorStates: case PacketType::Sequences: case PacketType::MissionPin: case PacketType::Objective: case PacketType::MissionEvent: case PacketType::StoryState: case PacketType::MissionEnd: case PacketType::Score:
                 case PacketType::CutsceneSkip: case PacketType::PlayerState: case PacketType::GhostShot: case PacketType::NpcBones: case PacketType::NpcSeen: case PacketType::LinkStats: case PacketType::BreakImpact: case PacketType::CrowdDeath: case PacketType::ItemClang:
                 case PacketType::ItemFuse: case PacketType::ItemTaken: case PacketType::ItemClaim: case PacketType::ItemPlaced: case PacketType::Revive: case PacketType::NpcState: case PacketType::ItemImpact: case PacketType::NpcPose: case PacketType::NpcContainer: case PacketType::NpcClaim: case PacketType::NpcVoice: case PacketType::NpcCloset: case PacketType::NpcSound: case PacketType::NpcAct: case PacketType::NpcSeq: case PacketType::NpcOrder: case PacketType::NpcWalk: case PacketType::NpcAlert: case PacketType::NpcTension: case PacketType::NpcDumpRoot: case PacketType::NpcBrain: case PacketType::NpcShot: case PacketType::ItemStick: return true; default: return false; }
}
void GlacierLink::TickGhostLiteNoLink(uint64_t now) {
    SetStage("frame:ghostlite-nolink");
    UpdateHandshake(now);
    SetStage("frame:avatar");
    m_GhostFollowActive = MonitorGhostReplica();
    SpawnListTick(now);
    GL::Ghost().m_Enabled = m_GhostLite;
    GL::Ghost().Tick(false, now, [](PacketType, const void*, size_t, bool) {});

}

bool GlacierLink::RoomIsOver(uint64_t now) {
    if (!m_Transport || m_Transport->State() != LinkState::Connected || strcmp(m_Transport->Name(), "EOS")) { m_RoomEmptyUs = 0; m_RoomPlayed = false; m_RoomLobby = 0; return false; }
    const uint64_t lobby = GL::LocalGhost::CurrentLobbyId();
    if (!m_LastScene.empty() && !IsFrontendScene(m_LastScene)) {
        m_RoomPlayed = true; m_RoomEmptyUs = 0; if (lobby) m_RoomLobby = lobby;
        return false;
    }
    const char* why = nullptr;
    if (lobby) { m_RoomEmptyUs = 0; if (m_RoomPlayed && m_RoomLobby && lobby != m_RoomLobby) why = "a new lobby after the mission"; }
    else {
        if (!m_RoomEmptyUs) m_RoomEmptyUs = now;
        if (now - m_RoomEmptyUs > (m_RoomPlayed ? 500000u : 5000000u)) why = m_RoomPlayed ? "back in the menu after the mission" : "the lobby was left";
    }
    if (why) FileLog("[GL-EOS] room closed: %s", why);
    return why != nullptr;
}

static bool GameWindowFocused() {
    HWND fg = GetForegroundWindow(); if (!fg) return false;
    DWORD pid = 0; GetWindowThreadProcessId(fg, &pid); return pid == GetCurrentProcessId();
}
constexpr float kReviveRangeM = 2.5f;
static int OpenPauseMenuSeh() {
    __try {
        auto* ui = Globals::GameUIManager; if (!ui || !ui->m_pGameUIManagerEntity.m_pInterfaceRef) return -1;
        return Hooks::ZGameUIManagerEntity_TryOpenMenu->Call(ui->m_pGameUIManagerEntity.m_pInterfaceRef, EGameUIMenu::eUIMenu_PauseMenu, true) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}

void GlacierLink::TickDowned(uint64_t now, bool linked) {
    const bool down = GL::LocalDowned();
    GL::SetDownedHold(m_GhostLite && linked && !m_PeerDowned);
    if (GL::DownedTick()) FileLog("[GL-DN] revived by the peer");
    GL::DownedSetFreeLook(m_ReviveFreeLook);
    if (down) {
        const float dt = m_LookLastUs ? std::min(0.1f, (now - m_LookLastUs) / 1e6f) : 0.f; m_LookLastUs = now;
        float dyaw = 0.f, dpitch = 0.f;
        const bool kbm = m_AnalogKbm;
        auto axisDelta = [&](float v, float rate) { return kbm ? std::max(-0.03f, std::min(0.03f, v * 0.0007f)) : v * rate * dt; };
        dyaw -= axisDelta(m_AnalogYaw, 2.4f); dpitch -= axisDelta(m_AnalogPitch, 1.6f);
        m_AnalogYaw = m_AnalogPitch = 0.f;
        if (GameWindowFocused()) {
            if (GetAsyncKeyState(VK_LEFT) & 0x8000) dyaw += 1.8f * dt;
            if (GetAsyncKeyState(VK_RIGHT) & 0x8000) dyaw -= 1.8f * dt;
            if (GetAsyncKeyState(VK_UP) & 0x8000) dpitch += 1.2f * dt;
            if (GetAsyncKeyState(VK_DOWN) & 0x8000) dpitch -= 1.2f * dt;
        }
        if (dyaw != 0.f || dpitch != 0.f) GL::DownedAddLook(dyaw, dpitch);
    } else m_LookLastUs = 0;
    {
        const bool esc = down && GameWindowFocused() && (GetAsyncKeyState(VK_ESCAPE) & 0x8000) != 0;
        if (!down) m_PauseOpened = false;
        else if (esc && !m_EscWas) {
            if (m_PauseOpened) m_PauseOpened = false;
            else { const int r = OpenPauseMenuSeh(); m_PauseOpened = r == 1; FileLog("[GL-DN] Escape while down: pause menu %s", r == 1 ? "opened" : r == 0 ? "refused by the game" : r == -1 ? "not available" : "FAULTED"); }
        }
        m_EscWas = esc;
    }
    m_RevivePrompt = false;
    if (linked && m_PeerDowned && !down && m_GfMatOk) {
        float me[3];
        if (LocalHeroWorldPos(me)) {
            const float dx = me[0] - m_GfLastPos[0], dy = me[1] - m_GfLastPos[1], dz = me[2] - m_GfLastPos[2];
            m_RevivePrompt = std::sqrt(dx * dx + dy * dy + dz * dz) <= kReviveRangeM;
        }
    }
    {
        const bool wantNative = m_ReviveNative && linked && m_PeerDowned && !down && m_GfMatOk;
        m_ReviveNativeActive = GL::ReviveActionTick(wantNative, m_GfLastPos);
    }
    const bool nativePress = GL::ReviveActionConsume() && m_RevivePrompt;
    const bool eDown = GameWindowFocused() && (GetAsyncKeyState('E') & 0x8000) != 0;
    if (m_RevivePrompt && ((eDown && !m_EWas) || nativePress) && now - m_ReviveTxUs > 1500000) {
        RevivePayload p{ ++m_ReviveSeq };
        SendPacket(PacketType::Revive, &p, sizeof(p), true);
        m_ReviveTxUs = now; FileLog("[GL-DN] tx Revive (peer is down, within %.1f m)", kReviveRangeM);
    }
    m_EWas = eDown;
    if (!linked) return;
    if (down != m_SentDowned || (down && now - m_PlayerStateTxUs > 1000000)) {
        if (down != m_SentDowned) FileLog("[GL-DN] tx PlayerState downed=%d (peer %s)", (int)down, m_PeerDowned ? "down" : "up");
        PlayerStatePayload p{ (uint8_t)down, {}, ++m_PlayerStateSeq };
        SendPacket(PacketType::PlayerState, &p, sizeof(p), true);
        m_SentDowned = down; m_PlayerStateTxUs = now;
    }
}

static bool StepHeroRight(float meters, float* out) {
    __try {
        auto h = SDK()->GetLocalPlayer(); if (!h) return false;
        auto* sp = h.m_entityRef.QueryInterface<ZSpatialEntity>(); if (!sp) return false;
        SMatrix m = sp->GetObjectToWorldMatrix();
        m.Trans.x += m.XAxis.x * meters; m.Trans.y += m.XAxis.y * meters;
        sp->SetObjectToWorldMatrixFromEditor(m);
        out[0] = m.Trans.x; out[1] = m.Trans.y; out[2] = m.Trans.z;
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
#include "MissionSuits.inc"
#include "SceneDefaultEntrances.inc"
static bool ParseGuid(const char* s, uint8_t out[16]) {
    auto hex = [](char c) -> int { return c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1; };
    int n = 0;
    for (; *s && n < 16; ++s) {
        if (*s == '-') continue;
        const int hi = hex(s[0]), lo = s[1] ? hex(s[1]) : -1;
        if (hi < 0 || lo < 0) return false;
        out[n++] = (uint8_t)((hi << 4) | lo); ++s;
    }
    if (n != 16) return false;
    std::swap(out[0], out[3]); std::swap(out[1], out[2]); std::swap(out[4], out[5]); std::swap(out[6], out[7]);
    return true;
}
static const char* WriteSceneDefaultEntrance(const char* scene) {
    if (!scene || !*scene) return "no scene";
    std::string l(scene); for (auto& ch : l) ch = (char)tolower((unsigned char)ch);
    for (const auto& d : GL::kSceneDefaultEntrances) {
        if (l != d.Scene) continue;
        uint8_t id[16]; if (!ParseGuid(d.Entrance, id)) return "bad entrance id";
        __try { ZContractsManager* cm = Globals::ContractsManager; if (!cm) return "no contracts manager";
                std::memcpy(&cm->m_contractContext.m_EnabledEntranceId, id, 16); }
        __except (EXCEPTION_EXECUTE_HANDLER) { return "write faulted"; }
        return d.Entrance;
    }
    return "scene not in table (default found at load instead)";
}
static const char* ApplyMissionSuit() {
    ZContractsManager* cm = Globals::ContractsManager; if (!cm) return "no contracts manager";
    auto& c = cm->m_contractContext;
    const char* cur = c.m_OutfitToken.c_str(); const char* loc = c.m_sLocationId.c_str();
    if (!loc || !*loc) return "no location yet";
    if (cur && *cur && strcmp(cur, "TOKEN_OUTFIT_HITMANSUIT") != 0) return "kept (not the lobby default suit)";
    for (const auto& s : GL::kMissionSuits) {
        if (strcmp(s.SubLocation, loc) != 0) continue;
        uint8_t id[16]; if (!ParseGuid(s.RepositoryId, id)) return "bad suit id";
        c.m_OutfitToken = ZString::AllocateFromCStr(s.OutfitToken);
        std::memcpy(&c.m_StartupDisguiseId, id, 16);
        return s.OutfitToken;
    }
    return "no mission suit for this location";
}

static int BlankAiOldStateSeh() {
    __try {
        uint8_t* old = (uint8_t*)GetModuleHandleA(nullptr) + 0x30d7b20_rva + 0x2a0;
        std::memset(old, 0, 0xB0);
        std::memset(old + 0xC0, 0, 8);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

static int ReadDifficultySeh() { __try { return *(int*)((uint8_t*)GetModuleHandleA(nullptr) + 0x3169108_rva); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
static int WriteDifficultySeh(int v) { __try { *(int*)((uint8_t*)GetModuleHandleA(nullptr) + 0x3169108_rva) = v; return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
struct DifficultyRefs { uint64_t A0, A1, B0, B1, Count, Root; };
static int ReadDifficultyRefsSeh(DifficultyRefs* r) {
    __try {
        uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr);
        r->A0 = *(uint64_t*)(b + 0x31690e8_rva); r->A1 = *(uint64_t*)(b + 0x31690f0_rva);
        r->B0 = *(uint64_t*)(b + 0x31690f8_rva); r->B1 = *(uint64_t*)(b + 0x3169100_rva);
        r->Count = *(uint64_t*)(b + 0x3167aa0_rva); r->Root = *(uint32_t*)(b + 0x3167aa8_rva);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int ReselectDifficultySeh() {
    __try {
        uint8_t* f = (uint8_t*)GetModuleHandleA(nullptr) + 0xc889a0_rva;
        static const uint8_t kPro[] = { 0x48, 0x83, 0xec, 0x28, 0x48, 0x83, 0x3d };
        if (std::memcmp(f, kPro, sizeof(kPro)) != 0) return -1;
        reinterpret_cast<void(*)()>(f)();
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int ReadAiGateSeh() { __try { return *(int*)((uint8_t*)GetModuleHandleA(nullptr) + 0x29b5eb4_rva); } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
static int WriteAiGateSeh(int v) { __try { *(int*)((uint8_t*)GetModuleHandleA(nullptr) + 0x29b5eb4_rva) = v; return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static void EnsureAiStateUpdate(bool coop, const char* where) {
    static int s_Last = -2;
    const int v = ReadAiGateSeh();
    if (v != s_Last) { s_Last = v; FileLog("[GL-AIG] %s: AI state gate = %d (%s)", where, v, coop ? "co-op" : "solo"); }
    if (coop && v == 3 && WriteAiGateSeh(0)) { s_Last = 0; FileLog("[GL-AIG] %s: gate was 3 (AI game state update skipped) -> 0", where); }
}
static const int kCoopDifficulty = 4, kNormalDifficulty = 2;
static int g_WantDifficulty = kCoopDifficulty, g_OwnDifficulty = -1;
static int DifficultyChangedSeh() {
    __try {
        uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr);
        reinterpret_cast<void(*)(void*)>(b + 0x4f0d0_rva)(b + 0x3169108_rva + 8);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static void EnsureStoryDifficulty(bool coop, const char* where) {
    EnsureAiStateUpdate(coop, where);
    static int s_LastLogged = -2; static uint64_t s_LastB1 = ~0ull, s_LastCount = ~0ull; static int s_Reselects = 0;
    const int cur = ReadDifficultySeh();
    if (coop && cur >= 0 && cur != g_WantDifficulty && WriteDifficultySeh(g_WantDifficulty)) {
        if (g_OwnDifficulty < 0) g_OwnDifficulty = cur;
        const int told = DifficultyChangedSeh(), picked = ReselectDifficultySeh(); s_LastLogged = g_WantDifficulty;
        FileLog("[GL-DIF] %s: difficulty was %d -> set %d, level told %s, AI settings picked again %s", where, cur, g_WantDifficulty, told ? "ok" : "FAULT", picked == 1 ? "ok" : picked < 0 ? "SKIPPED (prologue mismatch)" : "FAULT");
    }
    else if (cur != s_LastLogged) { s_LastLogged = cur; FileLog("[GL-DIF] %s: difficulty = %d (%s)", where, cur, coop ? "co-op" : "solo"); }
    DifficultyRefs r{};
    if (!ReadDifficultyRefsSeh(&r)) return;
    if (r.B1 != s_LastB1 || r.Count != s_LastCount) {
        s_LastB1 = r.B1; s_LastCount = r.Count;
        FileLog("[GL-DIF] %s: active difficulty refs A=%llx/%llx B=%llx/%llx (AI needs B), registry count=%llu flag=%llu (%s)", where,
                (unsigned long long)r.A0, (unsigned long long)r.A1, (unsigned long long)r.B0, (unsigned long long)r.B1,
                (unsigned long long)r.Count, (unsigned long long)r.Root, coop ? "co-op" : "solo");
    }
    if (r.B1 || !r.Count) s_Reselects = 0;
    if (coop && !r.B1 && r.Count && s_Reselects < 20) {
        ++s_Reselects;
        const int ok = ReselectDifficultySeh();
        DifficultyRefs a{}; ReadDifficultyRefsSeh(&a);
        FileLog("[GL-DIF] %s: AI difficulty ref null with %llu registered collections -> re-select %s: B=%llx/%llx", where,
                (unsigned long long)r.Count, ok == 1 ? "called" : ok < 0 ? "SKIPPED (prologue mismatch)" : "faulted",
                (unsigned long long)a.B0, (unsigned long long)a.B1);
        if (!a.B1 && s_Reselects == 10 && g_WantDifficulty != kNormalDifficulty) { g_WantDifficulty = kNormalDifficulty; FileLog("[GL-DIF] this level has no Master settings: Professional is used here"); }
    }
}
static void RestoreOwnDifficulty() {
    g_WantDifficulty = kCoopDifficulty; if (g_OwnDifficulty < 0) return;
    const bool ok = WriteDifficultySeh(g_OwnDifficulty); FileLog("[GL-DIF] back in the menu: your own difficulty %d is set again %s", g_OwnDifficulty, ok ? "ok" : "FAULT"); g_OwnDifficulty = -1;
}

static int PlayerListSeh(uint64_t*** outBegin, size_t* outN, uint64_t* outLocalId) {
    __try {
        uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr);
        const uint64_t flag = *(uint64_t*)(base + 0x316a9a0_rva);
        uint64_t** b; size_t n;
        if ((flag >> 62) & 1) { b = (uint64_t**)(base + 0x316a990_rva); n = flag & 0xFF; }
        else { b = *(uint64_t***)(base + 0x316a990_rva); uint64_t** e = *(uint64_t***)(base + 0x316a998_rva); n = (b && e > b) ? (size_t)(e - b) : 0; }
        if (n > 16) return 0;
        *outBegin = b; *outN = n;
        uint8_t* olm = *(uint8_t**)(base + 0x31a1410_rva);
        *outLocalId = 0;
        if (olm) {
            void* svc = *(void**)(olm + 8);
            if (svc) {
                uint64_t tmp[4] = {};
                using GetId = uint64_t*(*)(void*, uint64_t*);
                uint64_t* r = (*(GetId**)svc)[400 / 8](svc, tmp);
                if (r) *outLocalId = *r;
            }
        }
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
static int PlayerEntrySeh(const uint64_t* ent, uint64_t* net, uint64_t* netId, uint64_t* hero) {
    __try {
        *net = *(const uint64_t*)((const uint8_t*)ent + 0x50);
        *netId = *net ? *(const uint64_t*)((const uint8_t*)*net + 0x58) : 0;
        *hero = *(const uint64_t*)((const uint8_t*)ent + 0xa8);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static void KeepLocalPlayerFirst(const char* why) {
    uint64_t** b = nullptr; size_t n = 0; uint64_t localId = 0;
    const int r = PlayerListSeh(&b, &n, &localId);
    if (r != 1 || !b) { if (r < 0) FileLog("[GL-PL] player list unreadable (%s)", why); return; }
    static std::string s_Last;
    std::string desc; int firstMatch = -1, localIdx = -1;
    for (size_t i = 0; i < n; ++i) {
        uint64_t net = 0, nid = 0, hero = 0;
        if (!PlayerEntrySeh(b[i], &net, &nid, &hero)) continue;
        const bool matches = !net || nid == localId;
        if (matches && firstMatch < 0) firstMatch = (int)i;
        if (net && nid == localId && localIdx < 0) localIdx = (int)i;
        char t[160]; sprintf_s(t, " [%zu] ent=%p net=%llx id=%llx hero=%llx%s", i, (void*)b[i], (unsigned long long)net, (unsigned long long)nid,
                               (unsigned long long)hero, (net && nid == localId) ? " LOCAL" : !net ? " no-net" : "");
        desc += t;
    }
    if (desc != s_Last) { s_Last = desc; FileLog("[GL-PL] player list (%s) local id=%llx count=%zu:%s", why, (unsigned long long)localId, n, desc.c_str()); }
    if (localIdx > 0 && firstMatch != localIdx) {
        __try { uint64_t* t = b[0]; b[0] = b[localIdx]; b[localIdx] = t; }
        __except (EXCEPTION_EXECUTE_HANDLER) { FileLog("[GL-PL] swap faulted"); return; }
        FileLog("[GL-PL] local player was entry %d, first match was %d -> moved local to the front", localIdx, firstMatch);
    }
}

static const char* ZsOrEmpty(const ZString& s) { return s.c_str() ? s.c_str() : ""; }
static void DumpContractContext(const char* why) {
    static int s_N = 0;
    ZContractsManager* cm = Globals::ContractsManager;
    if (!cm || s_N >= 4) return;
    ++s_N;
    auto& c = cm->m_contractContext;
    uint64_t ent[2], dis[2]; std::memcpy(ent, &c.m_EnabledEntranceId, 16); std::memcpy(dis, &c.m_StartupDisguiseId, 16);
    FileLog("[GL-CTX] %s: scene='%s' location='%s' contract='%s' entrance=%016llx%016llx disguise=%016llx%016llx outfit='%s' objectives=%u gamechangers=%u modules=%u unk4=%u",
            why, ZsOrEmpty(c.m_sScene), ZsOrEmpty(c.m_sLocationId), ZsOrEmpty(c.m_sContractId), (unsigned long long)ent[1], (unsigned long long)ent[0],
            (unsigned long long)dis[1], (unsigned long long)dis[0], ZsOrEmpty(c.m_OutfitToken), (unsigned)c.m_aObjectives.size(),
            (unsigned)c.m_aGameChangers.size(), (unsigned)c.m_aModules.size(), c.m_Unk4);
    for (size_t i = 0; i < c.m_aModules.size() && i < 32; ++i) {
        char rn[96]; HeroTrace::RttiName(c.m_aModules[i], rn, sizeof(rn));
        FileLog("[GL-CTX]   module %zu: %s", i, rn[0] ? rn : "?");
    }
    ZString json;
    Functions::ZDynamicObject_ToString->Call(&c.m_contractData, json);
    char path[MAX_PATH] = {}; HMODULE me = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&DumpContractContext, &me);
    GetModuleFileNameA(me, path, MAX_PATH);
    std::string out(path); out = out.substr(0, out.find_last_of("\\/") + 1) + "GlacierLink_ctx_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(s_N) + ".json";
    if (FILE* f = nullptr; fopen_s(&f, out.c_str(), "wb") == 0 && f) { if (json.c_str()) fwrite(json.c_str(), 1, json.size(), f); fclose(f); }
    FileLog("[GL-CTX]   contract data %u bytes -> %s", (unsigned)json.size(), out.c_str());
}

static bool FindDefaultHeroSpawnId(uint8_t out[16]) {
    const uint8_t* base = (const uint8_t*)GetModuleHandleA(nullptr);
    uint64_t flagq = 0, q0 = 0, q1 = 0;
    GhostTrace::SafeReadPub(&flagq, base + 0x31663d8_rva, 8); GhostTrace::SafeReadPub(&q0, base + 0x31663c8_rva, 8); GhostTrace::SafeReadPub(&q1, base + 0x31663d0_rva, 8);
    const uint8_t* b; size_t n;
    if (flagq & (1ull << 62)) { b = base + 0x31663c8_rva; n = flagq & 0xFF; } else { b = (const uint8_t*)q0; n = q1 > q0 ? (size_t)((q1 - q0) / 16) : 0; }
    if (n > 64) return false;
    for (size_t k = 0; k < n; ++k) {
        uint64_t e[2] = {}; if (GhostTrace::SafeReadPub(e, b + k * 16, 16) != 16 || !e[1]) continue;
        uint8_t def = 0; GhostTrace::SafeReadPub(&def, (const uint8_t*)e[1] + 0x38, 1);
        if (def && GhostTrace::SafeReadPub(out, (const uint8_t*)e[1] + 0x28, 16) == 16) return true;
    }
    return false;
}
static int WriteEntranceSeh(const uint8_t id[16]) {
    __try {
        ZContractsManager* cm = Globals::ContractsManager; if (!cm) return 0;
        static const uint8_t z[16] = {};
        if (std::memcmp(&cm->m_contractContext.m_EnabledEntranceId, z, 16) != 0) return -1;
        std::memcpy(&cm->m_contractContext.m_EnabledEntranceId, id, 16);
        return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
void GlacierLink::TickDefaultEntrance(int stage) {
    if (!m_MissionSuitSet && m_GhostLite && stage >= 4 && stage <= 6) {
        const char* r = ApplyMissionSuit();
        if (strcmp(r, "no location yet") != 0) { m_MissionSuitSet = true; FileLog("[GL-MS] mission suit at loading stage %d: %s", stage, r); }
    }
    if (m_DefaultEntranceSet || !m_GhostLite || !GL::MissionSpawnEnabled() || stage < 4 || stage > 6) return;
    uint8_t id[16];
    if (!FindDefaultHeroSpawnId(id)) return;
    m_DefaultEntranceSet = true;
    uint64_t q[2]; std::memcpy(q, id, 16);
    const int r = WriteEntranceSeh(id);
    FileLog("[GL-MS] default start entrance %016llx%016llx at loading stage %d: %s", (unsigned long long)q[1], (unsigned long long)q[0], stage,
            r == 1 ? "written" : r == -1 ? "kept (already set)" : "write failed");
}

void GlacierLink::TickAiResend(uint64_t now) {
    if (!m_GhostLite || !m_LocalReadySinceUs) return;
    const bool introOver = m_SawIntroForAi && m_IntroActive == 0;
    if (m_IntroActive > 0) m_SawIntroForAi = true;
    const char* why = nullptr;
    if (m_AiResends == 0 && now - m_LocalReadySinceUs > 1500000) why = "1.5 s after the scene started";
    else if (m_AiResends == 1 && introOver) why = "intro over";
    else if (m_AiResends == 1 && !m_SawIntroForAi && now - m_LocalReadySinceUs > 8000000) why = "8 s (no intro)";
    if (!why) return;
    ++m_AiResends;
    GL::AiProbeDumpNext(2);
    FileLog("[GL-AIR] AI game state resend to NPC emitters (%s): %s", why, BlankAiOldStateSeh() ? "old snapshot blanked" : "write faulted");
}

void GlacierLink::TickSpawnOffset(uint64_t now) {
    if (m_SpawnOffsetDone || m_SpawnOffsetM == 0.f || !m_GhostLite || !m_SkipRoleKnown || m_SkipOwner || !m_LocalReadySinceUs) return;
    if (m_IntroActive > 0) { m_SawIntro = true; return; }
    if (!m_SawIntro && now - m_LocalReadySinceUs < 6000000) return;
    m_SpawnOffsetDone = true;
    float p[3] = {};
    const bool ok = StepHeroRight(m_SpawnOffsetM, p);
    FileLog("[GL-SO] spawn offset %.2f m to the right after %s: %s (now %.2f, %.2f, %.2f)", m_SpawnOffsetM, m_SawIntro ? "intro" : "no intro",
            ok ? "ok" : "failed", p[0], p[1], p[2]);
}

void GlacierLink::OnFrameUpdate(const SGameUpdateEvent&) {
    GL::Perf::Report();
    GL::Perf::Scope perfFrame_(GL::Perf::Frame);
    GL::OwnLobby::Frame();
    { GL::Perf::Scope perf_(GL::Perf::Memory); GL::SafeMemFrame(); }
    GL::RestartKeepTick(m_RealMissionCoop && GL::LocalGhost::InLobby() && !MissionGate());
    if (GL::TestDriveOn()) {
        GL::TestState t; t.scene = m_LastScene.c_str(); t.gate = MissionGate(); t.coop = m_RealMissionCoop; t.linked = m_Transport && m_Transport->State() == LinkState::Connected; t.run = GL::RestartRun();
        { std::lock_guard l(m_Mutex); t.room = !m_LastError.empty() ? m_LastError : m_DescCache; }
        t.havePeer = m_GfMatOk; std::memcpy(t.peer, m_GfLastPos, sizeof t.peer); GL::TestDriveTick(t);
    }
    HeartbeatTick();
    { GL::Perf::Scope perf_(GL::Perf::Maps); GL::Maps().Tick(); }
    {
        GL::Perf::Scope perf_(GL::Perf::Start);
        auto* ctx = Globals::Hitman5Module ? Globals::Hitman5Module->m_pEntitySceneContext : nullptr;
        GL::TickObjectivesBar(m_GhostLite && !m_LastScene.empty() && !IsFrontendScene(m_LastScene),
                              ctx ? (int)ctx->GetLoadingStage() : -1, m_Transport && m_Transport->IsHost(), NowUs());
        if (!m_LastScene.empty() && !IsFrontendScene(m_LastScene)) {
            TickDefaultEntrance(ctx ? (int)ctx->GetLoadingStage() : -1);
            static uint64_t s_PlUs = 0; const uint64_t t = NowUs();
            if (t - s_PlUs > 250000) {
                s_PlUs = t; KeepLocalPlayerFirst(m_GhostLite ? "co-op mission" : "solo mission");
                EnsureStoryDifficulty(m_GhostLite, "mission frame");
            }
        }
    }
    { GL::Perf::Scope perf_(GL::Perf::Downed); TickDowned(NowUs(), m_Transport && m_Transport->State() == LinkState::Connected && m_SyncReady); }
    {
        const bool s_ObjSync = m_GhostLite && m_SyncReady && m_Transport && m_Transport->State() == LinkState::Connected &&
                               !m_LastScene.empty() && !IsFrontendScene(m_LastScene);
        GL::WeaponReplaySetActive(s_ObjSync && m_WeaponReplayOn); GL::WeaponReplayTick([this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); });
        GL::ItemSyncSetHost(m_Transport && m_Transport->IsHost());
        { GL::Perf::Scope perf_(GL::Perf::Item); GL::ItemSyncTick(s_ObjSync && m_ItemSyncOn, NowUs(), [this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); }); GL::LoadoutTick(m_RealMissionCoop && !MissionGate()); }
        { GL::Perf::Scope perf_(GL::Perf::Break); GL::BreakablesTick(s_ObjSync && m_BreakablesOn, GetTickCount64(), [this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); }); }
        GL::CrowdTick(s_ObjSync && m_CrowdOn, [this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); });
        GL::NpcSyncSetAuthority(m_SkipRoleKnown ? SkipLeader() : (m_Transport && m_Transport->IsHost()));
        { GL::Perf::Scope perf_(GL::Perf::Npc); GL::NpcSyncTick(s_ObjSync && m_NpcSyncOn, NowUs(), [this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); }); }
        { GL::Perf::Scope perf_(GL::Perf::Brain); static const bool compare_ = IniSetting("npc_compare", "0") == "1"; GL::NpcBrainTick(compare_ && m_NpcSyncOn && m_GhostLite && m_Transport && m_Transport->State() == LinkState::Connected && !m_LastScene.empty() && !IsFrontendScene(m_LastScene) &&
                         Globals::Hitman5Module && Globals::Hitman5Module->m_pEntitySceneContext && Globals::Hitman5Module->m_pEntitySceneContext->GetLoadingStage() == ESceneLoadingStage::eLoading_ScenePlaying,
                         m_SkipRoleKnown ? SkipLeader() : m_Transport && m_Transport->IsHost(), NowUs(), [this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); }); }
        { GL::Perf::Scope perf_(GL::Perf::AiWake); GL::AiWakeTick(!m_LastScene.empty() && !IsFrontendScene(m_LastScene), m_GhostLite && m_AiWakeFix && (m_SyncReady || m_SkipRoleKnown), NowUs()); }
    }
    TickSpawnOffset(NowUs());
    { GL::Perf::Scope perf_(GL::Perf::Resend); TickAiResend(NowUs()); }
    { GL::Perf::Scope perf_(GL::Perf::PinRec); TickPinRecording(NowUs()); }
    TickTestRun(NowUs(), m_LocalReadySinceUs, !m_LastScene.empty() && !IsFrontendScene(m_LastScene), m_LastScene);
    if (GhostTrace::Enabled()) { GL::Perf::Scope perf_(GL::Perf::GtTick); GtTick(NowUs()); }
    TickReadyDefer(NowUs());
    { static bool s_TidLogged = false; if (!s_TidLogged) { s_TidLogged = true; FileLog("frame thread tid=%lu (compare with crash tid)", GetCurrentThreadId()); } }
    { static bool s_Chk = false; if (!s_Chk) { s_Chk = true; if (SentinelExists()) { m_FollowDisabled = true; SentinelSet(false);
        FileLog("follow: previous session crashed during an auto-follow load -> auto raw load DISABLED (re-enable in UI)"); } } }
    m_PendingRawLoad = false;
    if (m_PendingPlanStart) {
        m_PendingPlanStart = false; SetStage("frame:planstart");
        SentinelSet(true); m_SentinelSetUs = NowUs();
        const int r = StartContractViaPlanning(m_LobbyCtx.ContractId);
        FileLog("follow: planning start returned %d", r);
        if (r == 0) { m_FollowDisabled = true; m_FollowDeadlineUs = 0; SentinelSet(false); m_SentinelSetUs = 0; RequestFollowLoad("planning start FAULTED -> auto-follow disabled"); }
        else if (r < 0) { m_FollowDeadlineUs = 0; SentinelSet(false); m_SentinelSetUs = 0; RequestFollowLoad("planning controller gone"); }
    }
    if (int sr = TakeStartResult()) FileLog("follow: contract start callback: %s", sr > 0 ? "OK" : "ERROR");
    if (m_SentinelSetUs) {
        auto* c = Globals::Hitman5Module ? Globals::Hitman5Module->m_pEntitySceneContext : nullptr;
        const uint64_t t = NowUs() - m_SentinelSetUs;
        if ((m_ClientLoadSeenUs > m_SentinelSetUs && t > 3000000 && c && c->GetLoadingStage() == ESceneLoadingStage::eLoading_ScenePlaying) || t > 120000000 || (!m_FollowDeadlineUs && m_ClientLoadSeenUs < m_SentinelSetUs && t > 35000000)) {
            SentinelSet(false); m_SentinelSetUs = 0; FileLog("follow: load survived, sentinel cleared");
        }
    }
    SetStage("frame:pending");
    Pending s_Pending; char roomCode[7]{}; int requestedMap;
    { std::lock_guard l(m_Mutex); requestedMap=m_MapRequest;m_MapRequest=-1; strcpy_s(roomCode,m_RoomPending); s_Pending = m_Pending; m_Pending = Pending::None; }
    if (s_Pending == Pending::None && RoomIsOver(NowUs())) s_Pending = Pending::Close;
    if(s_Pending==Pending::None && m_Transport && !strcmp(m_Transport->Name(),"EOS") &&
       m_Transport->State()!=LinkState::Connected && !GL::LocalGhost::InLobby() && !m_GhostLite && !m_RealMissionCoop)
        s_Pending=Pending::Close;
    if(s_Pending==Pending::EosHost && requestedMap>=0 && !GL::Maps().OwnerSetDest(requestedMap)){
        std::lock_guard l(m_Mutex); m_LastError="Lobby unavailable. Reopen Create Lobby."; m_RoomBusy=false;
        s_Pending=Pending::None;
    }
    if (s_Pending != Pending::None) {
        if (m_Transport) { SendPacket(PacketType::Bye, nullptr, 0, false); m_Link.Flush(NowUs(), [this](const void* d, size_t n) { m_Transport->Send(d, n, false); }); m_Transport->Close(); }
        m_Transport.reset(); m_RoomPlayed = false; m_RoomLobby = m_RoomEmptyUs = 0;
        { std::lock_guard l(m_Mutex); m_StateCache = LinkState::Idle; m_SnapshotCount = 0; m_PingMs = -1.f; m_LastError.clear(); m_DescCache.clear(); m_RoomBusy=false; }
        if (s_Pending==Pending::EosHost || s_Pending==Pending::EosJoin || s_Pending==Pending::EosFind) {
            m_Transport = CreateEosTransport(); LinkOpen();
            std::string s_Err;
            const uint16_t s_Port = (uint16_t)atoi(m_HostPort);
            bool ok = false;
            if (!m_Transport) s_Err = "EOS transport unavailable";
            else if (s_Pending == Pending::EosHost) ok = m_Transport->Host(0, s_Err);
            else if (s_Pending == Pending::EosFind) ok = m_Transport->Join("map:"+GL::LocalGhost::GetGlDest(),s_Err);
            else if (s_Pending == Pending::EosJoin) ok = m_Transport->Join(roomCode, s_Err);
            if (!ok) m_Transport.reset();
            std::lock_guard l(m_Mutex); m_LastError = s_Err;
        }
    }
    if (!m_Transport) {
        { std::lock_guard l(m_Mutex); m_DescCache.clear(); m_StateCache = LinkState::Idle; }
        TickGhostLiteNoLink(NowUs());
        return;
    }

    SetStage("frame:poll");
    DeliverHeld();
    { GL::Perf::Scope perf_(GL::Perf::Net); m_Transport->Poll([this](const uint8_t* d, size_t n) {
        if (m_Link.Receive(d, n, NowUs(), [this](const Link::In& m) { HandleMessage(m); })) return;
        if (LogNth(++m_Rejected)) FileLog("[GL] rx REJECT len=%zu: not from this version of the mod (n=%u)", n, m_Rejected);
    }); }

    const uint64_t s_Now = NowUs();
    if (m_Transport->State() == LinkState::Connecting && s_Now - m_LastPingUs > 500000) {
        m_LastPingUs = s_Now; SendPacket(PacketType::Hello, nullptr, 0, false);
    }
    if (m_Transport->State() == LinkState::Connected && s_Now - m_LastPingUs > 1000000) {
        m_LastPingUs = s_Now; SendPacket(PacketType::Ping, nullptr, 0, false);
    }

    if (m_Transport->State() == LinkState::Connected && m_SyncReady && s_Now - m_LastSendUs >= (uint64_t)(1e6f / m_SendHz)) {
        SetStage("frame:send");
        auto s_LocalHitman = SDK()->GetLocalPlayer();
        if (s_LocalHitman && s_LocalHitman.m_pInterfaceRef && s_LocalHitman.m_entityRef) {
            if (const auto s_Spatial = s_LocalHitman.m_entityRef.QueryInterface<ZSpatialEntity>()) {
                const SMatrix s_M = s_Spatial->GetObjectToWorldMatrix();
                TransformPayload s_P{
                    { s_M.Trans.x, s_M.Trans.y, s_M.Trans.z },
                    { s_M.XAxis.x, s_M.XAxis.y, s_M.XAxis.z },
                    { s_M.YAxis.x, s_M.YAxis.y, s_M.YAxis.z },
                    { s_M.ZAxis.x, s_M.ZAxis.y, s_M.ZAxis.z },
                };
                const float s_Dt = m_LastSendUs ? (s_Now - m_LastSendUs) / 1e6f : 0.f;
                if (s_Dt > 0.f) {
                    const float dx = s_M.Trans.x - m_LastSentPos[0], dy = s_M.Trans.y - m_LastSentPos[1];
                    s_P.Speed = std::sqrt(dx * dx + dy * dy) / s_Dt;
                }
                if (s_Dt > 0.f) {
                    const float vx = (s_M.Trans.x - m_LastSentPos[0]) / s_Dt, vy = (s_M.Trans.y - m_LastSentPos[1]) / s_Dt;
                    s_P.MoveLocal[0] = vx * s_M.XAxis.x + vy * s_M.XAxis.y;
                    s_P.MoveLocal[1] = vx * s_M.YAxis.x + vy * s_M.YAxis.y;
                }
                s_P.Yaw = std::atan2(s_M.YAxis.y, s_M.YAxis.x);
                if (s_Dt > 0.f) {
                    float d = s_P.Yaw - m_LastSentYaw;
                    while (d > 3.14159265f) d -= 6.2831853f; while (d < -3.14159265f) d += 6.2831853f;
                    s_P.YawRate = d / s_Dt;
                }
                m_LastSentYaw = s_P.Yaw;
                m_LastSentPos[0] = s_M.Trans.x; m_LastSentPos[1] = s_M.Trans.y;
                s_P.MovementFlags = s_LocalHitman.m_pInterfaceRef->m_nMovementFlags;
                s_P.LocomotionFlag = s_LocalHitman.m_pInterfaceRef->m_nLocomotionFlag;
                SendPacket(PacketType::Transform, &s_P, sizeof(s_P), false);
                m_LastSendUs = s_Now;
            }
        }
    }

    SetStage("frame:handshake");
    { GL::Perf::Scope perf_(GL::Perf::Lobby); UpdateHandshake(s_Now); SetStage("frame:lobby"); TickLobby(s_Now); }
    SetStage("frame:avatar");
    { GL::Perf::Scope perf_(GL::Perf::Avatar); m_GhostFollowActive = MonitorGhostReplica(); SpawnListTick(s_Now); }
    SetStage("frame:skip");
    {
        const bool c = m_Transport && m_Transport->State() == LinkState::Connected;
        const bool roleReady = m_GhostLite ? m_SkipRoleKnown : c;
        SetSkipMode(!roleReady || !m_SkipSync ? 0 : (SkipLeader() ? 1 : 2));
        if (roleReady && SkipLeader()) {
            if (const unsigned k = TakeHostSkips()) {
                if (!m_HostSkipHeld) FileLog("skip: host skipped cutscene (%u)%s", k, c ? "" : " -> held until the link is up (30 s)");
                m_HostSkipHeld += k; m_HostSkipHeldScene = CurrentSceneHash(); m_HostSkipHeldUntilUs = s_Now + 30000000;
            }
            if (m_HostSkipHeld && c && m_HostSkipHeldScene == CurrentSceneHash()) {
                CutsceneSkipPayload p{ m_HostSkipHeldScene, ++m_SkipSeqTx };
                for (int r = 0; r < 3; ++r) SendPacket(PacketType::CutsceneSkip, &p, sizeof(p), true);
                ++m_SkipsTx; FileLog("skip: sent host skip seq %u", p.Seq);
                m_HostSkipHeld = 0;
            } else if (m_HostSkipHeld && (s_Now > m_HostSkipHeldUntilUs || m_HostSkipHeldScene != CurrentSceneHash())) {
                FileLog("skip: held host skip dropped (link not up within 30 s or scene changed)");
                m_HostSkipHeld = 0;
            }
        }
        if (c && !m_JoinIn && GL::RestartRun() && m_PeerRun == GL::RestartRun() && m_PeerLoaded && s_Now - m_PeerSceneRxUs < 3000000 && m_PeerSceneHash == CurrentSceneHash() && m_IntroActive > 0) {
            m_JoinIn = true; const bool ok = ApplyRemoteSkip();
            FileLog("[GL-RST] the other player has started this run: our intro ends now (%s)", ok ? "ok" : "failed");
        }
        if (roleReady && SkipLeader()) {} else if (c && m_PendingSkipUntilUs) {
            if (s_Now > m_PendingSkipUntilUs) { FileLog("skip: pending host skip expired (no skippable sequence appeared)"); m_PendingSkipUntilUs = 0; }
            else if (CurrentSceneHash() == m_PendingSkipScene && ActiveSkippables() > 0) { ApplyRemoteSkip(); m_PendingSkipUntilUs = 0; }
        } else TakeHostSkips();
    }
    {
        static uint64_t s_Scene = 0, s_Last = 0; static int s_N = 0;
        if (m_SceneLoadStartUs != s_Scene) { s_Scene = m_SceneLoadStartUs; s_N = 0; }
        if (false  && m_GhostLite && GL::kGhostRealMission && s_N < 6 && s_Now - s_Last > 500000 && ActiveSkippables() > 0) {
            s_Last = s_Now; ++s_N;
            const bool ok = ApplyRemoteSkip();
            FileLog("[GR-6] intro auto-skip #%d (skippables>0) -> %s", s_N, ok ? "ok" : "fail");
        }
    }
    SetStage("frame:ghostsync");
    GL::Ghost().m_Enabled = m_GhostLite;
    { const bool h = m_Transport && m_Transport->IsHost(); if (h != GL::Ghost().m_IsHost) FileLog("[GL-13B] door role: %s", h ? "HOST (sends NPC doors)" : "CLIENT (applies host NPC doors)"); GL::Ghost().m_IsHost = h; }
    { GL::Perf::Scope perf_(GL::Perf::Ghost); GL::Ghost().Tick(m_GhostLite && m_Transport->State() == LinkState::Connected && m_SyncReady, s_Now,
                     [this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); }); }
    GL::SequenceTick(m_GhostLite && m_Transport->State() == LinkState::Connected && m_SyncReady, m_Transport->IsHost(), GetTickCount64(), m_PingMs,
                     [this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); });
    SetStage("frame:mission"); {
    GL::Perf::Scope perf_(GL::Perf::Mission);
    GL::Parity().Tick(m_Transport->State() == LinkState::Connected && m_SyncReady, m_Transport && m_Transport->IsHost(), s_Now,
                     [this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); });
    GL::Events().m_PingMs = m_PingMs > 0.f ? (uint32_t)m_PingMs : 0;
    GL::Events().Tick(m_Transport->State() == LinkState::Connected && m_SyncReady, GetTickCount64(),
                      [this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); });
    GL::StoryTick(m_Transport->State() == LinkState::Connected && m_SyncReady, m_Transport->IsHost(), GetTickCount64(),
                  [this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); }); }
    if (s_Now - m_LastStatUs > 10000000) {
        m_LastStatUs = s_Now;
        FileLog("stats: ready=%d state=%s rx=%u rejected=%u ghostReplica=%d err=%s", (int)m_SyncReady, StateName(m_Transport->State()),
                m_TransformsRx, m_Rejected, (int)m_GhostFollowActive, m_AvatarError.c_str());
        GL::Parity().LogStats(); GL::Events().LogStats(); GL::StoryLogStats();
    }

    SetStage("frame:end"); { GL::Perf::Scope perf_(GL::Perf::NetOut); LinkTick(s_Now); }
    std::lock_guard l(m_Mutex);
    m_StateCache = m_Transport->State();
    m_DescCache = m_Transport->Describe();
    SetStage("idle");
}

static int ReadContractCtxSeh(LevelSyncHdr* h) {
    __try {
        ZContractsManager* cm = Globals::ContractsManager;
        if (!cm) return 0;
        const auto& c = cm->m_contractContext;
        strncpy_s(h->ContractId, c.m_sContractId.c_str() ? c.m_sContractId.c_str() : "", _TRUNCATE);
        strncpy_s(h->LocationId, c.m_sLocationId.c_str() ? c.m_sLocationId.c_str() : "", _TRUNCATE);
        std::memcpy(h->Entrance, &c.m_EnabledEntranceId, 16);
        std::memcpy(h->Disguise, &c.m_StartupDisguiseId, 16);
        return h->ContractId[0] ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
bool IsFrontendScene(const std::string& s) {
    std::string l = s; for (auto& ch : l) ch = (char)tolower((unsigned char)ch);
    return l.empty() || l.find("/frontend/") != std::string::npos || l.find("mainmenu") != std::string::npos || l.find("/boot") != std::string::npos || l.find("boot.entity") != std::string::npos;
}
static int CallContractStartSeh(void* fn, void* ent) { __try { ((void(*)(void*))fn)(ent); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
static int ReadVtSeh(void* p, void** out) { __try { *out = *(void**)p; return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
bool GlacierLink::StartContractViaEntity(const char* p_ContractId) {
    uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr);
    static const uint8_t kExp[8] = { 0x40,0x53,0x48,0x83,0xEC,0x20,0x80,0x79 };
    if (memcmp(base + 0xb71680_rva, kExp, sizeof(kExp)) != 0) { FileLog("follow: contract-start handler bytes differ (game version) -> raw load"); return false; }
    if (!Globals::Hitman5Module || !Globals::Hitman5Module->m_pEntitySceneContext || !Globals::EntityManager || !Globals::ResourceManager) return false;
    const auto s_Scene = Globals::Hitman5Module->m_pEntitySceneContext->m_pScene;
    if (!s_Scene) { FileLog("follow: no scene entity -> raw load"); return false; }
    TResourcePtr<ZTemplateEntityFactory> s_Res;
    Globals::ResourceManager->GetResourcePtr(s_Res, ResId<"[modules:/zcontractstartentity.class].pc_entitytype">, 0);
    if (!s_Res) { FileLog("follow: zcontractstartentity.class not resident -> raw load"); return false; }
    static ZEntityRef s_Ent;
    SExternalReferences s_Ext;
    Functions::ZEntityManager_NewEntity->Call(Globals::EntityManager, s_Ent, "", s_Res, s_Scene.m_entityRef, s_Ext, -1);
    if (!s_Ent) { FileLog("follow: NewEntity(ZContractStartEntity) failed -> raw load"); return false; }
    void* s_Impl = s_Ent.GetEntity(); void* vt = nullptr;
    if (!s_Impl || !ReadVtSeh(s_Impl, &vt) || vt != base + 0x1ebd6f0_rva) { FileLog("follow: spawned entity vtable %p != ZContractStartEntity -> raw load", vt); return false; }
    const bool s_Set = s_Ent.SetProperty(Hash::Crc32("m_sContractId", 13), ZString::AllocateFromCStr(p_ContractId));
    const ZString* s_Now = (const ZString*)((uint8_t*)s_Impl + 0x50);
    if (!s_Set || !s_Now->c_str() || strcmp(s_Now->c_str(), p_ContractId) != 0) { FileLog("follow: m_sContractId set failed (set=%d) -> raw load", (int)s_Set); return false; }
    const int ok = CallContractStartSeh(base + 0xb71680_rva, s_Impl);
    FileLog("follow: ZContractStartEntity(%p) Start('%s') %s", s_Impl, p_ContractId, ok ? "called" : "SEH");
    return ok != 0;
}

static int WriteCtxIdsSeh(const LevelSyncHdr* h) {
    __try {
        ZContractsManager* cm = Globals::ContractsManager; if (!cm) return 0;
        static const uint8_t z[16] = {};
        int n = 0;
        if (memcmp(h->Entrance, z, 16)) { std::memcpy(&cm->m_contractContext.m_EnabledEntranceId, h->Entrance, 16); ++n; }
        if (memcmp(h->Disguise, z, 16)) { std::memcpy(&cm->m_contractContext.m_StartupDisguiseId, h->Disguise, 16); ++n; }
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
static void ClearEntranceSeh() {
    __try { if (ZContractsManager* cm = Globals::ContractsManager) std::memset(&cm->m_contractContext.m_EnabledEntranceId, 0, 16); }
    __except (EXCEPTION_EXECUTE_HANDLER) {}
}
static void LogGameMode(const char* where) {
    FileLog("[GL-VERIFY] gamemode id=%d (%s)", GameModeId(), where);
}
static void MaybeSetGameModeNormal() {
    int id = GameModeId();
    if (id == 2) EnsureGameModeNormal();
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, OnStartGame, ZLevelManager* th) {
    LogGameMode("StartGame");
    if (GhostTrace::Enabled()) { GhostTrace::ReadyMark("StartGame hook", false); GhostTrace::Event("StartGame lm=%p scene=0x%llx host=%d", (void*)th, (unsigned long long)CurrentSceneHash(), m_Transport ? (int)m_Transport->IsHost() : -1); GhostTrace::OpenWindow(10000, "StartGame"); s_GtDumpAtUs = NowUs() + 5000000; s_GtDumpN = 0; }
    if (m_StartGameReplaying) {
        FileLog("[GL-16G] StartGame REPLAY proceeding (after READY-HOLD release)");
        return HookResult<void>(HookAction::Continue());
    }
    if (m_ReadyDeferPending && !m_ReadyDeferReplaying) {
        m_StartGameSuppressed = true;
        m_StartGameLm = th;
        FileLog("[GL-16G] StartGame SUPPRESSED (ready-defer pending), will replay after LoadScene release");
        return HookResult<void>(HookAction::Return());
    }
    if (m_Transport && !m_Transport->IsHost() && m_AutoLoad && m_LobbyHave && m_LobbyCtx.HaveCtx &&
        CurrentSceneHash() == Fnv1a64Lower(m_LobbyScene.c_str(), m_LobbyScene.size()))
        FileLog("follow: StartGame -> applied host entrance/disguise (%d ids)", WriteCtxIdsSeh(&m_LobbyCtx));
    return HookResult<void>(HookAction::Continue());
}

void GlacierLink::SetupRun(bool menu) {
    uint64_t seed = menu ? 0 : GL::LocalGhost::SharedSeed(); if (!seed && m_RestartStay) seed = m_LevelSeed;
    m_LevelSeed = seed; GL::SharedDiceArm(seed && m_RestartStay ? GL::RestartSeed(seed, GL::RestartRun()) : seed);
    m_KeepRole = m_RestartStay && (m_SkipRoleKnown || m_KeepRole); m_JoinIn = false;
}
void GlacierLink::SetupRole() {
    if (!m_KeepRole) { m_SkipRoleKnown = GL::LocalGhost::InLobby(); m_SkipOwner = m_SkipRoleKnown && GL::LocalGhost::IsLobbyOwner(); } else m_SkipRoleKnown = true;
    m_HostSkipHeld = 0;
    FileLog("skip: leader for this mission = %s", !m_SkipRoleKnown ? "unknown (not in a lobby; skip sync off)" : m_SkipOwner ? "this copy (lobby owner)" : "peer (lobby owner); local skip waits for host");
}
void GlacierLink::SetupStoryStart(const char* scene, const char* where) {
    ClearEntranceSeh();
    EnsureStoryDifficulty(true, where);
    FileLog("[GL-MS] story start entrance at %s: %s", where, WriteSceneDefaultEntrance(scene));
    FileLog("[GL-MS] mission suit at %s: %s", where, ApplyMissionSuit());
}
bool GlacierLink::CompleteLevelRequest(SSceneInitParameters& p) {
    const auto ctx = Globals::Hitman5Module ? Globals::Hitman5Module->m_pEntitySceneContext : nullptr; const char* want = p.m_SceneResource.c_str();
    if (!m_RealMissionCoop || !ctx || !want || m_LastScene.empty() || (want[0] && _stricmp(want, m_LastScene.c_str()))) return false;
    std::vector<std::string> loaded, asked;
    for (const auto& b : ctx->m_SceneInitParameters.m_aAdditionalBrickResources) loaded.emplace_back(b.c_str() ? b.c_str() : "");
    for (const auto& b : p.m_aAdditionalBrickResources) asked.emplace_back(b.c_str() ? b.c_str() : "");
    if (asked != loaded) {
        p.m_aAdditionalBrickResources.clear(); for (const auto& s : loaded) p.m_aAdditionalBrickResources.push_back(ZString::AllocateFromCStr(s.c_str()));
        FileLog("[GL-RST] same level, but %u parts asked for and %u loaded: list completed, so the game restarts it in place", (unsigned)asked.size(), (unsigned)loaded.size());
    }
    return true;
}
void GlacierLink::BeginRestartedRun() {
    LogGameMode("restart in place");
    m_RestartStay = GL::RestartKeepOnLoad(false, true); SetupRun(false);
    m_RealMissionCoop = m_GhostLite = true; SetupRole();
    if (GL::MissionSpawnEnabled()) SetupStoryStart(m_LastScene.c_str(), "restart");
    m_LoadSceneUs = m_ClientLoadSeenUs = m_SceneLoadStartUs = NowUs(); m_IntroGateLogged = false;
    GL::ArmAiHold(true); GL::ArmWalkWait(true);
    m_NativeLoadAccepted = m_MissionStartDone = true; m_MissionStartScene = m_LastScene;
    GL::LocalGhost::MarkMissionLoadDone("restart in place"); GL::LocalGhost::OnSceneLoad();
    m_LoadWatchStartUs = m_LoadSceneUs; m_LoadWatchLogged = false;
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, OnCreateScene, ZEntitySceneContext* th, bool p_Reset) {
    if (p_Reset && m_RestartInPlace) BeginRestartedRun();
    m_RestartInPlace = false;
    return HookResult<void>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, bool, OnLoadScene, ZEntitySceneContext* th, SSceneInitParameters& p_Params) {
    LogGameMode("LoadScene");
    if (m_LoadingFromLobby && !(GL::kGhostRealMission && GL::Maps().RealMissionActive())) MaybeSetGameModeNormal();
    {
        const std::string sc = p_Params.m_SceneResource.c_str() ? p_Params.m_SceneResource.c_str() : "";
        if (IsFrontendScene(sc) && !m_LastScene.empty() && !IsFrontendScene(m_LastScene) && GameModeId() == 2) {
            MaybeSetGameModeNormal();
            FileLog("[GR-4] mission -> menu: game mode reset to Normal (was Versus) now id=%d", GameModeId());
        }
    }
    { const std::string sc = p_Params.m_SceneResource.c_str() ? p_Params.m_SceneResource.c_str() : ""; m_RestartStay = GL::RestartKeepOnLoad(IsFrontendScene(sc), !sc.empty() && sc == m_LastScene); }
    { const char* sc = p_Params.m_SceneResource.c_str(); SetupRun(!sc || IsFrontendScene(sc)); }
    FileLog("LoadScene: '%s' code='%s' bricks=%u (fromLobby=%d)", p_Params.m_SceneResource.c_str(),
            p_Params.m_CodeNameHint.c_str(), (unsigned)p_Params.m_aAdditionalBrickResources.size(), (int)m_LoadingFromLobby);
    if (GhostTrace::Enabled()) {
        GhostTrace::ReadyMark("LOAD START (LoadScene hook)", true);
        GhostTrace::Event("LoadScene scene='%s' code='%s' type='%s' bricks=%u fromLobby=%d", p_Params.m_SceneResource.c_str(), p_Params.m_CodeNameHint.c_str(),
                          p_Params.m_Type.c_str(), (unsigned)p_Params.m_aAdditionalBrickResources.size(), (int)m_LoadingFromLobby);
        unsigned k = 0; for (const auto& b : p_Params.m_aAdditionalBrickResources) GhostTrace::Event("LoadScene brick[%u]='%s'", k++, b.c_str());
    }
    GL::Maps().Tick();
    if (GL::Maps().RealMissionActive() && !IsFrontendScene(p_Params.m_SceneResource.c_str() ? p_Params.m_SceneResource.c_str() : "")) {
        GL::Maps().ApplyLoadScene(p_Params);
        m_RealMissionCoop = true;
        if (GL::kGhostRealMission) {
            m_GhostLite = true;
            if (!GL::GhostPlayerBricksFor(p_Params.m_SceneResource.c_str())) { MaybeSetGameModeNormal(); FileLog("[GR-4] no Ghost Mode bricks -> game mode Normal (mode 2 without vs_race bricks hangs on loading screen, 15:55 run) now id=%d", GameModeId()); }
            FileLog("[GR-1] LoadScene real-mission + Ghost Mode dest=%s ghost-lite ON gamemode id=%d bricks=%u", GL::Maps().DestId(), GameModeId(), (unsigned)p_Params.m_aAdditionalBrickResources.size());
            SetupRole();
        }
        const char* ent = GL::Maps().DestEntranceId();
        if (GL::MissionSpawnEnabled()) {
            SetupStoryStart(p_Params.m_SceneResource.c_str(), "LoadScene");
        } else if (ent && ent[0]) {
            FileLog("[GL-MS] preferred entrance id=%s (B3 default when planning skipped)", ent);
            LevelSyncHdr hx{};
            auto hex = [](char c) -> int {
                if (c >= '0' && c <= '9') return c - '0';
                if (c >= 'a' && c <= 'f') return c - 'a' + 10;
                if (c >= 'A' && c <= 'F') return c - 'A' + 10;
                return -1;
            };
            uint8_t bytes[16]{}; int bi = 0; bool ok = true;
            for (const char* s = ent; *s && bi < 16; ++s) {
                if (*s == '-') continue;
                int hi = hex(*s); int lo = hex(*(s + 1));
                if (hi < 0 || lo < 0) { ok = false; break; }
                bytes[bi++] = (uint8_t)((hi << 4) | lo); ++s;
            }
            if (ok && bi == 16) {
                std::swap(bytes[0], bytes[3]); std::swap(bytes[1], bytes[2]); std::swap(bytes[4], bytes[5]); std::swap(bytes[6], bytes[7]);
                std::memcpy(hx.Entrance, bytes, 16);
                int wr = WriteCtxIdsSeh(&hx);
                FileLog("[GL-MS] entrance write n=%d", wr);
            } else FileLog("[GL-MS] entrance UUID parse failed '%s'", ent);
        }
        m_LastScene = p_Params.m_SceneResource.c_str(); m_LoadSceneUs = NowUs();
    } else {
        m_RealMissionCoop = false; m_SkipRoleKnown = false;
        auto ci = [](const char* h, const char* n) { if (!h) return false; for (; *h; ++h) { size_t i = 0; while (n[i] && h[i] && tolower((unsigned char)h[i]) == tolower((unsigned char)n[i])) ++i; if (!n[i]) return true; } return false; };
        bool gl = ci(p_Params.m_CodeNameHint.c_str(), "ghost mode"); const char* why = gl ? "code name matches versus/multiplayer map marker" : nullptr;
        if (!gl) for (const auto& b : p_Params.m_aAdditionalBrickResources) if (ci(b.c_str(), "versus") || ci(b.c_str(), "vs_race")) { gl = true; why = "versus brick"; break; }
        if (gl != m_GhostLite || gl) FileLog("[GL-12B] LoadScene: ghost-lite %s (%s)", gl ? "ON" : "OFF", why ? why : "no Glacier Link Multiplayer marker");
        m_GhostLite = gl;
        {
            const std::string sc = p_Params.m_SceneResource.c_str() ? p_Params.m_SceneResource.c_str() : "";
            if (GL::kGhostRealMission && !gl && !IsFrontendScene(sc) && GL::LocalGhost::InLobby()) {
                const unsigned added = GL::Maps().AddGhostBricks(p_Params);
                m_RealMissionCoop = true; m_GhostLite = true;
                m_SkipRoleKnown = true; m_SkipOwner = GL::LocalGhost::IsLobbyOwner(); m_HostSkipHeld = 0;
                EnsureStoryDifficulty(true, "LoadScene");
                if (GL::MissionSpawnEnabled()) {
                    FileLog("[GL-MS] story start entrance at LoadScene: %s", WriteSceneDefaultEntrance(sc.c_str()));
                    FileLog("[GL-MS] mission suit at LoadScene: %s", ApplyMissionSuit());
                }
                if (!GL::GhostPlayerBricksFor(sc.c_str())) { MaybeSetGameModeNormal(); FileLog("[GR-4] no Ghost Mode bricks -> game mode Normal (mode 2 without vs_race bricks hangs on loading screen, 15:55 run) now id=%d", GameModeId()); }
                FileLog("[GR-2] lobby mission without gl_dest -> real-mission coop + Ghost Mode (ghost-lite ON) scene='%s' bricks=%u added=%u gamemode id=%d",
                        sc.c_str(), (unsigned)p_Params.m_aAdditionalBrickResources.size(), added, GameModeId());
            }
        }
        m_LastScene = p_Params.m_SceneResource.c_str(); m_LoadSceneUs = NowUs();
    }
    GL::ArmAiHold(m_GhostLite && !IsFrontendScene(m_LastScene)); GL::ArmWalkWait(m_GhostLite && !IsFrontendScene(m_LastScene));
    {
        const std::string scene = p_Params.m_SceneResource.c_str() ? p_Params.m_SceneResource.c_str() : "";
        const bool mission = !IsFrontendScene(scene);
        const int stageNow = (th ? (int)th->GetLoadingStage() : -1);
        if (!mission) {
            RestoreOwnDifficulty();
            if (m_MissionStartDone || GL::LocalGhost::MissionLoadDone())
                FileLog("[GL-16G] frontend LoadScene -> ResetMissionLoadSession (was done scene='%s')",
                        m_MissionStartScene.c_str());
            m_MissionStartDone = false; m_MissionStartScene.clear();
            m_NativeLoadAccepted = false;
            m_StartGameSuppressed = false; m_StartGameLm = nullptr;
            m_LoadWatchStartUs = 0; m_LoadWatchLogged = false;
            GL::LocalGhost::ResetMissionLoadSession();
        }
        if (m_PeerForceLoading || m_ReadyDeferReplaying) {
            FileLog("[GL-16G] LoadScene proceeding (%s) scene='%s' stage=%d",
                    m_PeerForceLoading ? "peer-force" : "replay-after-ACK", scene.c_str(), stageNow);
            if (m_PeerForceLoading) GL::LocalGhost::NotifyLoadStarted();
            if (!m_LoadWatchStartUs) { m_LoadWatchStartUs = NowUs(); m_LoadWatchLogged = false; }
        } else if (mission && !m_LoadingFromLobby) {
            if (m_PeerForceQueued || (m_MissionStartDone && !m_NativeLoadAccepted
                    && stageNow < (int)ESceneLoadingStage::eLoading_ScenePlaying)) {
                FileLog("[GL-16G] preferring NATIVE LoadScene (drop force) scene='%s' stage=%d queued=%d done=%d",
                        scene.c_str(), stageNow, (int)m_PeerForceQueued, (int)m_MissionStartDone);
                m_PeerForceQueued = false;
                m_NativeLoadAccepted = true;
                m_MissionStartDone = true;
                m_MissionStartScene = scene;
                GL::LocalGhost::MarkMissionLoadDone("native-preferred");
                if (!m_LoadWatchStartUs) { m_LoadWatchStartUs = NowUs(); m_LoadWatchLogged = false; }
                GL::LocalGhost::OnSceneLoad();
            } else if (m_NativeLoadAccepted || (m_MissionStartDone
                    && stageNow >= (int)ESceneLoadingStage::eLoading_ScenePlaying)) {
                FileLog("[GL-16G] LoadScene SWALLOWED (duplicate after accepted/playing) scene='%s' stage=%d native=%d",
                        scene.c_str(), stageNow, (int)m_NativeLoadAccepted);
                return HookResult<bool>(HookAction::Return(), true);
            } else if ((m_GhostLite || m_RealMissionCoop) && GL::LocalGhost::InLobby() && !m_RestartStay) {
                if (!m_ReadyDeferPending) {
                    m_ReadyDeferPending = true;
                    m_ReadyDeferBeginUs = NowUs();
                    m_ReadyDeferAtUs = m_ReadyDeferBeginUs + 3000000;
                    m_ReadyDeferCtx = th;
                    m_ReadyDeferScene = scene;
                    m_ReadyDeferType = p_Params.m_Type.c_str() ? p_Params.m_Type.c_str() : "";
                    if (m_ReadyDeferType.empty()) m_ReadyDeferType = m_RealMissionCoop ? "mission" : "vsrace";
                    m_ReadyDeferCode = p_Params.m_CodeNameHint.c_str() ? p_Params.m_CodeNameHint.c_str() : "";
                    m_ReadyDeferBricks.clear();
                    for (const auto& b : p_Params.m_aAdditionalBrickResources)
                        m_ReadyDeferBricks.push_back(b.c_str() ? b.c_str() : "");
                    m_ReadyDeferStartGame = p_Params.m_bStartGame;
                    LevelSyncHdr ctx{}; ReadContractCtxSeh(&ctx);
                    m_ReadyDeferContract = ctx.ContractId; m_ReadyDeferLocation = ctx.LocationId;
                    GL::LocalGhost::StartSceneInfo info;
                    info.scene = m_ReadyDeferScene; info.type = m_ReadyDeferType; info.code = m_ReadyDeferCode;
                    info.bricks = m_ReadyDeferBricks; info.startGame = m_ReadyDeferStartGame;
                    info.contractId = m_ReadyDeferContract; info.locationId = m_ReadyDeferLocation;
                    GL::LocalGhost::BeginStartHandshake(info);
                    if (!GL::LocalGhost::IsLobbyOwner()) {
                        if (m_Transport) m_Transport->Flush();
                        m_ReadyDeferPending = false; m_ReadyDeferCtx = nullptr;
                        FileLog("[GL-16G] READY: '%s' loads at once here (this copy joined the lobby)", scene.c_str());
                        m_MissionStartDone = true; m_MissionStartScene = scene; m_NativeLoadAccepted = true;
                        GL::LocalGhost::MarkMissionLoadDone("joined");
                        if (!m_LoadWatchStartUs) { m_LoadWatchStartUs = NowUs(); m_LoadWatchLogged = false; }
                        GL::LocalGhost::OnSceneLoad();
                    } else if (m_LoadHoldInline) {
                        const uint64_t t0 = NowUs();
                        for (;;) {
                            GL::LocalGhost::TickStartHandshake();
                            const uint64_t dt = NowUs() - t0;
                            if ((GL::LocalGhost::StartHandshakeAcked() && dt >= 400000) || dt >= 3000000) break;
                            Sleep(5);
                        }
                        m_ReadyDeferPending = false; m_ReadyDeferCtx = nullptr;
                        FileLog("[GL-16G] READY-WAIT: '%s' peer %s after %llu ms -> native LoadScene continues (no replay)", scene.c_str(),
                                GL::LocalGhost::StartHandshakeAcked() ? "ACKed" : "did not ACK (3 s timeout)", (unsigned long long)((NowUs() - t0) / 1000));
                        m_MissionStartDone = true; m_MissionStartScene = scene; m_NativeLoadAccepted = true;
                        GL::LocalGhost::MarkMissionLoadDone("ready-wait");
                        if (!m_LoadWatchStartUs) { m_LoadWatchStartUs = NowUs(); m_LoadWatchLogged = false; }
                        GL::LocalGhost::OnSceneLoad();
                    } else {
                        FileLog("[GL-16G] READY-HOLD: holding '%s' type='%s' bricks=%u contract='%s' until peer ACK+flush (timeout 3s) owner=%d",
                                scene.c_str(), m_ReadyDeferType.c_str(), (unsigned)m_ReadyDeferBricks.size(),
                                m_ReadyDeferContract.c_str(), (int)GL::LocalGhost::IsLobbyOwner());
                        return HookResult<bool>(HookAction::Return(), true);
                    }
                } else {
                    FileLog("[GL-16G] READY-HOLD: re-entrant LoadScene swallowed (still awaiting ACK)");
                    return HookResult<bool>(HookAction::Return(), true);
                }
            } else {
                m_NativeLoadAccepted = true;
                m_MissionStartDone = true;
                m_MissionStartScene = scene;
                GL::LocalGhost::MarkMissionLoadDone("native-LoadScene");
                if (!m_LoadWatchStartUs) { m_LoadWatchStartUs = NowUs(); m_LoadWatchLogged = false; }
                GL::LocalGhost::OnSceneLoad();
            }
        } else {
            GL::LocalGhost::OnSceneLoad();
        }
        if (m_PeerForceLoading || m_ReadyDeferReplaying)
            GL::LocalGhost::OnSceneLoad();
    }
    const bool s_FromLobby = m_LoadingFromLobby;
    m_LoadingFromLobby = false;
    m_ClientLoadSeenUs = NowUs(); m_SceneLoadStartUs = m_ClientLoadSeenUs; m_IntroGateLogged = false;
    if (s_FromLobby || (m_Transport && !m_Transport->IsHost())) return HookResult<bool>(HookAction::Continue());
    LevelSyncHdr hdr{}; hdr.LoadSeq = ++m_HostLoadSeq;
    hdr.HaveCtx = (uint8_t)ReadContractCtxSeh(&hdr);
    FileLog("LoadScene: host load #%u contract='%s' location='%s' ctx=%d", hdr.LoadSeq, hdr.ContractId, hdr.LocationId, (int)hdr.HaveCtx);
    std::vector<uint8_t> b((const uint8_t*)&hdr, (const uint8_t*)&hdr + sizeof(hdr));
    const size_t s_Off = b.size();
    b.push_back(0); b.push_back(p_Params.m_bStartGame ? 1 : 0);
    auto add = [&](const ZString& z) { b.insert(b.end(), z.c_str(), z.c_str() + z.size()); b.push_back(0); };
    add(p_Params.m_SceneResource); add(p_Params.m_Type); add(p_Params.m_CodeNameHint);
    uint8_t n = 0;
    for (const ZString& z : p_Params.m_aAdditionalBrickResources) {
        if (b.size() + z.size() + 1 > 1250 || n == 255) { FileLog("LoadScene: brick list truncated at %u", n); break; }
        add(z); ++n;
    }
    b[s_Off] = n;
    { std::lock_guard l(m_Mutex); m_HostSceneMsg.swap(b); m_LastSceneMsgTxUs = 0; }
    return HookResult<bool>(HookAction::Continue());
}

static void SentinelPath(char* out, size_t n) {
    char p[MAX_PATH]; DWORD k = GetModuleFileNameA(nullptr, p, MAX_PATH); while (k && p[k-1] != '\\' && p[k-1] != '/') --k; p[k] = 0;
    sprintf_s(out, n, "%sGlacierLink_follow_inflight.txt", p);
}
static void SentinelSet(bool on) {
    char f[MAX_PATH + 64]; SentinelPath(f, sizeof(f));
    if (on) { FILE* fp = nullptr; if (fopen_s(&fp, f, "w") == 0 && fp) { fputs("auto-follow load in flight\n", fp); fclose(fp); } }
    else DeleteFileA(f);
}
static bool SentinelExists() { char f[MAX_PATH + 64]; SentinelPath(f, sizeof(f)); return GetFileAttributesA(f) != INVALID_FILE_ATTRIBUTES; }
static int CallLoadSceneSeh(ZEntitySceneContext* c, SSceneInitParameters* p) {
    __try { c->LoadScene(*p); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

void GlacierLink::RequestFollowLoad(const char* why) {
    sprintf_s(m_PromptText, "Host is playing %s%s%s - start it from the game menu.",
              m_LobbyCode.empty() ? m_LobbyScene.c_str() : m_LobbyCode.c_str(),
              m_LobbyCtx.ContractId[0] ? ", contract " : "", m_LobbyCtx.ContractId);
    {
        m_FollowPrompt = true;
        sprintf_s(m_FollowStatus, "prompt shown (%s; auto raw load %s)", why, m_FollowDisabled ? "DISABLED after crash" : "off");
        FileLog("follow: %s -> on-screen prompt only (autoRaw=%d disabled=%d)", why, (int)m_AutoRawLoad, (int)m_FollowDisabled);
        return;
    }

}

void GlacierLink::TickLobby(uint64_t now) {
    if (!m_Transport || m_Transport->State() != LinkState::Connected) return;
    if (m_Transport->IsHost()) {
        std::vector<uint8_t> b; { std::lock_guard l(m_Mutex); if (now - m_LastSceneMsgTxUs < 2000000) return; b = m_HostSceneMsg; m_LastSceneMsgTxUs = now; }
        if (!b.empty()) SendPacket(PacketType::SceneLoad, b.data(), b.size(), true);
        return;
    }
    if (m_LobbyLoadAtUs && now - m_LobbyLoadAtUs > 30000000) {
        const bool ok = CurrentSceneHash() == Fnv1a64Lower(m_LobbyScene.c_str(), m_LobbyScene.size());
        FileLog("lobby: 30 s after LoadScene: %s (stage=%d)", ok ? "in host scene" : "FAILED - not in host scene, start mission manually",
                Globals::Hitman5Module && Globals::Hitman5Module->m_pEntitySceneContext ? (int)Globals::Hitman5Module->m_pEntitySceneContext->GetLoadingStage() : -1);
        m_LobbyLoadAtUs = 0;
    }
    const bool s_Idle = Globals::Hitman5Module && Globals::Hitman5Module->m_pEntitySceneContext &&
        Globals::Hitman5Module->m_pEntitySceneContext->GetLoadingStage() == ESceneLoadingStage::eLoading_ScenePlaying;
    const bool s_InHostScene = CurrentSceneHash() == Fnv1a64Lower(m_LobbyScene.c_str(), m_LobbyScene.size());
    if (m_FollowDeadlineUs) {
        if (m_ClientLoadSeenUs > m_FollowStartUs) { FileLog("follow: contract start produced LoadScene after %.1f s", (m_ClientLoadSeenUs - m_FollowStartUs) / 1e6); m_FollowDeadlineUs = 0; strcpy_s(m_FollowStatus, "loading via contract start"); }
        else if (now > m_FollowDeadlineUs) {
            m_FollowDeadlineUs = 0;
            FileLog("follow: FAILED contract start (no LoadScene in 20 s) -> raw LoadScene fallback");
            strcpy_s(m_FollowStatus, "contract start failed -> raw scene load");
            if (s_Idle && !s_InHostScene) RequestFollowLoad("contract start timeout");
        }
        return;
    }
    if (!m_LobbyHave || m_LobbySeq == m_LobbyDoneSeq) {
        m_LobbyLoadOnce = false;
        return;
    }
    if (m_LobbyFirstMsg && s_InHostScene) { m_LobbyFirstMsg = false; m_LobbyDoneSeq = m_LobbySeq; strcpy_s(m_FollowStatus, "already in host scene"); return; }
    m_LobbyFirstMsg = false;
    if (s_InHostScene) { m_FollowPrompt = false; }
    if (!(m_AutoLoad || m_LobbyLoadOnce) || !s_Idle || now < m_FollowRetryAtUs) return;
    m_LobbyDoneSeq = m_LobbySeq;
    const bool s_Contract = m_LobbyCtx.HaveCtx && m_LobbyCtx.ContractId[0] && !IsFrontendScene(m_LobbyScene);
    FileLog("follow: host load #%u -> %s", m_LobbySeq, s_Contract ? "contract start (ZContractStartEntity)" : "raw LoadScene (menu/no contract)");
    bool s_InMenu = false;
    if (auto* c = Globals::Hitman5Module ? Globals::Hitman5Module->m_pEntitySceneContext : nullptr)
        s_InMenu = IsFrontendScene(std::string(c->m_SceneInitParameters.m_SceneResource.c_str(), c->m_SceneInitParameters.m_SceneResource.size()));
    if (s_Contract && s_InMenu && !m_FollowDisabled && PlanningController()) {
        m_PendingPlanStart = true; m_FollowStartUs = now; m_FollowDeadlineUs = now + 30000000; m_LobbyLoadRequested = true;
        sprintf_s(m_FollowStatus, "starting contract %s via planning controller", m_LobbyCtx.ContractId);
    } else if (s_Contract && !s_InMenu) {
        RequestFollowLoad("not in main menu (return to menu, then it auto-starts)"); m_LobbyDoneSeq = m_LobbySeq - 1; m_FollowRetryAtUs = now + 2000000;
    } else if (s_Contract && !PlanningController()) {
        RequestFollowLoad("planning controller not seen yet (open any mission's planning page once)"); m_LobbyDoneSeq = m_LobbySeq - 1; m_FollowRetryAtUs = now + 2000000;
    } else if (false) {
        m_FollowStartUs = now; m_FollowDeadlineUs = now + 20000000; m_LobbyLoadRequested = true;
        sprintf_s(m_FollowStatus, "starting contract %s", m_LobbyCtx.ContractId);
    } else {
        RequestFollowLoad(s_Contract ? "contract start unavailable" : "menu/no contract");
    }
}

static int CallClearSceneSeh(ZEntitySceneContext* c, bool full) {
    __try { c->ClearScene(full); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static int WriteContractStringsSeh(const char* contract, const char* location, const char* scene) {
    __try {
        ZContractsManager* cm = Globals::ContractsManager; if (!cm) return 0;
        int n = 0;
        if (scene && scene[0]) { cm->m_contractContext.m_sScene = ZString::AllocateFromCStr(scene); ++n; }
        if (location && location[0]) { cm->m_contractContext.m_sLocationId = ZString::AllocateFromCStr(location); ++n; }
        if (contract && contract[0]) { cm->m_contractContext.m_sContractId = ZString::AllocateFromCStr(contract); ++n; }
        return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}

static int CallStartGameSeh(ZLevelManager* lm) {
    if (!lm || !Hooks::ZLevelManager_StartGame) return -1;
    __try { Hooks::ZLevelManager_StartGame->Call(lm); return 1; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

void GlacierLink::TickReadyDefer(uint64_t now) {
    GL::LocalGhost::TickStartHandshake();
    { auto* c = Globals::Hitman5Module ? Globals::Hitman5Module->m_pEntitySceneContext : nullptr; GL::WalkWaitStage(c ? (int)c->GetLoadingStage() : -1, (int)ESceneLoadingStage::eLoading_ScenePlaying); }

    if (m_LoadWatchStartUs && !m_LoadWatchLogged) {
        auto* ctx = Globals::Hitman5Module ? Globals::Hitman5Module->m_pEntitySceneContext : nullptr;
        const int st = ctx ? (int)ctx->GetLoadingStage() : -1;
        if (st >= (int)ESceneLoadingStage::eLoading_ScenePlaying) {
            FileLog("[GL-16G] LOAD-WATCHDOG: reached ScenePlaying stage=%d after %llu us",
                    st, (unsigned long long)(now - m_LoadWatchStartUs));
            m_LoadWatchStartUs = 0;
        } else if (now - m_LoadWatchStartUs >= 30000000ull) {
            m_LoadWatchLogged = true;
            FileLog("[GL-16G] LOAD-WATCHDOG: still loading after 30s stage=%d scene='%s' native=%d done=%d startGameSuppressed=%d readyHold=%d forceQ=%d",
                    st, m_MissionStartScene.c_str(), (int)m_NativeLoadAccepted, (int)m_MissionStartDone,
                    (int)m_StartGameSuppressed, (int)m_ReadyDeferPending, (int)m_PeerForceQueued);
            FileLog("[GL-SP] spawn patch at watchdog: %s", GL::MissionSpawnPatchStatus());
            SpawnListTick(now, "load watchdog");
        }
    }

    {
        GL::LocalGhost::StartSceneInfo force{};
        if (GL::LocalGhost::TakePeerForceStart(force)) {
            if (m_NativeLoadAccepted || m_MissionStartDone || GL::LocalGhost::MissionLoadDone()) {
                FileLog("[GL-16G] peer-force: IGNORE (native/mission already accepted)");
            } else if (m_ReadyDeferPending) {
                FileLog("[GL-16G] peer-force: already holding our own LoadScene, skip force");
            } else if (!IsFrontendScene(m_LastScene) && !m_LastScene.empty()) {
                FileLog("[GL-16G] peer-force: IGNORE (current scene already mission '%s')", m_LastScene.c_str());
                GL::LocalGhost::MarkMissionLoadDone("already-on-mission");
            } else {
                m_PeerForceInfo = std::move(force);
                m_PeerForceQueued = true;
                m_PeerForceAtUs = now + 2500000;
                m_PeerForceAttempts = 0;
                FileLog("[GL-16G] peer-force: queued as FALLBACK in 2.5 s (prefer native LoadScene)");
            }
        }
    }
    if (m_PeerForceQueued && now >= m_PeerForceAtUs) {
        m_PeerForceQueued = false;
        if (m_NativeLoadAccepted || m_MissionStartDone || GL::LocalGhost::MissionLoadDone()) {
            FileLog("[GL-16G] peer-force: abort fire (native/mission already accepted)");
        } else if (!Globals::Hitman5Module || !Globals::Hitman5Module->m_pEntitySceneContext) {
            FileLog("[GL-16G] peer-force: abort (no scene context)");
        } else if (!IsFrontendScene(m_LastScene) && !m_LastScene.empty()) {
            FileLog("[GL-16G] peer-force: abort fire (already on mission '%s')", m_LastScene.c_str());
            GL::LocalGhost::MarkMissionLoadDone("already-on-mission-fire");
        } else {
            auto* ctx = Globals::Hitman5Module->m_pEntitySceneContext;
            if (m_PeerForceInfo.type.empty()) m_PeerForceInfo.type = "vsrace";
            const int wrote = WriteContractStringsSeh(m_PeerForceInfo.contractId.c_str(),
                m_PeerForceInfo.locationId.c_str(), m_PeerForceInfo.scene.c_str());
            FileLog("[GL-16G] peer-force FALLBACK: contract ctx write=%d contract='%s' location='%s'",
                wrote, m_PeerForceInfo.contractId.c_str(), m_PeerForceInfo.locationId.c_str());
            const int cleared = CallClearSceneSeh(ctx, false);
            FileLog("[GL-16G] peer-force FALLBACK: ClearScene(false) %s", cleared ? "ok" : "FAULTED");
            if (!m_LobbyParams) m_LobbyParams = new SSceneInitParameters{};
            SSceneInitParameters& p = *m_LobbyParams;
            p.m_SceneResource = ZString::AllocateFromCStr(m_PeerForceInfo.scene.c_str());
            p.m_Type = ZString::AllocateFromCStr(m_PeerForceInfo.type.c_str());
            p.m_CodeNameHint = ZString::AllocateFromCStr(m_PeerForceInfo.code.c_str());
            p.m_aAdditionalBrickResources.clear();
            for (const auto& br : m_PeerForceInfo.bricks)
                p.m_aAdditionalBrickResources.push_back(ZString::AllocateFromCStr(br.c_str()));
            p.m_bStartGame = m_PeerForceInfo.startGame;
            FileLog("[GL-16G] peer-force FALLBACK: LoadScene '%s' type='%s' bricks=%u startGame=%d attempt=%d",
                m_PeerForceInfo.scene.c_str(), m_PeerForceInfo.type.c_str(),
                (unsigned)m_PeerForceInfo.bricks.size(), (int)m_PeerForceInfo.startGame,
                m_PeerForceAttempts + 1);
            m_PeerForceLoading = true;
            m_LoadingFromLobby = true;
            const int ok = CallLoadSceneSeh(ctx, &p);
            m_PeerForceLoading = false;
            FileLog("[GL-16G] peer-force FALLBACK: LoadScene %s (stage=%d)", ok ? "ok" : "FAULTED",
                ctx ? (int)ctx->GetLoadingStage() : -1);
            if (ok) {
                m_MissionStartDone = true;
                m_MissionStartScene = m_PeerForceInfo.scene;
                GL::LocalGhost::MarkMissionLoadDone("peer-force-fallback-ok");
                if (!m_LoadWatchStartUs) { m_LoadWatchStartUs = now; m_LoadWatchLogged = false; }
            } else if (m_PeerForceAttempts < 1) {
                m_PeerForceAttempts++;
                m_PeerForceQueued = true;
                m_PeerForceAtUs = now + 100000;
                FileLog("[GL-16G] peer-force FALLBACK: scheduling one retry (no ClearScene)");
            } else if (!m_PeerForceInfo.contractId.empty()) {
                FileLog("[GL-16G] peer-force FALLBACK: ZContractStartEntity('%s')", m_PeerForceInfo.contractId.c_str());
                const bool started = StartContractViaEntity(m_PeerForceInfo.contractId.c_str());
                FileLog("[GL-16G] peer-force FALLBACK: contract-start %s", started ? "called" : "FAILED");
                if (started) {
                    m_MissionStartDone = true;
                    m_MissionStartScene = m_PeerForceInfo.scene;
                    GL::LocalGhost::MarkMissionLoadDone("peer-force-contract");
                    if (!m_LoadWatchStartUs) { m_LoadWatchStartUs = now; m_LoadWatchLogged = false; }
                }
            }
        }
    }

    if (GL::LocalGhost::PeerLoadStarted())
        FileLog("[GL-16G] peer reported LoadScene started");

    if (!m_ReadyDeferPending) return;

    const bool acked = GL::LocalGhost::StartHandshakeAcked();
    const bool timedOut = now >= m_ReadyDeferAtUs;
    const bool minFlush = acked && (now - m_ReadyDeferBeginUs) >= 400000;
    if (!timedOut && !minFlush) return;

    m_ReadyDeferPending = false;
    if (!Globals::Hitman5Module || !Globals::Hitman5Module->m_pEntitySceneContext) {
        FileLog("[GL-16G] READY-HOLD: abort release (no scene context)"); m_ReadyDeferCtx = nullptr; return;
    }
    if (!m_LobbyParams) m_LobbyParams = new SSceneInitParameters{};
    SSceneInitParameters& p = *m_LobbyParams;
    p.m_SceneResource = ZString::AllocateFromCStr(m_ReadyDeferScene.c_str());
    p.m_Type = ZString::AllocateFromCStr(m_ReadyDeferType.empty() ? "vsrace" : m_ReadyDeferType.c_str());
    p.m_CodeNameHint = ZString::AllocateFromCStr(m_ReadyDeferCode.c_str());
    p.m_aAdditionalBrickResources.clear();
    for (const auto& br : m_ReadyDeferBricks) p.m_aAdditionalBrickResources.push_back(ZString::AllocateFromCStr(br.c_str()));
    p.m_bStartGame = m_ReadyDeferStartGame;
    FileLog("[GL-16G] READY-HOLD: releasing LoadScene '%s' (%u bricks) reason=%s elapsed=%llu us startGameSuppressed=%d",
            m_ReadyDeferScene.c_str(), (unsigned)m_ReadyDeferBricks.size(),
            timedOut && !acked ? "timeout-3s" : (acked ? "peer-ACK+flush" : "timeout-3s"),
            (unsigned long long)(now - m_ReadyDeferBeginUs), (int)m_StartGameSuppressed);
    m_ReadyDeferReplaying = true;
    const int ok = CallLoadSceneSeh(Globals::Hitman5Module->m_pEntitySceneContext, &p);
    m_ReadyDeferReplaying = false;
    m_ReadyDeferCtx = nullptr;
    const int st = Globals::Hitman5Module->m_pEntitySceneContext
        ? (int)Globals::Hitman5Module->m_pEntitySceneContext->GetLoadingStage() : -1;
    FileLog("[GL-16G] READY-HOLD: LoadScene %s (stage=%d)", ok ? "ok" : "FAULTED", st);
    if (ok) {
        m_MissionStartDone = true;
        m_MissionStartScene = m_ReadyDeferScene;
        m_NativeLoadAccepted = true;
        GL::LocalGhost::MarkMissionLoadDone("ready-hold-ok");
        if (!m_LoadWatchStartUs) { m_LoadWatchStartUs = now; m_LoadWatchLogged = false; }
    }
    if (m_StartGameSuppressed && m_StartGameLm) {
        ZLevelManager* lm = m_StartGameLm;
        m_StartGameSuppressed = false;
        m_StartGameLm = nullptr;
        FileLog("[GL-16G] READY-HOLD: replaying suppressed StartGame (lm=%p)", (void*)lm);
        m_StartGameReplaying = true;
        const int sg = CallStartGameSeh(lm);
        m_StartGameReplaying = false;
        FileLog("[GL-16G] READY-HOLD: StartGame replay %s", sg > 0 ? "ok" : (sg == 0 ? "FAULTED" : "no-hook"));
    } else if (m_StartGameSuppressed) {
        m_StartGameSuppressed = false;
        FileLog("[GL-16G] READY-HOLD: StartGame was suppressed but lm=null, cannot replay");
    }
}

void GlacierLink::LobbyLoadNow() {
    FileLog("lobby: raw LoadScene is disabled (unsafe)"); return;
    if (!m_LobbyHave || !Globals::Hitman5Module || !Globals::Hitman5Module->m_pEntitySceneContext) return;
    m_LobbyLoadRequested = true; m_LobbyLoadOnce = false;
    if (!m_LobbyParams) m_LobbyParams = new SSceneInitParameters{};
    SSceneInitParameters& p = *m_LobbyParams;
    p.m_SceneResource = ZString::AllocateFromCStr(m_LobbyScene.c_str());
    p.m_Type = ZString::AllocateFromCStr(m_LobbyType.c_str());
    p.m_CodeNameHint = ZString::AllocateFromCStr(m_LobbyCode.c_str());
    p.m_aAdditionalBrickResources.clear();
    for (const auto& br : m_LobbyBricks) p.m_aAdditionalBrickResources.push_back(ZString::AllocateFromCStr(br.c_str()));
    p.m_bStartGame = m_LobbyStartGame;
    FileLog("lobby: client raw LoadScene('%s', %u bricks)", m_LobbyScene.c_str(), (unsigned)m_LobbyBricks.size());
    m_LoadingFromLobby = true; m_LobbyLoadAtUs = NowUs(); m_LobbyDoneSeq = m_LobbySeq;
    SentinelSet(true); m_SentinelSetUs = NowUs();
    if (!CallLoadSceneSeh(Globals::Hitman5Module->m_pEntitySceneContext, &p)) {
        m_FollowDisabled = true; m_LoadingFromLobby = false; FileLog("lobby: LoadScene FAULTED (SEH) -> auto-follow disabled"); RequestFollowLoad("raw load faulted"); return;
    }
    FileLog("lobby: LoadScene call returned (stage now %d)", (int)Globals::Hitman5Module->m_pEntitySceneContext->GetLoadingStage());
}

DEFINE_PLUGIN_DETOUR(GlacierLink, bool, OnFireProjectiles, ZHM5ItemWeapon* th, bool bMayStartSound) {
    if (!GL::WeaponReplayInProgress())
        GL::WeaponReplayOnLocalFire(th, bMayStartSound, [this](PacketType t, const void* p, size_t n, bool r) { SendPacket(t, p, n, r); });
    return HookResult<bool>(HookAction::Continue());
}

static int ClassifyLookAction(const char* n) {
    if (!n) return 0;
    char l[64]; size_t i = 0; for (; n[i] && i < 63; ++i) l[i] = (char)tolower((unsigned char)n[i]); l[i] = 0;
    if (strstr(l, "mouse") || strstr(l, "pos")) return 0;
    if (!strstr(l, "look")) return 0;
    if (strstr(l, "horiz")) return 1;
    if (strstr(l, "vert")) return 2;
    return 0;
}
DEFINE_PLUGIN_DETOUR(GlacierLink, float, OnInputAnalog, ZInputAction* th, int32_t controllerId) {
    const float v = Hooks::ZInputAction_Analog->CallOriginal(th, controllerId);
    if (GL::LocalDowned() && GL::DownedCameraActive() && th && (v > 0.0005f || v < -0.0005f)) {
        const char* nm = nullptr; __try { nm = th->m_szName; } __except (EXCEPTION_EXECUTE_HANDLER) {}
        static const char* s_Seen[64]; static int s_N = 0; bool seen = false;
        for (int i = 0; i < s_N; ++i) if (s_Seen[i] == nm) { seen = true; break; }
        if (!seen && s_N < 64) { s_Seen[s_N++] = nm; FileLog("[GL-DN] analog action while downed: '%s' = %.4f (look axis %d)", nm ? nm : "?", v, ClassifyLookAction(nm)); }
        const int axis = ClassifyLookAction(nm);
        if (axis) m_AnalogKbm = nm && strstr(nm, "KBM") != nullptr;
        if (axis == 1) m_AnalogYaw = v; else if (axis == 2) m_AnalogPitch = v;
        if (axis || strstr(nm ? nm : "", "MouseMotion")) return HookResult<float>(HookAction::Return(), 0.f);
    }
    return HookResult<float>(HookAction::Return(), v);
}

DEFINE_PLUGIN_DETOUR(GlacierLink, bool, OnActorYouGotHit, IBaseCharacter* th, const SHitInfo& hitInfo) {
    if (GL::WeaponReplayBlockNpcHit(&hitInfo)) return HookResult<bool>(HookAction::Return(), false);
    if (m_NpcSyncOn && th) GL::NpcSyncTouched(static_cast<ZActor*>(static_cast<ZHM5BaseCharacter*>(th)), true, "hit in this game");
    return HookResult<bool>(HookAction::Continue());
}

DEFINE_PLUGIN_DETOUR(GlacierLink, void, OnClearScene, ZEntitySceneContext* th, bool p_KeepLoaded) {
    FileLog("ClearScene(%s): resetting remote player state", p_KeepLoaded ? "restart in place" : "unload");
    m_RestartInPlace = p_KeepLoaded && (m_RestartInPlace || m_RealMissionCoop);
    if (m_ReadyDeferPending) { FileLog("[GL-16G] READY-HOLD: cleared on ClearScene"); m_ReadyDeferPending = false; m_ReadyDeferCtx = nullptr; }
    if (m_NativeLoadAccepted || m_MissionStartDone) {
        FileLog("[GL-16G] ClearScene after an accepted mission load -> reload/restart: load session reset so the next LoadScene is not swallowed");
        m_MissionStartDone = false; m_MissionStartScene.clear(); m_NativeLoadAccepted = false;
        m_PeerForceQueued = false; m_LoadWatchStartUs = 0; m_LoadWatchLogged = false;
        GL::LocalGhost::ResetMissionLoadSession();
    }
    GL::RestartKeepArm(m_RealMissionCoop && GL::LocalGhost::InLobby());
    GL::LocalGhost::OnSceneLoad();
    if (GhostTrace::Enabled()) { GhostTrace::Event("ClearScene keep=%d", (int)p_KeepLoaded); s_GtDumpAtUs = 0; GhostTrace::ActorsBegin(); GhostTrace::ActorsEnd(); }
    GhostTrace::ResetGhostCapture(); m_GfAspect = 0; m_GfMatOk = false; m_GhostFollowActive = false;
    GL::Ghost().OnClearScene();
    GL::SharedWorldClearScene(); GL::SequenceClear(); GL::Parity().OnClearScene(); GL::Events().OnClearScene(); GL::StoryOnClearScene();
    GL::ObjectivesBarOnClearScene();
    GL::DownedLeaveLevel("the level is cleared"); GL::SetDownedHold(false); GL::ResetDowned(); GL::ReviveActionReset(); m_PeerDowned = m_SentDowned = false; GL::NpcSyncPeerDowned(false); GL::GhostFallClear();
    GL::WeaponReplayOnClearScene(); GL::BreakablesOnClearScene(); GL::CrowdOnClearScene(); GL::ItemSyncOnClearScene(); GL::LoadoutOnClearScene(); GL::AiWakeOnClearScene(); GL::NpcSyncOnClearScene(); GL::NpcVoiceClear(); GL::NpcBrainOnClearScene();
    m_SpawnOffsetDone = m_SawIntro = false; m_DefaultEntranceSet = m_MissionSuitSet = false;
    m_AiResends = 0; m_SawIntroForAi = false;
    FinishPinRecording("scene cleared");
    GL::Maps().OnClearScene();
    m_RealMissionCoop = false;
    if (m_AutoLinked) { FileLog("[GL-12B] ClearScene: closing the auto ghost-lite link (re-opens in the next Glacier Link Multiplayer map)"); std::lock_guard l(m_Mutex); m_Pending = Pending::Close; m_AutoLinked = false; }
    m_AutoLinkTryUs = 0; m_AutoLinkTries = 0;
    m_LocalReadySinceUs = 0; m_SyncReady = false;
    if (m_Transport) { SceneStatePayload p{}; p.Run = GL::RestartRun(); SendPacket(PacketType::SceneState, &p, sizeof(p), true); }
    { std::lock_guard l(m_Mutex); m_SnapshotCount = 0; }
    return HookResult<void>(HookAction::Continue());
}

void GlacierLink::OnDrawMenu() {}

DEFINE_PLUGIN_DETOUR(GlacierLink, void, OnKeyboardUpdate, ZKeyboardWindows* th, bool a2) {
    static uint64_t s_BackUntil = 0; const uint64_t t = GetTickCount64();
    if (t < m_RoomTypingUntil) {
        const SHORT back = GetAsyncKeyState(VK_BACK);
        if (back) s_BackUntil = t + 250;
        if (t < s_BackUntil) return HookResult<void>(HookAction::Return());
    }
    return HookResult<void>(HookAction::Continue());
}

static int GameDialogs() {
    __try { const int n = *(const volatile int*)((const uint8_t*)GetModuleHandleA(nullptr) + 0x3166c48_rva); return n > 0 && n < 64 ? n : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}

void GlacierLink::OnDrawUI(bool p_HasFocus) {
    if (!g_SupportedGame) return;
    char t[96] = {}; const GL::Leave::Why left = m_Leave.why;
    if (left != GL::Leave::Why::None) strcpy_s(t, left == GL::Leave::Why::Left ? "The other player left. Returning to the main menu." : "Connection to the other player lost. Returning to the main menu.");
    else if (const char* exit = m_GhostLite && m_StateCache == LinkState::Connected ? GL::Ghost().ExitText() : nullptr) strcpy_s(t, exit);
    if (t[0]) {
        auto* d = ImGui::GetForegroundDrawList(); const ImVec2 v = ImGui::GetIO().DisplaySize; const float s = v.y / 36.f;
        const ImVec2 w = ImGui::GetFont()->CalcTextSizeA(s, FLT_MAX, 0.f, t); const float x = (v.x - w.x) / 2, y = v.y * .14f;
        d->AddRectFilled({ x - s, y - s * .5f }, { x + w.x + s, y + w.y + s * .5f }, IM_COL32(12, 12, 14, 205)); d->AddRectFilled({ x - s, y - s * .5f }, { x - s + 4, y + w.y + s * .5f }, IM_COL32(220, 30, 40, 255));
        d->AddText(ImGui::GetFont(), s, { x, y }, IM_COL32_WHITE, t);
    }
    GL::Perf::Scope perf_(GL::Perf::Ui);
    if (m_RevivePrompt && !m_ReviveNativeActive) {
        const ImGuiIO& io = ImGui::GetIO();
        ImVec2 anchor(io.DisplaySize.x * 0.56f, io.DisplaySize.y * 0.55f);
        { SVector2 sp; if (SDK()->WorldToScreen(SVector3(m_GfLastPos[0], m_GfLastPos[1], m_GfLastPos[2] + 0.9f), sp)
                           && sp.x > 0.f && sp.y > 0.f && sp.x < io.DisplaySize.x && sp.y < io.DisplaySize.y) anchor = ImVec2(sp.x, sp.y); }
        ImGui::SetNextWindowPos(anchor, ImGuiCond_Always, ImVec2(0.f, 0.5f));
        ImGui::SetNextWindowBgAlpha(0.f);
        if (ImGui::Begin("##glrevive", nullptr, ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav)) {
            ImDrawList* dl = ImGui::GetWindowDrawList();
            const ImVec2 p = ImGui::GetCursorScreenPos(); const float box = 34.f;
            dl->AddRectFilled(p, ImVec2(p.x + box, p.y + box), IM_COL32(20, 20, 20, 190), 4.f);
            dl->AddRect(p, ImVec2(p.x + box, p.y + box), IM_COL32(255, 255, 255, 230), 4.f, 0, 2.f);
            const ImVec2 ts = ImGui::CalcTextSize("E");
            dl->AddText(ImVec2(p.x + (box - ts.x) * 0.5f, p.y + (box - ts.y) * 0.5f), IM_COL32(255, 255, 255, 255), "E");
            dl->AddLine(ImVec2(p.x + box + 10.f, p.y + 4.f), ImVec2(p.x + box + 10.f, p.y + box - 4.f), IM_COL32(255, 255, 255, 200), 2.f);
            ImGui::Dummy(ImVec2(box + 20.f, box));
            ImGui::SameLine(0.f, 0.f);
            ImGui::SetCursorScreenPos(ImVec2(p.x + box + 20.f, p.y + (box - ImGui::GetTextLineHeight()) * 0.5f));
            ImGui::TextColored(ImVec4(1, 1, 1, 1), "Revive player");
        }
        ImGui::End();
    }
    const int action=GL::LocalGhost::RoomAction();
    const auto lobby=GL::LocalGhost::CurrentLobbyId();
    std::lock_guard lock(m_Mutex);
    if(!action || !lobby){
        if(m_RoomScreen && m_StateCache!=LinkState::Connected)m_Pending=Pending::Close;
        m_RoomScreen=0;
        return;
    }
    if(m_StateCache==LinkState::Connected)return;
    const bool fresh=m_RoomScreen!=lobby||m_RoomMap!=action;
    if(fresh){
        m_RoomScreen=lobby;m_RoomMap=action;m_RoomInput[0]=0;
        m_LastError.clear();m_DescCache.clear();
        m_RoomBusy=action!=2;
        if(m_RoomBusy)m_Pending=action==1?Pending::EosHost:Pending::EosFind;
    }
    DWORD pid=0;GetWindowThreadProcessId(GetForegroundWindow(),&pid);
    const bool mine=pid==GetCurrentProcessId();
    static bool down[256]{};
    auto pressed=[&](int key){
        bool now=mine&&(GetAsyncKeyState(key)&0x8000);
        bool hit=now&&!down[key]&&!fresh;down[key]=now;return hit;
    };
    const bool ctrl=mine&&(GetAsyncKeyState(VK_CONTROL)&0x8000);
    const bool typing=!m_RoomBusy&&(m_StateCache==LinkState::Idle||m_StateCache==LinkState::Failed);
    std::string status=m_DescCache,code;
    if(const size_t at=status.find("CODE  ");at!=std::string::npos){
        code=status.substr(at+6,6);
        status.erase(status.find_last_not_of(" /",at-1)+1);
    }
    bool go=pressed(VK_RETURN);
    const bool back=pressed(VK_BACK),esc=pressed(VK_ESCAPE);
    const bool erase=pressed(VK_DELETE);
    bool copy=false,paste=false;
    const bool box=typing&&action==2;
    static uint64_t away=0;
    const uint64_t tick=GetTickCount64();
    if(fresh)away=0;
    if(GameDialogs()>0)away=tick+500;
    else if(esc||(back&&!box))away=tick+700;
    if(tick<away){m_RoomTypingUntil=0;return;}
    m_RoomTypingUntil=box?tick+300:0;
    char letter=0;
    for(const char* k="ABCDEFGHJKLMNPQRSTUVWXYZ23456789";*k;++k){
        const bool hit=pressed(*k);
        if(!hit)continue;
        if(!ctrl)letter=*k;else if(*k=='C')copy=true;else if(*k=='V')paste=true;
    }
    for(int d=2;d<=9;++d)if(pressed(VK_NUMPAD0+d))letter=char('0'+d);
    if(typing&&action==2){
        static constexpr char kAlphabet[]="ABCDEFGHJKLMNPQRSTUVWXYZ23456789";
        size_t n=strlen(m_RoomInput);
        if((erase||back)&&n)m_RoomInput[--n]=0;
        if(letter&&n<6){m_RoomInput[n++]=letter;m_RoomInput[n]=0;}
        if(ctrl&&paste&&OpenClipboard(nullptr)){
            if(HANDLE h=GetClipboardData(CF_TEXT))if(const char* t=static_cast<const char*>(GlobalLock(h))){
                n=0;
                for(;*t&&n<6;++t){const char c=(char)toupper((unsigned char)*t);if(strchr(kAlphabet,c))m_RoomInput[n++]=c;}
                m_RoomInput[n]=0;GlobalUnlock(h);
            }
            CloseClipboard();
        }
    }
    if(GL::TestDriveOn()&&typing&&action==2){const std::string c=GL::TestDriveCode();if(c.size()==6){strcpy_s(m_RoomInput,c.c_str());go=true;}}
    if(ctrl&&copy&&!code.empty()&&OpenClipboard(nullptr)){
        EmptyClipboard();
        if(HGLOBAL mem=GlobalAlloc(GMEM_MOVEABLE,code.size()+1)){
            if(void* to=GlobalLock(mem)){memcpy(to,code.c_str(),code.size()+1);GlobalUnlock(mem);}
            if(!SetClipboardData(CF_TEXT,mem))GlobalFree(mem);
        }
        CloseClipboard();
    }
    if(typing&&go&&(action!=2||strlen(m_RoomInput)==6)){
        strcpy_s(m_RoomPending,m_RoomInput);
        m_Pending=action==2?Pending::EosJoin:action==1?Pending::EosHost:Pending::EosFind;
        m_RoomBusy=true;
    }

    const ImVec2 screen=ImGui::GetIO().DisplaySize;
    const float u=screen.y/1080.f;
    ImDrawList* dl=ImGui::GetForegroundDrawList();
    ImFont* heavy=SDK()->GetImGuiBlackFont();ImFont* bold=SDK()->GetImGuiBoldFont();ImFont* text=SDK()->GetImGuiRegularFont();
    const ImU32 red=IM_COL32(215,10,20,255),white=IM_COL32(255,255,255,255),grey=IM_COL32(170,178,186,255),ink=IM_COL32(12,16,20,255);
    const char* big=!code.empty()?code.c_str():action==2?m_RoomInput:nullptr;
    const char* hint=!code.empty()?"CTRL + C   COPY CODE":typing&&action!=2?"ENTER   TRY AGAIN":!typing?"PLEASE WAIT":nullptr;
    namespace R=GL::Room;const R::Layout at=R::Place(big!=nullptr,hint!=nullptr);
    const float w=R::kWidth*u,h=at.height*u,x=(screen.x-w)*.5f,y=(screen.y-R::kTallest*u)*.42f;
    auto centred=[&](ImFont* font,float size,float top,ImU32 colour,const char* t){
        const ImVec2 d=font->CalcTextSizeA(size*u,FLT_MAX,0.f,t);
        dl->AddText(font,size*u,{x+(w-d.x)*.5f,y+top*u},colour,t);
    };
    dl->AddRectFilled({0,0},screen,IM_COL32(0,0,0,165));
    dl->AddRectFilled({x,y},{x+w,y+h},ink);
    dl->AddRectFilled({x,y},{x+w,y+6*u},red);
    dl->AddText(text,R::kNameSize*u,{x+R::kSide*u,y+R::kName*u},grey,"GLACIER LINK");
    dl->AddText(heavy,R::kTitleSize*u,{x+R::kSide*u,y+R::kTitle*u},white,action==1?"CREATE LOBBY":action==2?"JOIN LOBBY":"FIND GAME");
    dl->AddRectFilled({x+R::kSide*u,y+R::kRule*u},{x+w-R::kSide*u,y+(R::kRule+R::kRuleHeight)*u},IM_COL32(255,255,255,60));

    if(big){
        centred(bold,R::kHeadingSize,R::kHeading,grey,!code.empty()?"SHARE THIS CODE":"ENTER THE LOBBY CODE");
        const float box=84*u,gap=14*u,left=x+(w-6*box-5*gap)*.5f,top=y+R::kBoxes*u;
        const size_t n=strlen(big);
        for(int i=0;i<6;i++){
            const float bx=left+i*(box+gap);
            dl->AddRectFilled({bx,top},{bx+box,top+100*u},IM_COL32(255,255,255,18));
            dl->AddRectFilled({bx,top+96*u},{bx+box,top+100*u},(size_t)i==n&&typing?red:IM_COL32(255,255,255,110));
            if((size_t)i<n){
                const char c[2]={big[i],0};const ImVec2 d=heavy->CalcTextSizeA(62*u,FLT_MAX,0.f,c);
                dl->AddText(heavy,62*u,{bx+(box-d.x)*.5f,top+(100*u-d.y)*.5f},white,c);
            }
        }
    }
    std::string note=!m_LastError.empty()?m_LastError:!status.empty()?status:m_RoomBusy?"Connecting...":"";
    if(!note.empty()){
        const ImU32 colour=!m_LastError.empty()?IM_COL32(255,120,120,255):grey;const float room=w-2*R::kSide*u;float size=R::kNoteSize;std::string second;
        const auto wide=[&](const std::string& t){return text->CalcTextSizeA(size*u,FLT_MAX,0.f,t.c_str()).x;};
        if(wide(note)>room){
            size_t cut=std::string::npos;for(size_t i=0;i<note.size();++i)if(note[i]==' '&&wide(note.substr(0,i))<=room)cut=i;
            if(cut!=std::string::npos){second=note.substr(cut+1);note.resize(cut);}
            while(size>12&&(wide(note)>room||wide(second)>room))size-=1;
        }
        centred(text,size,at.note,colour,note.c_str());if(!second.empty())centred(text,size,at.note+R::kNoteSize,colour,second.c_str());
    }
    if(hint){dl->AddRectFilled({x,y+at.bar*u},{x+w,y+h},IM_COL32(255,255,255,14));centred(bold,R::kHintSize,at.hint,white,hint);}
}

void GlacierLink::OnDraw3D(IRenderer* p_Renderer) {
    if (!g_SupportedGame) return;
    GL::Perf::Scope perf_(GL::Perf::Draw3D);
    if (!m_DrawWireframe) return;
    TransformSnapshot s_A, s_B; int s_Count; float s_Delay;
    { std::lock_guard l(m_Mutex); s_A = m_Prev; s_B = m_Last; s_Count = m_SnapshotCount; s_Delay = m_InterpDelayMs; }
    if (s_Count == 0) return;

    if (NowUs() - s_B.RecvUs > 2000000) {
        if (!m_StaleLogged) { FileLog("avatar: remote transforms stale >2s, holding pose"); m_StaleLogged = true; }
        return;
    }
    m_StaleLogged = false;
    SetStage("draw3d:marker");
    const SMatrix s_World = InterpolateSnapshots(s_A, s_B, s_Count, NowUs(), s_Delay);
    const SVector4 s_Color(0.1f, 0.9f, 1.f, 1.f);
    p_Renderer->DrawBoxWire3D(SVector3(0.f, 0.f, 0.9f), SVector3(0.3f, 0.2f, 0.9f), s_World, s_Color);
    const SVector3 s_Head(s_World.Trans.x, s_World.Trans.y, s_World.Trans.z + 1.8f);
    const SVector3 s_Fwd(s_Head.x + s_B.T.YAxis[0] * 0.6f, s_Head.y + s_B.T.YAxis[1] * 0.6f,
                         s_Head.z + s_B.T.YAxis[2] * 0.6f);
    p_Renderer->DrawLine3D(s_Head, s_Fwd, s_Color, SVector4(1.f, 1.f, 0.f, 1.f));

    const auto s_Camera = Functions::GetCurrentCamera->Call();
    if (!s_Camera) return;
    SMatrix s_Label = s_Camera->GetObjectToWorldMatrix();
    s_Label.Trans = float4(s_World.Trans.x, s_World.Trans.y, s_World.Trans.z + 2.1f, 1.f);
    p_Renderer->DrawText3D("Player 2", s_Label, s_Color, 0.2f, TextAlignment::Center);
}

DEFINE_ZHM_PLUGIN(GlacierLink);

void GlacierLink::GtTick(uint64_t now) {
    if (s_GtDumpAtUs && now >= s_GtDumpAtUs) {
        s_GtDumpAtUs = now + 60000000; const char* why = s_GtDumpN++ ? "periodic60s" : "StartGame+5s";
        auto s_H = SDK()->GetLocalPlayer(); float x = 0, y = 0, z = 0;
        uint64_t hid = 0; if (s_H) GtSehEntityInfo(&s_H.m_entityRef, &hid, &x, &y, &z);
        GhostTrace::Event("Spawn(%s) local hitman=%p scene=0x%llx pos=(%.2f,%.2f,%.2f) host=%d", why, (void*)s_H.m_pInterfaceRef, (unsigned long long)CurrentSceneHash(), x, y, z, m_Transport ? (int)m_Transport->IsHost() : -1);
        GtRebuildMap(); s_GtLastRebuildUs = now;
        GhostTrace::OpenWindow(10000, why); GtDumpActors(why);
        if (s_GtDumpN == 1) HeroTrace::HeroDump(why, s_H ? (const void*)*(void**)&s_H.m_entityRef : nullptr, s_H ? (const void*)s_H.m_pInterfaceRef : nullptr);
    } else if (GhostTrace::TakeRebuildRequest() || (s_GtDumpN && now - s_GtLastRebuildUs > 30000000)) {
        if (now - s_GtLastRebuildUs > 5000000 && CurrentSceneHash()) { GtRebuildMap(); s_GtLastRebuildUs = now; }
    }
}
#define GT_TAG(p, buf) char buf[96]; GhostTrace::TagPtr((const void*)(p), buf, sizeof(buf))
DEFINE_PLUGIN_DETOUR(GlacierLink, void, GtActorCtor, ZActor* th, ZComponentCreateInfo* ci) {
    GT_SHIM("sdk:ZActor_ZActor", nullptr, 0, "actor=%p ci=%p", (void*)th, (void*)ci);
    return HookResult<void>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, RegActivateEntity, ZEntityManager* th, ZEntityRef* entity, void* a3) {
    GL::Perf::Scope perf_(GL::Perf::Activate);
    GL::Parity().RegisterTrigger(entity); GL::SharedWorldOnEntity(entity);
    GL::NpcSyncOnEntity((void*)entity); GL::NpcSyncOnActivated((void*)entity);
    return HookResult<void>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, GtActivateEntity, ZEntityManager* th, ZEntityRef* entity, void* a3) {
    GT_SHIM("sdk:ZEntityManager_ActivateEntity", nullptr, 0, "ent=%p a3=%p", (void*)GhostTrace::SafeQ(entity), a3);
    return HookResult<void>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, ZEntityRef*, GtNewUninitEntity, ZEntityManager* th, ZEntityRef& result, const ZString& sDebugName, IEntityFactory* pEntityFactory, const ZEntityRef& logicalParent, uint64_t entityID, const SExternalReferences& externalRefs, bool unk0) {
    char nm[96]; GhostTrace::SafeZStr(&sDebugName, nm, sizeof(nm));
    if (GhostTrace::Enabled()) HeroTrace::NoteFactory(pEntityFactory, nm);
    GT_SHIM("sdk:ZEntityManager_NewUninitializedEntity", nullptr, 0, "name='%s' nameRef=%p factory=%p id=0x%llx", nm, (const void*)&sDebugName, (void*)pEntityFactory, (unsigned long long)entityID);
    return HookResult<ZEntityRef*>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, GtDeleteEntity, ZEntityManager* th, const ZEntityRef& entityRef, const SExternalReferences& externalRefs) {
    void* ep = (void*)GhostTrace::SafeQ(&entityRef); GT_TAG(ep, tg);
    GT_SHIM("sdk:ZEntityManager_DeleteEntity", nullptr, 0, "ent=%p %s", ep, tg);
    return HookResult<void>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, ZTemplateEntityBlueprintFactory*, GtTemplateBpFactory, ZTemplateEntityBlueprintFactory* th, STemplateEntityBlueprint* bp, ZResourcePending& pending) {
    GT_SHIM("sdk:ZTemplateEntityBlueprintFactory_ctor", nullptr, 0, "factory=%p bp=%p", (void*)th, (void*)bp);
    return HookResult<ZTemplateEntityBlueprintFactory*>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, GtCreateScene, ZEntitySceneContext* th, bool bResetScene) {
    GhostTrace::Event("CreateScene reset=%d", (int)bResetScene);
    return HookResult<void>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, GtSetLoadingStage, ZEntitySceneContext* th, ESceneLoadingStage stage) {
    GhostTrace::Event("SetLoadingStage %d", (int)stage);
    return HookResult<void>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, GtOnlineEvent, ZAchievementManagerSimple* th, const SOnlineEvent& event) {
    char nm[112]; GhostTrace::SafeZStr(&event.sName, nm, sizeof(nm));
    GT_SHIM("sdk:OnlineEvent", nullptr, 0, "name='%s'", nm);
    return HookResult<void>(HookAction::Continue());
}
static void TrespassWatch(const void* mgr) {
    static uint8_t lastF = 0xff; static int lastT = -1; static uint64_t lastLog = 0; static uint32_t changes = 0;
    const uint8_t* gs = (const uint8_t*)mgr + 0x48; uint8_t f = 0; int32_t ten = 0;
    if (!mgr || !GL::Rd(gs + 0xC1, f) || !GL::Rd(gs + 68, ten)) return;
    const uint8_t fm = f & 0x0b;
    if (fm == lastF && ten == lastT) return;
    const uint64_t now = GetTickCount64() * 1000ull; (void)changes;
    if (now - lastLog < 250000) return;
    lastLog = now;
    FileLog("[GR-16] trespass state: trespassing=%u inDisguiseZone=%u trespassSpotted=%u tension=%d (was %d)", f & 1, (f >> 1) & 1, (f >> 3) & 1, ten, lastT);
    lastF = fm; lastT = ten;
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, GtAISignals1, ZGameStatsManager* th) {
    if (GhostTrace::Enabled()) GT_SHIM("sdk:SendAISignals01", nullptr, 0, "mgr=%p", (void*)th);
    GL::AiProbeNoteSignals(0, th);
    TrespassWatch(th);
    return HookResult<void>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, GtAISignals2, ZGameStatsManager* th) {
    if (GhostTrace::Enabled()) GT_SHIM("sdk:SendAISignals02", nullptr, 0, "mgr=%p", (void*)th);
    GL::AiProbeNoteSignals(1, th);
    return HookResult<void>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, bool, GtTryOpenMenu, ZGameUIManagerEntity* th, EGameUIMenu menu, bool force) {
    GhostTrace::Event("UI TryOpenMenu menu=%d force=%d", (int)menu, (int)force);
    return HookResult<bool>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, GtSetTension, ZKnowledge* th, EGameTension t) {
    if (GhostTrace::Enabled()) GT_SHIM("sdk:SetGameTension", nullptr, 0, "tension=%d", (int)t);
    { static int last = -1; static uint64_t lt = 0; const uint64_t n = GetTickCount64() * 1000ull; if ((int)t != last && n - lt > 200000) { lt = n; FileLog("[GR-16] HUD tension -> %d (was %d)", (int)t, last); last = (int)t; } }
    return HookResult<void>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void*, GtLoadingScreen, void* th, void* a1) {
    GhostTrace::Event("LoadingScreen activate th=%p a1=%p", th, a1);
    return HookResult<void*>(HookAction::Continue());
}
namespace {
struct PinCls { uint32_t vt; const char* name; };
static const PinCls kPinCls[] = {
    {0x1f06d18_rva,"CharacterSpeak"},{0x1f13058_rva,"DialogEventPlayer"},{0x1f072a0_rva,"CharacterSpeakCond"},{0x1f05b08_rva,"HandlerSpeakingCond"},
    {0x1e0c618_rva,"HitmanPushVictim"},{0x1e0bda8_rva,"ActorDeath"},{0x1e0bc58_rva,"ActorDeathEvents"},{0x1d6a300_rva,"AIEventEmitter"},
    {0x1d7d618_rva,"CrowdAIEvent"},{0x1dbff58_rva,"DragBodySound"},{0x1e03358_rva,"ChangeActorOutfit"},{0x1d5bc08_rva,"HeroSpawn"},
    {0x1e16188_rva,"SpawnPoint"},{0x1d59158_rva,"ActorDataKillType"},{0x1de4550_rva,"DamageAccumulator"},{0x1d69158_rva,"ActionKillsEvent"},
    {0x1e28b30_rva,"OnlineAsyncKill"},{0x1e31940_rva,"DeadBodySituation"},{0x1f02100_rva,"KillSoundCtl"},{0x1d6a0e8_rva,"FancyKillsEmitter"},
    {0x1de4400_rva,"DamageCounter"},{0x1f06e68_rva,"RagdollAffector"},{0x1e2c540_rva,"OutfitProvider"},{0x1d7b510_rva,"ActorOutfitListener"},
    {0x1d708b8_rva,"Actor"},{0x1de0988_rva,"Hitman5"},
};
static const char* kPinNames[] = { "Start","Stop","Play","Done","OnDone","OnStart","OnEnd","OnStop","OnStarted","OnFinished","Finished","Started","SpeakEnd",
    "OnSpeakStart","OnSpeakEnd","Speak","Trigger","OnTrigger","Emit","Send","OnEvent","Signal","Activate","Deactivate","Enable","Disable","Kill","OnKill",
    "OnKilled","Killed","OnDead","OnDeath","Dead","Die","Pacify","OnPacified","Pacified","OnPacify","KnockOut","OnKnockedOut","Revive","OnRevive",
    "Push","Pushed","OnPushed","Bump","Bumped","OnBumped","Drag","Dragged","OnDragged","OnDragStart","OnDragEnd","DragStart","DragEnd","OnDropped",
    "Spawn","OnSpawn","OnSpawned","Spawned","SetOutfit","OnOutfitChanged","ChangeOutfit","Hit","OnHit","OnDamage","Damage","Accident","OnAccident",
    "Ragdoll","OnRagdoll","Alert","OnAlert","Talk","OnTalk","Line","OnLine","Interrupt","OnInterrupted","Cancel","OnCancel","Complete","OnComplete",
    "OnAlive","EnemiesIsInCombat","OnTrue","HitmanCivilianKill","GameTensionGuardHM_Ambient","HoldingIllegalWeapon","EnemiesIsEngaged","AttentionMax",
    "InDisguise","HitmanGuardSilenced","EnemiesIsAlertedArmed","OnFalse","OnMurdered","GameTension","AttentionMaxPan","GameTensionGuardHM_Combat",
    "GameTensionCivilian_Ambient","CanNotOpenCPDoor","Headshot","GameTensionCivilian_AlertedHigh","GameTensionAmbient","EnemiesIsAlerted","NPCHasWhiteDot",
    "DeadBodySeenMurder","Bodyshot","CombatHitmanSpotted","SecurityCameraAttentionMaxPan","GameTensionGuardHM","GameTensionCivilian_Combat","GameTensionCivilianHM",
    "AudibleAttentionMax","TrespassingAttentionMaxPan","NPCHasExclamationMark","GameTensionCivilianHM_Ambient","OnCompleted","GameTensionCivilianHM_Combat",
    "BulletFlyByHitman","GameTensionCivilian","AudibleAttentionMaxPan","DeadBodySeenMurderId","Trespassing","TrespassingAttentionMax","HitmanInVision",
    "GameTensionCombat","InDisguiseZone","OnBodyNoticed","AttentionOSDVisible",
    "Start","Stop","OnStart","OnStop","OnStarted","OnStopped","OnReached","OnActTimeout","Reset","Pause","Resume","Abort","OnAborted","Begin","End",
    "OnBegin","OnEnd","OnActorProvided","OnNoActor","ProvideActor","Request","Release","OnReleased","OnActorChanged","SetActor" };
static uint32_t Crc32(const char* s) { uint32_t c = 0xFFFFFFFFu; for (; *s; ++s) { c ^= (uint8_t)*s; for (int k = 0; k < 8; k++) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); } return ~c; }
static const char* PinName(uint32_t id) { static uint32_t h[sizeof(kPinNames) / sizeof(*kPinNames)]; static bool init = false;
    if (!init) { for (size_t k = 0; k < sizeof(h) / sizeof(*h); k++) h[k] = Crc32(kPinNames[k]); init = true; }
    for (size_t k = 0; k < sizeof(h) / sizeof(*h); k++) if (h[k] == id) return kPinNames[k]; return "?"; }
static const char* PinClass(const void* objPtr) {
    if (!objPtr) return nullptr; uint64_t vt = GhostTrace::SafeQ((const uint8_t*)objPtr - 8); if (!vt) return nullptr;
    static const uint64_t base = (uint64_t)GetModuleHandleA(nullptr); if (vt < base) return nullptr; const uint64_t r = vt - base;
    for (const auto& c : kPinCls) if (c.vt == r) return c.name;
    static std::mutex s_M; static std::unordered_map<uint64_t, const char*> s_C; { std::lock_guard<std::mutex> l(s_M); auto it = s_C.find(r); if (it != s_C.end()) return it->second; }
    char rn[96]; HeroTrace::RttiName((const uint8_t*)objPtr - 8, rn, sizeof(rn)); const char* res = nullptr;
    static const char* kw[] = { "Speak","Dialog","Death","Dead","AIEvent","PushVictim","Drag","Outfit","Spawn","Kill","Damage","Ragdoll","Pacif","KnockOut","Bump","Hitman5","Hero","Ghost" };
    if (rn[0]) for (auto* w : kw) if (strstr(rn, w)) { res = _strdup(rn); break; }
    { std::lock_guard<std::mutex> l(s_M); if (s_C.size() < 20000) s_C[r] = res; }
    if (res) GhostTrace::Event("PINCLS new vt=exe+0x%llx cls=%s (rtti match)", (unsigned long long)r, res);
    return res; }
static void LogPin(const char* dir, const void* obj, uint32_t pinId) {
    const char* cls = PinClass(obj); if (!cls) return;
    static std::atomic<uint32_t> s_Act{0};
    if ((cls[0] == 'A' && cls[1] == 'c' && cls[5] == 0) || cls[0] == 'H' && cls[1] == 'i') { if ((s_Act.fetch_add(1, std::memory_order_relaxed) & 3) != 0) return; }
    {
        static std::atomic<uint32_t> s_Cnt[1024]; const uint32_t n = s_Cnt[(pinId ^ (pinId >> 10) ^ (pinId >> 20)) & 1023].fetch_add(1, std::memory_order_relaxed);
        if (n >= 64 && (n & 511) != 0) return; }
    char tg[96]; GhostTrace::TagPtr(obj, tg, sizeof(tg)); char own[200]; HeroTrace::OwnerDesc(obj, own, sizeof(own));
    GhostTrace::Event("PIN %s %s ent=%p pin=0x%08x(%s) owner=%s %s", dir, cls, obj, pinId, PinName(pinId), own[0] ? own : "-", tg);
    HeroTrace::PinTable(cls, obj);
}
}
namespace {
struct PinRec { uint64_t EntityId; uint32_t Pin; uint8_t Dir; uint32_t Count; uint32_t FirstMs; char Cls[64]; };
std::mutex g_RecMx;
std::unordered_map<uint64_t, PinRec> g_Rec;
std::atomic<bool> g_Recording{false};
uint64_t g_RecStartUs = 0, g_RecEndUs = 0;
char g_RecTag[32] = "";
}
static uint64_t RecEntityId(const void* typePP) {
    __try { const ZEntityRef r((ZEntityType**)typePP); return (r && r.GetEntity() && r->GetType()) ? r->GetType()->m_nEntityID : 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
static void RecordPin(uint8_t dir, const void* obj, uint32_t pin) {
    if (!g_Recording.load(std::memory_order_relaxed)) return;
    LARGE_INTEGER qf, qc; QueryPerformanceFrequency(&qf); QueryPerformanceCounter(&qc);
    const uint64_t now = (uint64_t)(qc.QuadPart * 1000000ull / qf.QuadPart);
    if (now > g_RecEndUs) return;
    const uint64_t eid = RecEntityId(obj);
    const uint64_t k = (eid * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)pin << 1) ^ dir;
    std::lock_guard l(g_RecMx);
    auto it = g_Rec.find(k);
    if (it != g_Rec.end()) { ++it->second.Count; return; }
    if (g_Rec.size() > 200000) return;
    PinRec r{ eid, pin, dir, 1, (uint32_t)((now - g_RecStartUs) / 1000), {} };
    HeroTrace::RttiName((const uint8_t*)obj - 8, r.Cls, sizeof(r.Cls));
    g_Rec.emplace(k, r);
}
static void StartPinRecording(const char* tag, uint64_t now) {
    std::lock_guard l(g_RecMx);
    g_Rec.clear(); strncpy_s(g_RecTag, tag, _TRUNCATE);
    g_RecStartUs = now; g_RecEndUs = now + 75000000;
    g_Recording = true;
    GL::AiProbeStart(tag);
    FileLog("[GL-PIN] recording all entity pins for 75 s (%s)", tag);
}
static void FinishPinRecording(const char* why) {
    if (!g_Recording.exchange(false)) return;
    GL::AiProbeReport(why);
    static int s_N = 0; ++s_N;
    char path[MAX_PATH] = {}; HMODULE me = nullptr;
    GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)&FinishPinRecording, &me);
    GetModuleFileNameA(me, path, MAX_PATH);
    std::string out(path); out = out.substr(0, out.find_last_of("\\/") + 1) + "GlacierLink_pins_" + std::to_string(GetCurrentProcessId()) + "_" + std::to_string(s_N) + "_" + g_RecTag + ".csv";
    std::lock_guard l(g_RecMx);
    FILE* f = nullptr;
    if (fopen_s(&f, out.c_str(), "wb") == 0 && f) {
        fprintf(f, "dir,pin,pin_name,entity_id,class,count,first_ms\n");
        for (const auto& [k, r] : g_Rec)
            fprintf(f, "%s,%08x,%s,%016llx,%s,%u,%u\n", r.Dir ? "in" : "out", r.Pin, PinName(r.Pin), (unsigned long long)r.EntityId, r.Cls, r.Count, r.FirstMs);
        fclose(f);
    }
    FileLog("[GL-PIN] %zu unique entity pins (%s) -> %s", g_Rec.size(), why, out.c_str());
    g_Rec.clear();
}
static void TickPinRecording(uint64_t now) { if (g_Recording.load(std::memory_order_relaxed) && now > g_RecEndUs) FinishPinRecording("75 s"); }
static void AiPinTrace(uint8_t dir, const void* obj, uint32_t pin) {
    if (!obj) return;
    const uint64_t vt = GhostTrace::SafeQ((const uint8_t*)obj - 8); if (!vt) return;
    static std::mutex s_M; static std::unordered_map<uint64_t, std::string> s_Cls;
    static std::unordered_map<uint64_t, uint32_t> s_Cnt; static uint32_t s_Lines = 0;
    std::string cls;
    {
        std::lock_guard<std::mutex> l(s_M);
        auto it = s_Cls.find(vt);
        if (it == s_Cls.end()) {
            char rn[96] = {}; HeroTrace::RttiName((const uint8_t*)obj - 8, rn, sizeof rn);
            const bool hit = rn[0] && (strstr(rn, "AISound") || strstr(rn, "ZHM5Item") || strstr(rn, "ZActor") || strstr(rn, "Throw") || strstr(rn, "Collision") ||
                                       strstr(rn, "Bump") || strstr(rn, "Distract") || strstr(rn, "Coin"));
            if (s_Cls.size() < 20000) it = s_Cls.emplace(vt, hit ? rn : "").first;
            else return;
        }
        cls = it->second;
        if (cls.empty() || s_Lines >= 3000) return;
        const uint64_t k = (vt * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)pin << 1) ^ dir;
        const uint32_t n = ++s_Cnt[k];
        if (n > 24 && (n & 255) != 0) return;
        ++s_Lines;
    }
    FileLog("[GL-AIPIN] %s %s entity=%016llx pin=%08x(%s)", dir ? "in" : "out", cls.c_str(), (unsigned long long)RecEntityId(obj), pin, PinName(pin));
}
static bool ActKeySeh(const ZEntityRef* e, uint64_t* out) { __try { *out = GL::EntityKey(*e); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
static void ActPinTrace(uint8_t dir, const ZEntityRef& entity, uint32_t pin) {
    const void* obj = *(void* const*)&entity; if (!obj) return;
    static const uint64_t s_ActVt = (uint64_t)GetModuleHandleA(nullptr) + 0x1e0d6a0_rva;
    if (GhostTrace::SafeQ((const uint8_t*)obj - 8) != s_ActVt) return;
    static std::atomic<uint32_t> s_Lines{0}; if (s_Lines.load(std::memory_order_relaxed) >= 4000) return;
    uint64_t key = 0; if (!ActKeySeh(&entity, &key) || !key) return;
    static std::mutex s_M; static std::unordered_map<uint64_t, uint8_t> s_Seen;
    { std::lock_guard<std::mutex> l(s_M); const uint64_t k = key ^ ((uint64_t)pin << 1) ^ dir; if (s_Seen.size() > 60000 || ++s_Seen[k] > 6) return; }
    ++s_Lines; FileLog("[GL-ACTPIN] %s act=%016llx pin=%08x(%s)", dir ? "in" : "out", (unsigned long long)key, pin, PinName(pin));
}
DEFINE_PLUGIN_DETOUR(GlacierLink, bool, RecOutPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data) {
    GL::ReviveActionOnOutPin(entity, pinId); GL::ItemSyncOnOutPin(entity, pinId);
    RecordPin(0, *(void**)&entity, pinId); AiPinTrace(0, *(void**)&entity, pinId); ActPinTrace(0, entity, pinId);
    return HookResult<bool>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, bool, RecInPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data) {
    RecordPin(1, *(void**)&entity, pinId); AiPinTrace(1, *(void**)&entity, pinId); ActPinTrace(1, entity, pinId);
    return HookResult<bool>(HookAction::Continue());
}

DEFINE_PLUGIN_DETOUR(GlacierLink, bool, GtSignalOutputPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data) {
    const void* obj = *(void**)&entity;
    if (GhostTrace::Enabled() && PinClass(obj)) { LogPin("out", obj, pinId); return HookResult<bool>(HookAction::Continue()); }
    static std::atomic<uint32_t> s_N{0};
    if ((s_N.fetch_add(1, std::memory_order_relaxed) & 63) == 0) { GT_TAG(obj, tg); GT_SHIM("sdk:SignalOutputPin(1/64)", nullptr, 0, "ent=%p pin=0x%08x %s", (void*)obj, pinId, tg); }
    return HookResult<bool>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, bool, GtSignalInputPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data) {
    const void* obj = *(void**)&entity;
    if (PinClass(obj)) {
        if (GhostTrace::Enabled()) LogPin("in", obj, pinId);
    } else if (GhostTrace::Enabled()) {
        static std::atomic<uint32_t> s_N{0}; const uint32_t k = s_N.fetch_add(1, std::memory_order_relaxed);
        if (k < 32 || (k & 255) == 0) { char rn[96]; HeroTrace::RttiName((const uint8_t*)obj - 8, rn, sizeof(rn)); char own[160]; HeroTrace::OwnerDesc(obj, own, sizeof(own));
            GhostTrace::Event("PIN in(sample #%u) cls=%s ent=%p pin=0x%08x(%s) owner=%s", k, rn[0] ? rn : "?", obj, pinId, PinName(pinId), own[0] ? own : "-"); }
    }
    return HookResult<bool>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, GtActorSetOutfit, ZActor* th, TEntityRef<ZGlobalOutfitKit> rOutfit, int32_t charset, int32_t variation, bool bNude) {
    if (bNude) { static int s_n = 0; if (++s_n <= 20) FileLog("[GR-13] engine ZActor_SetOutfit nude=1 actor=%p charset=%d var=%d (disguise-taken path)", (void*)th, charset, variation); }
    if (GhostTrace::Enabled()) { char tg[96]; GhostTrace::TagPtr(th, tg, sizeof(tg)); GhostTrace::Event("SPAWN ZActor_SetOutfit actor=%p%s kit=%p charset=%d var=%d nude=%d", (void*)th, tg, (void*)GhostTrace::SafeQ(&rOutfit.m_pInterfaceRef), charset, variation, (int)bNude); }
    return HookResult<void>(HookAction::Continue());
}
DEFINE_PLUGIN_DETOUR(GlacierLink, void, GtHitmanSetOutfit, ZHitman5* th, TEntityRef<ZGlobalOutfitKit> rOutfitKit, int32_t nCharset, int32_t nVariation, bool bEnableOutfitModifiers, bool bIgnoreOutifChange) {
    if (GhostTrace::Enabled()) { char tg[96]; GhostTrace::TagPtr(th, tg, sizeof(tg)); GhostTrace::Event("SPAWN ZHitman5_SetOutfit hero=%p%s kit=%p charset=%d var=%d mods=%d ign=%d", (void*)th, tg, (void*)GhostTrace::SafeQ(&rOutfitKit.m_pInterfaceRef), nCharset, nVariation, (int)bEnableOutfitModifiers, (int)bIgnoreOutifChange); }
    return HookResult<void>(HookAction::Continue());
}
