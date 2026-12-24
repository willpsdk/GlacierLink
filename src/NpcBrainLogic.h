#pragma once
#include <cmath>
#include <cstdint>
#include "Packet.h"
namespace GL::Brain {
enum class Diff : uint8_t { Same, Place, Phase, Act, Behaviour, Missing, COUNT };
inline const char* DiffName(Diff d) {
    switch (d) { case Diff::Same: return "same"; case Diff::Place: return "same activity, other place"; case Diff::Phase: return "same activity, other phase";
                 case Diff::Act: return "other activity"; case Diff::Behaviour: return "other behaviour"; case Diff::Missing: return "not active here"; default: return "?"; }
}
constexpr float kPlaceM = 2.0f;
inline float Dist(const float a[3], const float b[3]) { const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2]; return std::sqrt(x * x + y * y + z * z); }
inline Diff Compare(const NpcBrainEntry& host, const NpcBrainEntry* mine) {
    if (!mine) return Diff::Missing;
    if (host.Behaviour != mine->Behaviour) return Diff::Behaviour;
    if (host.Act != mine->Act) return Diff::Act;
    if (host.State != mine->State) return Diff::Phase;
    return Dist(host.Pos, mine->Pos) > kPlaceM ? Diff::Place : Diff::Same;
}
inline bool Changed(const NpcBrainEntry& a, const NpcBrainEntry& b) { return a.Behaviour != b.Behaviour || a.Act != b.Act || a.State != b.State; }
inline bool NewerSeq(uint32_t in, uint32_t last) { return in != last && uint32_t(in - last) < 0x80000000u; }
inline bool Valid(const NpcBrainEntry& e) {
    if (!e.Key || e.State > 8) return false;
    for (float v : e.Pos) if (!std::isfinite(v) || std::fabs(v) > 1.0e5f) return false;
    return true;
}
}
