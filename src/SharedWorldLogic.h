#pragma once
#include <cstdint>
namespace GL::SharedWorld {
constexpr uint64_t kStart = 1469598103934665603ull;
inline uint64_t Mix(uint64_t h, uint64_t v) { h ^= v + 0x9E3779B97F4A7C15ull + (h << 6) + (h >> 2); h ^= h >> 30; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 27; h *= 0x94D049BB133111EBull; return h ^ (h >> 31); }
inline uint32_t Roll(uint64_t session, uint64_t key, uint32_t n) { const uint64_t h = Mix(Mix(session, key), n); return (uint32_t)(h ^ (h >> 32)); }
inline uint32_t NoMinusOne(uint32_t v) { return v == 0xFFFFFFFFu ? 0x5EEDu : v; }
inline uint8_t ZoneState(bool own, bool peer, bool registered) { return (own || (peer && registered)) ? 1 : 0; }
}
