#pragma once
#include "Packet.h"
#include <cmath>
namespace GL::Crowd {
struct Person { float pos[3] = {}; bool usable = false; };
struct Choice { int index = -1; bool move = false; float dist = 0.f; };
constexpr float kSameSpotM = 2.f;
inline Choice Choose(const Person* all, uint32_t n, uint16_t same, const float* at) {
    Choice best; float bestD = 1e30f;
    for (uint32_t i = 0; i < n; ++i) {
        if (!all[i].usable) continue;
        const float dx = all[i].pos[0] - at[0], dy = all[i].pos[1] - at[1], dz = all[i].pos[2] - at[2], d = std::sqrt(dx * dx + dy * dy + dz * dz);
        if (d < bestD) { bestD = d; best.index = (int)i; }
    }
    if (best.index < 0) return best;
    best.dist = bestD; if (bestD <= kSameSpotM) return best;
    best.move = true;
    if (same < n && all[same].usable) { const float dx = all[same].pos[0] - at[0], dy = all[same].pos[1] - at[1], dz = all[same].pos[2] - at[2]; best.index = same; best.dist = std::sqrt(dx * dx + dy * dy + dz * dz); }
    return best;
}
inline bool Fine(const float* f, size_t n, float lim) { for (size_t i = 0; i < n; ++i) if (!std::isfinite(f[i]) || std::fabs(f[i]) > lim) return false; return true; }
inline bool Sane(const CrowdDeathPayload& p) {
    if (p.How > 2 || !Fine(p.Pos, 3, 1e5f)) return false;
    return !p.HaveHit || (Fine(p.A + 4, 8, 1e6f) && Fine(p.C, 12, 1e6f) && Fine(p.D, 7, 1e6f) && Fine(p.B + 3, 3, 1e6f) && Fine(p.B + 7, 3, 1e6f));
}
}
