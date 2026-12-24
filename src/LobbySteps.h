#pragma once
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <string>
#include <windows.h>

namespace GL::LobbySteps {
using MakeFn = void (*)(void*, void*, void*);
using MemoryFn = void* (*)(void*, size_t);
constexpr uint32_t kPlainId = 0x618966d, kIdleId = 0xce0ccde, kLocalId = 0xd82d158, kConnectedId = 0xf7b559f, kCreateId = 0x44f8c95, kJoinId = 0x97e2a2f, kConnectingId = 0xf20dd03;
constexpr size_t kStateSize = 0x28;

struct Kit { MemoryFn memory = nullptr; void **idle = nullptr, **create = nullptr, **join = nullptr, **connecting = nullptr, **connected = nullptr; };
inline Kit g_Kit;

inline MemoryFn MemoryOf(const uint8_t* localMake) {
    const uint8_t want[] = { 0xba, 0x38, 0, 0, 0, 0x49, 0x8b, 0xc8, 0xe8 };
    for (size_t i = 0; i < sizeof want; ++i) if (localMake[0x10 + i] != want[i]) return nullptr;
    return (MemoryFn)(localMake + 0x1d + *(const int32_t*)(localMake + 0x19));
}
inline std::string GameVersion(HMODULE game) {
    const HRSRC place = FindResourceW(game, MAKEINTRESOURCEW(1), MAKEINTRESOURCEW(16)); if (!place) return {};
    const HGLOBAL held = LoadResource(game, place); const uint8_t* data = held ? (const uint8_t*)LockResource(held) : nullptr; const size_t size = SizeofResource(game, place);
    for (size_t i = 0; data && i + 16 <= size; i += 4) {
        uint32_t v[4]; memcpy(v, data + i, sizeof v); if (v[0] != 0xfeef04bd) continue;
        char text[48]; snprintf(text, sizeof text, "%u.%u.%u.%u", v[2] >> 16, v[2] & 0xffff, v[3] >> 16, v[3] & 0xffff); return text;
    }
    return {};
}
inline std::string NameIn(const wchar_t* line) {
    const wchar_t* at = line ? wcsstr(line, L"-epicusername=") : nullptr; if (!at) return {};
    const bool wrapped = at > line && at[-1] == L'"'; at += 14;
    const bool quoted = *at == L'"'; if (quoted) ++at;
    const wchar_t* end = at; while (*end && *end != L'"' && (quoted || wrapped || *end != L' ')) ++end;
    const int n = (int)(end - at), size = n ? WideCharToMultiByte(CP_UTF8, 0, at, n, nullptr, 0, nullptr, nullptr) : 0;
    std::string out(size > 0 ? size : 0, 0); if (size > 0) WideCharToMultiByte(CP_UTF8, 0, at, n, out.data(), size, nullptr, nullptr);
    return out;
}
inline bool HasChild(const uint8_t* s) {
    const uint16_t n = *(const uint16_t*)(s - 4); if (!n) return false;
    const uint64_t* p = (const uint64_t*)(s + n);
    if (*p & 1) { const uint8_t* b = (const uint8_t*)(*p & ~1ull); p = (const uint64_t*)(b + *(const uint16_t*)(b + 0x1c)); }
    return p != nullptr;
}
inline uint64_t* Stay(uint64_t* out) { out[0] = out[1] = out[2] = 0; return out; }
inline void Make(void** table, void* machine, void* owner, void* memory) {
    void** s = (void**)g_Kit.memory(memory, kStateSize);
    s[0] = table; s[1] = machine; s[2] = owner; *(uint32_t*)(s + 3) = 0; s[4] = owner;
}
inline void MakeIdle(void* a, void* b, void* c) { Make(g_Kit.idle, a, b, c); }
inline void MakeCreate(void* a, void* b, void* c) { Make(g_Kit.create, a, b, c); }
inline void MakeJoin(void* a, void* b, void* c) { Make(g_Kit.join, a, b, c); }
inline void MakeConnecting(void* a, void* b, void* c) { Make(g_Kit.connecting, a, b, c); }
inline void MakeConnected(void* a, void* b, void* c) { Make(g_Kit.connected, a, b, c); }
inline uint64_t* Go(uint64_t* out, MakeFn make, uint32_t id, uint64_t target) { out[0] = (uint64_t)make; out[1] = target; out[2] = id; return out; }
inline uint64_t* Inside(uint8_t* state, uint64_t* out, MakeFn make, uint32_t id) { return Go(out, make, id, *(uint64_t*)(state + 0x10) | 1); }
inline uint64_t* Beside(uint8_t* state, uint64_t* out, MakeFn make, uint32_t id) {
    uint8_t* machine = *(uint8_t**)(state + 8); uint8_t* first = *(uint8_t**)(machine + 8); uint64_t owner = 0; bool outer = true;
    if (first) first += *(uint16_t*)(first + 0x1c);
    if (first != state) {
        uint64_t* above = (uint64_t*)(state - *(uint16_t*)(state - 6));
        if (*above & 1) above = (uint64_t*)(*above & ~1ull);
        if (above) { owner = above[2]; outer = false; }
    }
    if (outer) owner = *(uint64_t*)(machine + 0x68);
    if (!owner) owner = *(uint64_t*)(state + 0x10);
    return Go(out, make, id, owner | 2);
}
inline uint64_t* ToIdle(uint8_t* s, uint64_t* out) { return Beside(s, out, MakeIdle, kIdleId); }
inline uint64_t* ToCreate(uint8_t* s, uint64_t* out) { return Beside(s, out, MakeCreate, kCreateId); }
inline uint64_t* ToJoin(uint8_t* s, uint64_t* out) { return Beside(s, out, MakeJoin, kJoinId); }
inline uint64_t* ToConnecting(uint8_t* s, uint64_t* out) { return Inside(s, out, MakeConnecting, kConnectingId); }
inline uint64_t* ToConnected(uint8_t* s, uint64_t* out) { return Inside(s, out, MakeConnected, kConnectedId); }
}
