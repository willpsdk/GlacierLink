#pragma once
#include <cstdint>
#include <string>
#include <vector>

namespace GL::LocalGhost {
void InstallAll();
void Shutdown();
int  InstanceIndex();
uint64_t LocalSteamId();
const char* StatusLine();
std::string CleanName(const std::string& s);
std::string OwnName();
void SetPeerName(const std::string& name);
bool InLobby();
void LeaveKeptLobby(const char* why);
uint64_t SharedSeed();
bool IsLobbyOwner();
void OnSceneLoad();

struct StartSceneInfo {
    std::string scene, type, code;
    std::vector<std::string> bricks;
    bool startGame = true;
    std::string contractId, locationId;
};
void BeginStartHandshake(const StartSceneInfo& info);
void TickStartHandshake();
bool StartHandshakeAcked();
bool StartHandshakeActive();
bool TakePeerForceStart(StartSceneInfo& out);
void NotifyLoadStarted();
bool PeerLoadStarted();
void MarkMissionLoadDone(const char* why);
void ResetMissionLoadSession();
bool MissionLoadDone();

uint64_t CurrentLobbyId();
bool SetGlDest(const char* contractId);
std::string GetGlDest();
}

namespace GL::LocalGhost::Port {
uint64_t Me();
bool Ours(uint64_t lobby);
uint64_t Current();
uint32_t Revision();
void Create(int max);
void Join(uint64_t lobby);
void Leave(uint64_t lobby);
std::vector<uint64_t> Members(uint64_t lobby);
uint64_t Partner();
uint64_t Owner(uint64_t lobby);
std::string Data(uint64_t lobby, const char* key);
std::string MemberData(uint64_t lobby, uint64_t user, const char* key);
void SetData(uint64_t lobby, const char* key, const char* value);
void SetMemberData(uint64_t lobby, const char* key, const char* value);
void SetLimit(uint64_t lobby, int max);
std::string Name(uint64_t user);
void SetOwnName(const std::string& name);
void Send(uint64_t to, const void* data, uint32_t n);
uint32_t Waiting();
uint32_t Read(void* data, uint32_t cap, uint64_t* from);
void Tick();
}
