#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace GL::Fall {
constexpr uint64_t kMixedMs = 3000, kWatchMs = 1500, kOwnMs = 4000;
constexpr float kSide = 6.f, kUp = 3.f, kPart = 14.f, kRun = 5.f, kDrop = 4.f, kHop = 0.5f, kWhole = 0.99f;
constexpr uint64_t kCoverMs = 450;
constexpr double kHoldMs = 300, kRecentMs = 400, kOwnPoseMs = 450, kFellMs = 3000;
enum class Keep : uint8_t { Ramp, Hold, Drop };
inline Keep Shown(bool downHere, bool limp, double downFor, bool fellShown = false) { return !downHere ? (limp && fellShown ? Keep::Drop : Keep::Ramp) : limp ? Keep::Drop : downFor < kHoldMs ? Keep::Hold : Keep::Ramp; }
inline float OwnPose(double sinceFell) { if (!(sinceFell >= 0)) return 0.f; if (sinceFell >= kOwnPoseMs) return 1.f; const float t = (float)(sinceFell / kOwnPoseMs); return t * t * (3 - 2 * t); }
inline bool WaitForCover(bool up, float weight, uint64_t waited) { return up && weight < kWhole && waited < kCoverMs; }
inline void Start(float v[3]) {
    for (int k = 0; k < 3; ++k) if (!std::isfinite(v[k])) v[0] = v[1] = v[2] = 0.f;
    const float side = std::hypot(v[0], v[1]), f = side > kRun ? kRun / side : 1.f; v[0] *= f; v[1] *= f; v[2] = std::clamp(v[2], -kDrop, kHop);
}
struct Speed { float side = 0.f, up = 0.f; };
inline Speed Whole(const float (*v)[3], int n) {
    float m[3] = {}; if (n <= 0) return {};
    for (int i = 0; i < n; ++i) for (int k = 0; k < 3; ++k) m[k] += v[i][k] / (float)n;
    return { std::hypot(m[0], m[1]), m[2] };
}
inline bool Tame(float (*v)[3], int n) {
    if (n <= 0) return false;
    float m[3] = {}; for (int i = 0; i < n; ++i) for (int k = 0; k < 3; ++k) m[k] += v[i][k] / (float)n;
    const float side = std::hypot(m[0], m[1]), f = side > kSide ? kSide / side : 1.f, to[3] = { m[0] * f, m[1] * f, std::min(m[2], kUp) };
    bool changed = f < 1.f || m[2] > kUp;
    for (int i = 0; i < n; ++i) {
        float d[3]; for (int k = 0; k < 3; ++k) d[k] = v[i][k] - m[k];
        const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]), g = len > kPart ? kPart / len : 1.f; if (g < 1.f) changed = true;
        for (int k = 0; k < 3; ++k) v[i][k] = to[k] + d[k] * g;
    }
    return changed;
}
inline bool Watch(uint64_t mixed, uint64_t down, uint64_t now) { return mixed && down && now >= down && now - down < kWatchMs && (mixed >= down || down - mixed < kMixedMs); }
inline bool KeepsOwn(bool byPeer, uint64_t down, uint64_t now, bool handled) { return !byPeer && !handled && down && now >= down && now - down < kOwnMs; }
inline bool Yields(bool host, bool byPeer, uint64_t down, uint64_t now) { return !host && KeepsOwn(byPeer, down, now, false); }
}
