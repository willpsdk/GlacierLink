#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include "Transport.h"

namespace GL {
namespace {
constexpr const char* kLoopback = "127.0.0.1";

bool ParseLoopbackTarget(const std::string& target, uint16_t& portOut, std::string& err) {
    auto colon = target.rfind(':');
    if (colon == std::string::npos) { err = "expected 127.0.0.1:port"; return false; }
    const std::string host = target.substr(0, colon);
    if (host != kLoopback && host != "localhost") {
        err = "LoopbackUdp only accepts 127.0.0.1 (got '" + host + "'); LAN/Steam are later options";
        return false;
    }
    const std::string digits = target.substr(colon + 1);
    if (digits.empty() || digits.size() > 5) { err = "bad port"; return false; }
    unsigned long v = 0;
    for (char c : digits) { if (c < '0' || c > '9') { err = "bad port"; return false; } v = v * 10 + (unsigned long)(c - '0'); }
    if (v == 0 || v > 65535) { err = "bad port"; return false; }
    portOut = (uint16_t)v;
    return true;
}
}

class LoopbackUdpTransport final : public ITransport {
public:
    LoopbackUdpTransport() { WSADATA d; m_WsaOk = WSAStartup(MAKEWORD(2, 2), &d) == 0; }
    ~LoopbackUdpTransport() override { Close(); if (m_WsaOk) WSACleanup(); }

    bool Host(uint16_t port, std::string& err) override {
        if (!Open(port, err)) return false;
        m_IsHost = true; m_HasPeer = false; m_BoundPort = port;
        m_State = LinkState::Listening;
        return true;
    }

    bool Join(const std::string& target, std::string& err) override {
        uint16_t port = 0;
        if (!ParseLoopbackTarget(target, port, err)) return false;
        if (!Open(0, err)) return false;
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port);
        inet_pton(AF_INET, kLoopback, &a.sin_addr);
        m_Peer = a; m_HasPeer = true; m_IsHost = false; m_BoundPort = 0;
        m_State = LinkState::Connecting;
        return true;
    }

    bool AutoHostOrJoin(uint16_t port, std::string& err) override {
        std::string hostErr;
        if (Host(port, hostErr)) { err.clear(); return true; }
        err.clear();
        if (!Join(std::string(kLoopback) + ":" + std::to_string(port), err)) {
            err = "AutoHostOrJoin: host bind failed (" + hostErr + "); join failed (" + err + ")";
            return false;
        }
        return true;
    }

    void Close() override {
        if (m_Sock != INVALID_SOCKET) { closesocket(m_Sock); m_Sock = INVALID_SOCKET; }
        m_HasPeer = false; m_IsHost = false; m_BoundPort = 0;
        m_State = LinkState::Idle;
    }

    void Send(const void* data, size_t len, bool) override {
        if (m_Sock == INVALID_SOCKET || !m_HasPeer) return;
        sendto(m_Sock, (const char*)data, (int)len, 0, (sockaddr*)&m_Peer, sizeof(m_Peer));
    }

    void Poll(const std::function<void(const uint8_t*, size_t)>& cb) override {
        if (m_Sock == INVALID_SOCKET) return;
        uint8_t buf[1500];
        for (int i = 0; i < 8192; ++i) {
            sockaddr_in from{}; int fl = sizeof(from);
            int n = recvfrom(m_Sock, (char*)buf, sizeof(buf), 0, (sockaddr*)&from, &fl);
            if (n <= 0) {
                if (n < 0 && WSAGetLastError() == WSAECONNRESET) continue;
                break;
            }
            if (from.sin_addr.s_addr != htonl(INADDR_LOOPBACK)) continue;
            const bool s_Hello = n >= 7 && buf[6] == 1;
            if (m_IsHost && (!m_HasPeer || (s_Hello && (from.sin_port != m_Peer.sin_port)))) { m_Peer = from; m_HasPeer = true; }
            else if (!m_HasPeer || from.sin_addr.s_addr != m_Peer.sin_addr.s_addr
                     || from.sin_port != m_Peer.sin_port) continue;
            m_State = LinkState::Connected;
            cb(buf, (size_t)n);
        }
    }

    LinkState State() const override { return m_State; }
    const char* Name() const override { return "LoopbackUdp"; }
    bool IsHost() const override { return m_IsHost; }
    std::string Describe() const override {
        char s[96];
        if (m_IsHost && !m_HasPeer)
            snprintf(s, sizeof(s), "listening 127.0.0.1:%u (waiting peer)", m_BoundPort);
        else if (m_HasPeer) {
            char ip[32]; inet_ntop(AF_INET, &m_Peer.sin_addr, ip, sizeof(ip));
            snprintf(s, sizeof(s), "%s peer %s:%u", m_IsHost ? "host" : "client", ip, ntohs(m_Peer.sin_port));
        } else snprintf(s, sizeof(s), "idle");
        return s;
    }

private:
    bool Open(uint16_t port, std::string& err) {
        Close();
        if (!m_WsaOk) { err = "WSAStartup failed"; return false; }
        m_Sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
        if (m_Sock == INVALID_SOCKET) { err = "socket() failed"; return false; }
        u_long nb = 1; ioctlsocket(m_Sock, FIONBIO, &nb);
        { const int room = 8 * 1024 * 1024; setsockopt(m_Sock, SOL_SOCKET, SO_RCVBUF, (const char*)&room, sizeof room); setsockopt(m_Sock, SOL_SOCKET, SO_SNDBUF, (const char*)&room, sizeof room); }
        { BOOL off = FALSE; DWORD br = 0; WSAIoctl(m_Sock, _WSAIOW(IOC_VENDOR, 12) , &off, sizeof(off), nullptr, 0, &br, nullptr, nullptr); }
        sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons(port);
        inet_pton(AF_INET, kLoopback, &a.sin_addr);
        if (bind(m_Sock, (sockaddr*)&a, sizeof(a)) != 0) {
            err = "bind 127.0.0.1:" + std::to_string(port) + " failed WSA=" + std::to_string(WSAGetLastError());
            Close();
            return false;
        }
        return true;
    }

    bool m_WsaOk = false, m_IsHost = false, m_HasPeer = false;
    uint16_t m_BoundPort = 0;
    SOCKET m_Sock = INVALID_SOCKET;
    sockaddr_in m_Peer{};
    LinkState m_State = LinkState::Idle;
};

std::unique_ptr<ITransport> CreateLoopbackUdpTransport() {
    return std::make_unique<LoopbackUdpTransport>();
}

std::unique_ptr<ITransport> CreateLanUdpTransport() {
    return nullptr;
}
}
