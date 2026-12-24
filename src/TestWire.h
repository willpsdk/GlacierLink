#pragma once
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include "SecondGame.h"
namespace GL {
class TestWire {
    struct Item { uint64_t due, order; uint8_t channel; std::vector<uint8_t> bytes; };
    SOCKET door = INVALID_SOCKET, line = INVALID_SOCKET, trying = INVALID_SOCKET; std::vector<uint8_t> in, out; std::vector<Item> waiting;
    uint64_t order = 0, last[8] = {}, retry = 0; uint32_t seed = 0x9E3779B9u; int port = 0, delay = 0, jitter = 0, loss = 0; bool host = false, lost = false;
    static uint64_t Us() { LARGE_INTEGER f, c; QueryPerformanceFrequency(&f); QueryPerformanceCounter(&c); return (uint64_t)(c.QuadPart / f.QuadPart) * 1000000 + (uint64_t)(c.QuadPart % f.QuadPart) * 1000000 / (uint64_t)f.QuadPart; }
    uint32_t Dice(uint32_t n) { seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5; return n ? seed % n : 0; }
    static void Quiet(SOCKET s) { u_long on = 1; ioctlsocket(s, FIONBIO, &on); int one = 1, big = 1 << 20; setsockopt(s, IPPROTO_TCP, TCP_NODELAY, (char*)&one, 4); setsockopt(s, SOL_SOCKET, SO_SNDBUF, (char*)&big, 4); setsockopt(s, SOL_SOCKET, SO_RCVBUF, (char*)&big, 4); }
    static void Shut(SOCKET& s) { if (s != INVALID_SOCKET) closesocket(s); s = INVALID_SOCKET; }
    sockaddr_in Address() const { sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((u_short)port); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK); return a; }
    void Connect() {
        const auto a = Address();
        if (host) { const SOCKET n = accept(door, nullptr, nullptr); if (n != INVALID_SOCKET) { Quiet(n); line = n; } return; }
        if (trying != INVALID_SOCKET) {
            fd_set yes, no; FD_ZERO(&yes); FD_ZERO(&no); FD_SET(trying, &yes); FD_SET(trying, &no); timeval none{};
            if (select(0, nullptr, &yes, &no, &none) <= 0) return;
            if (FD_ISSET(trying, &no)) { Shut(trying); return; }
            line = trying; trying = INVALID_SOCKET; return;
        }
        if (Us() < retry) return; retry = Us() + 500000;
        trying = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); if (trying == INVALID_SOCKET) return;
        Quiet(trying); if (connect(trying, (const sockaddr*)&a, sizeof a) && WSAGetLastError() != WSAEWOULDBLOCK) Shut(trying);
    }
public:
#pragma pack(push, 1)
    struct Head { uint16_t size; uint8_t channel, reliable; uint64_t sent; };
#pragma pack(pop)
    static bool Wanted(std::string* values = nullptr) { char v[64]; const DWORD n = GetEnvironmentVariableA("GLACIERLINK_TEST_WIRE", v, sizeof v); const bool set = n && n < sizeof v; if (!set && !SecondGame::Open()) return false; if (values) *values = set ? v : SecondGame::kRoom; return true; }
    ~TestWire() { Pump(); Shut(trying); Shut(line); Shut(door); }
    bool Open(bool owner) {
        std::string v; if (!Wanted(&v) || sscanf_s(v.c_str(), "%d %d %d %d", &port, &delay, &jitter, &loss) < 1 || port < 1024 || port > 65535) return false;
        WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); host = owner; seed ^= GetCurrentProcessId() * 2654435761u; if (!seed) seed = 1; if (!host) return true;
        const auto a = Address(); door = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP); if (door == INVALID_SOCKET) return false; Quiet(door); return !bind(door, (const sockaddr*)&a, sizeof a) && !listen(door, 1);
    }
    bool Connected() const { return line != INVALID_SOCKET; }
    bool Lost() const { return lost; }
    bool Send(const void* d, size_t n, uint8_t channel, bool reliable) {
        if (!Connected() || n > 0xffff || out.size() > (64u << 20)) return false;
        const Head h{ (uint16_t)n, channel, (uint8_t)reliable, Us() }; out.insert(out.end(), (const uint8_t*)&h, (const uint8_t*)&h + sizeof h); out.insert(out.end(), (const uint8_t*)d, (const uint8_t*)d + n); return true;
    }
    void Pump() {
        if (lost) return; if (!Connected()) { Connect(); if (!Connected()) return; }
        size_t gone = 0; while (gone < out.size()) { const int k = send(line, (const char*)out.data() + gone, (int)(std::min)(out.size() - gone, (size_t)65536), 0); if (k <= 0) { if (WSAGetLastError() != WSAEWOULDBLOCK) lost = true; break; } gone += k; }
        out.erase(out.begin(), out.begin() + gone);
        for (char b[65536];;) { const int k = recv(line, b, sizeof b, 0); if (k > 0) { in.insert(in.end(), b, b + k); continue; } if (!k || WSAGetLastError() != WSAEWOULDBLOCK) lost = true; break; }
        size_t at = 0;
        for (Head h; at + sizeof h <= in.size(); at += sizeof h + h.size) {
            std::memcpy(&h, in.data() + at, sizeof h); if (at + sizeof h + h.size > in.size()) break;
            const bool hit = (int)Dice(100) < loss; if (hit && !h.reliable) continue;
            uint64_t due = h.sent + (uint64_t)delay * 1000 + Dice((uint32_t)jitter * 1000); if (hit) due += (uint64_t)delay * 2000 + 30000;
            if (h.reliable) { uint64_t& l = last[h.channel & 7]; due = l = (std::max)(l, due); }
            waiting.push_back({ due, order++, h.channel, { in.begin() + at + sizeof h, in.begin() + at + sizeof h + h.size } });
        }
        in.erase(in.begin(), in.begin() + at); std::sort(waiting.begin(), waiting.end(), [](const Item& a, const Item& b) { return a.due != b.due ? a.due > b.due : a.order > b.order; });
    }
    bool Receive(uint8_t* to, size_t room, uint32_t& n, uint8_t& channel) {
        while (!waiting.empty() && waiting.back().due <= Us()) { Item i = std::move(waiting.back()); waiting.pop_back(); if (i.bytes.size() > room) continue; n = (uint32_t)i.bytes.size(); channel = i.channel; if (n) std::memcpy(to, i.bytes.data(), n); return true; }
        return false;
    }
};
}
