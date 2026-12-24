#pragma once
#include <cstddef>
#include <cstdint>
namespace GL::ItemKeys {
constexpr uint64_t kWhich = 0xfff;
inline uint64_t Kin(uint64_t key) { return key & ~kWhich; }
inline uint64_t Mix(uint64_t h, uint64_t v) { for (int b = 0; b < 8; ++b) { h ^= (v >> (b * 8)) & 0xFF; h *= 1099511628211ull; } return h; }
struct Maker {
    uint64_t h, which;
    explicit Maker(uint64_t id) : h(Mix(1469598103934665603ull, id & ~(kWhich << 4))), which(id >> 4 & kWhich) {}
    void Parent(uint64_t id) { h = Mix(h, id); }
    void Type(const uint64_t repo[2]) { h = Mix(Mix(h, repo[0]), repo[1]); }
    void Own(bool host) { h = Mix(h, host ? 0x6a09e667f3bcc908ull : 0xbb67ae8584caa73bull); }
    uint64_t Key() const { return Kin(h) | which; }
};
}
