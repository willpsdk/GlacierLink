#pragma once
#include <cstdint>
#include <string>
#include <vector>
#include <memory>

namespace GL {
struct LobbyEntry { uint64_t Id; uint64_t Owner; std::string Name; int Members; int MaxMembers; std::string Scene; };

class ISteamLobby {
public:
    virtual ~ISteamLobby() = default;
    virtual void Refresh(bool p_FriendsOnly) = 0;
    virtual void Create(bool p_FriendsOnly, const std::string& p_Name) = 0;
    virtual void Join(uint64_t p_LobbyId) = 0;
    virtual void Leave() = 0;
    virtual void SetData(const char* k, const char* v) = 0;
    virtual std::string GetData(const char* k) const = 0;
    virtual const std::vector<LobbyEntry>& Results() const = 0;
    virtual bool Busy() const = 0;
    virtual uint64_t CurrentLobby() const = 0;
    virtual uint64_t CurrentOwner() const = 0;
    virtual bool IsOwner() const = 0;
    virtual std::string LastError() const = 0;
};
std::unique_ptr<ISteamLobby> CreateSteamLobby();
}
