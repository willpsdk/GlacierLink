#pragma once
#include <cstdint>
#include <cstring>
namespace GL {
inline uint32_t ProtectedHash(const uint8_t* b) { uint32_t h = 0x811c9dc5u; for (int i = 0; i < 8; ++i) { h ^= b[i]; h *= 0x1000193u; } return h; }
inline uint32_t* ProtectedChecksum(const void* at) {
    uint8_t p[16]; std::memcpy(p, at, 16); const uint8_t k = p[0];
    for (int i = 8; i < 15; ++i) p[i] ^= (uint8_t)(k + p[i + 1]);
    p[15] ^= k; uint32_t* c; std::memcpy(&c, p + 8, 8); return c;
}
inline bool ProtectedGet(const void* at, float& v) {
    const uint32_t* c = ProtectedChecksum(at); if (!c) return false;
    uint8_t p[16]; std::memcpy(p, at, 16); const uint32_t sum = *c; const uint8_t k = (uint8_t)sum;
    for (int i = 0; i < 7; ++i) p[i] ^= (uint8_t)(k + p[i + 1]);
    p[7] ^= k; std::memcpy(&v, p, 4); return ProtectedHash(p) == sum;
}
inline bool ProtectedSet(void* at, float v) {
    uint32_t* c = ProtectedChecksum(at); if (!c) return false;
    uint8_t p[16] = {}; std::memcpy(p, &v, 4); const uint32_t sum = ProtectedHash(p); const uint8_t k = (uint8_t)sum;
    p[7] = k; for (int i = 6; i >= 0; --i) p[i] ^= (uint8_t)(k + p[i + 1]);
    std::memcpy(p + 8, &c, 8); p[15] ^= p[0]; for (int i = 14; i >= 8; --i) p[i] ^= (uint8_t)(p[0] + p[i + 1]);
    *c = sum; std::memcpy(at, p, 16); float back = 0; return ProtectedGet(at, back) && back == v;
}
}
