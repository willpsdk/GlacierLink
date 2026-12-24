#include "RestartKeep.h"
#include "GameAddress.h"
#include "Downed.h"
#include "FileLog.h"
#include "LocalSteamShim.h"
#include "WeaponReplay.h"
#include <Windows.h>
#include <atomic>
#include <cstring>
namespace GL {
namespace {
const uint32_t kExitSlot = 0x1f445c0_rva, kExit = 0x1028630_rva, kNet = 0x31a1420_rva;
constexpr uint32_t kRequest = 0x20, kInLobby = 0xa0; constexpr int32_t kDisconnect = 7; constexpr uint64_t kGiveUpMs = 8000;
const uint32_t kRestart = 0x45c0a0_rva, kAgreed = 0x9eb9e0_rva, kMenus = 0x3166eb0_rva, kDialog = 0x3167228_rva, kAllYes = 0x161, kChoice = 0x234;
constexpr uint8_t kRestartPro[] = { 0x40, 0x57, 0x48, 0x83, 0xEC, 0x70, 0x48, 0x89, 0x9C, 0x24, 0x80, 0x00, 0x00, 0x00 };
constexpr uint8_t kAgreedPro[] = { 0x48, 0x83, 0xEC, 0x38, 0x4C, 0x8B, 0x15 };
const uint32_t kContracts = 0x3165c60_rva; constexpr size_t kStarting = 0x9b1;
constexpr uint64_t kAgainMs = 12000, kSettledMs = 3000, kMenuMs = 1500, kBehindMs = 1500;
const uint32_t kChange = 0x49480_rva, kRequested = 0xa0, kLevel = 8, kInPlace = 0xaa, kCleared = 0xab, kMissing = 0x1c8; constexpr int32_t kNew = -4;
constexpr uint8_t kChangePro[] = { 0x48, 0x8B, 0xC4, 0x55, 0x57, 0x48, 0x8D, 0x68, 0xA1, 0x48, 0x81, 0xEC, 0xD8, 0x00, 0x00, 0x00 };
constexpr uint64_t kAloneMs = 30000, kToldMs = 5000;
using ExitFn = uint64_t(*)(void*, void*, void*, void*); using RestartFn = void(*)(void*, void*); using AgreedFn = void(*)(int); using ChangeFn = void(*)(uint8_t*);
ExitFn o_Exit = nullptr; RestartFn o_Restart = nullptr; ChangeFn o_Change = nullptr; std::function<void()> g_Tell; std::function<bool(void*)> g_SameLevel;
std::atomic<bool> g_Armed{ false }, g_Held{ false }, g_Kept{ false };
uint64_t g_HeldMs = 0, g_StartedMs = 0, g_FollowMs = 0, g_BehindMs = 0, g_PlayingMs = 0, g_WaitMs = 0; uint32_t g_Run = 0, g_PeerRun = 0; bool g_Playing = false, g_Follow = false;
uint8_t* Base() { return (uint8_t*)GetModuleHandleA(nullptr); }
bool ReadNet(int32_t& req, uint8_t& lobby) { __try { const uint8_t* n = *(const uint8_t* const*)(Base() + kNet); if (!n) return false; req = *(const int32_t*)(n + kRequest); lobby = n[kInLobby]; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool WriteNet(int32_t req, int lobby) { __try { uint8_t* n = *(uint8_t**)(Base() + kNet); if (!n) return false; *(int32_t*)(n + kRequest) = req; if (lobby >= 0) n[kInLobby] = (uint8_t)lobby; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
uint64_t H_Exit(void* self, void* a, void* b, void* c) {
    int32_t was = 0, now = 0; uint8_t lobby = 0, l2 = 0; const bool ok = ReadNet(was, lobby);
    const uint64_t r = o_Exit(self, a, b, c);
    if (!g_Armed) { FileLog("[GL-RST] the game leaves the lobby outside a level restart: disconnect goes through"); return r; }
    if (!ok || !ReadNet(now, l2)) { g_Armed = g_Held = false; FileLog("[GL-RST] the network state could not be read: disconnect goes through"); return r; }
    if (now != kDisconnect) return r;
    if (was != kDisconnect && WriteNet(was, lobby)) { g_Held = true; g_HeldMs = GetTickCount64(); FileLog("[GL-RST] the game leaves the lobby while the level is cleared: disconnect held back (request was %d)", was); }
    else { g_Armed = g_Held = false; FileLog("[GL-RST] a disconnect was asked for before the level was cleared: it goes through"); }
    return r;
}
void Release(const char* why) {
    g_Armed = g_Held = g_Kept = false; FileLog("[GL-RST] disconnect given back to the game: %s -> %s", why, WriteNet(kDisconnect, 0) ? "ok" : "FAULT");
    LocalGhost::LeaveKeptLobby(why);
}
bool JustRestarted(uint64_t ms) { return g_StartedMs && ms - g_StartedMs < kAgainMs && !(g_Playing && g_PlayingMs > g_StartedMs && ms - g_PlayingMs > kSettledMs); }
bool Starting() { __try { return Base()[kContracts + kStarting] == 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void H_Restart(void* self, void* data) {
    const uint64_t ms = GetTickCount64();
    if (Starting()) { FileLog("[GL-RST] asked to restart while the last start is still under way (%llu ms): ignored", (unsigned long long)(g_StartedMs ? ms - g_StartedMs : 0)); g_Follow = false; g_FollowMs = 0; return; }
    if (JustRestarted(ms)) { FileLog("[GL-RST] asked to restart again %llu ms after the last restart: ignored", (unsigned long long)(ms - g_StartedMs)); return; }
    if (g_Playing) {
        g_StartedMs = ms; FileLog("[GL-RST] this level restarts %s (run %u)", g_FollowMs ? "with the other game" : "here: the other game is told", g_Run);
        if (!g_FollowMs && g_Tell) g_Tell();
    }
    g_Follow = false; g_FollowMs = 0; DownedLeaveLevel("the level restarts"); o_Restart(self, data);
}
void H_Change(uint8_t* app) {
    uint8_t* request = *(uint8_t**)(app + kRequested);
    if (request && *(int32_t*)app == kNew && g_SameLevel && g_SameLevel(request + kLevel)) {
        const uint64_t ms = GetTickCount64(); const bool told = g_StartedMs && ms - g_StartedMs < kToldMs;
        FileLog("[GL-RST] the running level is asked for again%s", told ? "" : " without a restart (a save game?): the other game is told to restart as well");
        if (!told) { g_StartedMs = ms; if (g_Tell) g_Tell(); }
    }
    const bool cleared = request && app[kInPlace] && app[kCleared];
    if (!cleared || !*(int32_t*)(app + kMissing)) g_WaitMs = 0;
    else if (!g_WaitMs) g_WaitMs = GetTickCount64();
    else if (GetTickCount64() - g_WaitMs > kAloneMs) {
        FileLog("[GL-RST] the other player's game has not cleared the level for %llu s: this one goes on without it", (unsigned long long)(kAloneMs / 1000));
        *(int32_t*)(app + kMissing) = 0; g_WaitMs = 0;
    }
    o_Change(app);
    if (request && app[kInPlace] && app[kCleared] != (uint8_t)cleared)
        FileLog("[GL-RST] restart in place: %s", cleared ? "both games are there, the level is created again" : "level cleared, waiting for the other game");
}
bool AgreedSeh() {
    if (std::memcmp(Base() + kAgreed, kAgreedPro, sizeof kAgreedPro)) return false;
    __try {
        uint8_t* d = *(uint8_t**)(Base() + kDialog); if (!d || !*(uint8_t**)(Base() + kMenus)) return false;
        const uint8_t yes = d[kAllYes]; const int32_t choice = *(int32_t*)(d + kChoice);
        d[kAllYes] = 1; *(int32_t*)(d + kChoice) = 2; ((AgreedFn)(Base() + kAgreed))(1); d[kAllYes] = yes; *(int32_t*)(d + kChoice) = choice; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool RestartSeh() { __try { ((RestartFn)(Base() + kRestart))(nullptr, nullptr); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
}
bool RestartKeepInstall(std::function<void()> tellOther, std::function<bool(void*)> sameLevel) {
    g_Tell = std::move(tellOther); g_SameLevel = std::move(sameLevel);
    o_Change = (ChangeFn)InstallNearHook(kChange, kChangePro, sizeof kChangePro, (void*)&H_Change);
    FileLog("[GL-RST] restart in place: %s", o_Change ? "installed" : "NOT available (the level change function looks different): a restart reloads the level");
    o_Restart = (RestartFn)InstallNearHook(kRestart, kRestartPro, sizeof kRestartPro, (void*)&H_Restart);
    FileLog("[GL-RST] one restart for both players: %s", o_Restart ? "installed" : "NOT available (the restart function looks different)");
    void** slot = (void**)(Base() + kExitSlot); DWORD old;
    __try { if (*slot != (void*)(Base() + kExit)) { FileLog("[GL-RST] lobby exit slot mismatch: a restart separates the players"); return false; } } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false;
    o_Exit = (ExitFn)*slot; InterlockedExchangePointer(slot, (void*)&H_Exit); VirtualProtect(slot, 8, old, &old);
    FileLog("[GL-RST] restart keeps the connection: installed"); return true;
}
void RestartKeepArm(bool coopMission) { g_Armed = g_Armed || coopMission; g_Playing = false; }
bool RestartKeepsLobby() { return g_Armed || g_Held || g_Kept; }
bool RestartKeepOnLoad(bool frontend, bool same) {
    if (!frontend && same && !g_Armed && g_Kept) return true;
    const bool stays = !frontend && same && g_Armed; g_Armed = false;
    if (stays) { g_Kept = g_Kept || g_Held; g_Held = false; g_Run = g_PeerRun > g_Run ? g_PeerRun : g_Run + 1; FileLog("[GL-RST] restart of the same mission%s, run %u (other player %u)", g_Kept ? ": connection and lobby kept" : "", g_Run, g_PeerRun); return true; }
    const char* why = frontend ? "back to the menu" : "another mission"; if (g_Held || g_Kept) Release(why); else LocalGhost::LeaveKeptLobby(why);
    g_Run = g_PeerRun = 0; g_Follow = false; g_FollowMs = g_StartedMs = g_BehindMs = 0; return false;
}
void RestartKeepFollow(const char* why) {
    const uint64_t ms = GetTickCount64(); if (g_Follow || JustRestarted(ms) || Starting()) return;
    g_Follow = true; FileLog("[GL-RST] the level restarts here too: %s", why);
}
void RestartKeepTick(bool playing) {
    const uint64_t ms = GetTickCount64(); if (playing && !g_Playing) g_PlayingMs = ms; g_Playing = playing;
    if (g_Held && ms - g_HeldMs > kGiveUpMs) Release("no level was loaded");
    if (!playing || !o_Restart) { g_BehindMs = 0; return; }
    if (g_PeerRun <= g_Run) g_BehindMs = 0;
    else if (!g_BehindMs) g_BehindMs = ms;
    else if (ms - g_BehindMs > kBehindMs) { g_BehindMs = 0; RestartKeepFollow("the other player is one restart ahead"); }
    if (g_Follow) {
        g_Follow = false; g_FollowMs = ms;
        if (!AgreedSeh()) { FileLog("[GL-RST] the game's restart menu step is not available: restarting directly"); if (!RestartSeh()) FileLog("[GL-RST] the restart FAULTED"); g_FollowMs = 0; }
    } else if (g_FollowMs && ms - g_FollowMs > kMenuMs) {
        FileLog("[GL-RST] the menu did not restart the level within %llu ms: restarting directly", (unsigned long long)kMenuMs); if (!RestartSeh()) FileLog("[GL-RST] the restart FAULTED"); g_FollowMs = 0;
    }
}
uint32_t RestartRun() { return g_Run; }
void RestartPeerRun(uint32_t run) { if (run != g_PeerRun) { FileLog("[GL-RST] the other player is in run %u, this copy in run %u", run, g_Run); g_PeerRun = run; } }
}
