#pragma once
#include <cmath>
#include <cstdint>
namespace GL {
namespace Fall {
enum class Do { Pass, Keep , Freeze  };
struct State { bool down = false, fallen = false, frozen = false; float stand = 0.f, low = 0.f, at[3] = {}; };
inline Do Step(State& s, bool down, float height, const float* at) {
    if (!down) { s = State{}; s.stand = height; return Do::Pass; }
    if (!s.down) { s.down = true; if (s.stand == 0.f) s.stand = height; s.low = height; }
    if (s.frozen) {
        const float dx = at[0] - s.at[0], dy = at[1] - s.at[1], dz = at[2] - s.at[2];
        if (dx * dx + dy * dy + dz * dz < 0.25f) return Do::Freeze;
        s.frozen = s.fallen = false; s.stand = s.low = height;
    }
    if (height < s.low) s.low = height;
    if (!s.fallen && s.low < s.stand - 0.25f) s.fallen = true;
    if (!s.fallen) return Do::Pass;
    if (height > s.low + 0.10f) { s.frozen = true; s.at[0] = at[0]; s.at[1] = at[1]; s.at[2] = at[2]; return Do::Freeze; }
    return height <= s.low + 0.005f ? Do::Keep : Do::Pass;
}
}
bool InstallGhostFall();
void GhostFallPeerDown(bool down);
void GhostFallClear();
}
