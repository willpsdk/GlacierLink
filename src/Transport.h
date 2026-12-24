#pragma once
#include <cstdint>
#include <memory>
#include <string>
#include <functional>

namespace GL {
enum class LinkState { Idle, Listening, Connecting, Connected, Failed };

class ITransport {
public:
    virtual ~ITransport() = default;
    virtual bool Host(uint16_t port, std::string& err) = 0;
    virtual bool Join(const std::string& target, std::string& err) = 0;
    virtual bool AutoHostOrJoin(uint16_t port, std::string& err) = 0;
    virtual void Close() = 0;
    virtual void Send(const void* data, size_t len, bool reliable) = 0;
    virtual void Poll(const std::function<void(const uint8_t*, size_t)>& onPacket) = 0;
    virtual void Flush() {}
    virtual void OnLobby(std::function<void(const uint8_t*, size_t)>) {}
    virtual LinkState State() const = 0;
    virtual const char* Name() const = 0;
    virtual std::string Describe() const = 0;
    virtual bool IsHost() const = 0;
};

std::unique_ptr<ITransport> CreateEosTransport();
std::unique_ptr<ITransport> CreateLoopbackUdpTransport();

std::unique_ptr<ITransport> CreateLanUdpTransport();
std::unique_ptr<ITransport> CreateSteamSocketsTransport();

inline std::unique_ptr<ITransport> CreateUdpTransport() { return CreateLoopbackUdpTransport(); }
inline std::unique_ptr<ITransport> CreateSteamTransport() { return CreateSteamSocketsTransport(); }
}
