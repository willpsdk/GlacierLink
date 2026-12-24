#pragma once
#include "Packet.h"
#include <cmath>
#include <cstdint>
namespace GL::Clang {
struct Switch { uint32_t group = 0, state = 0; };
inline Switch Pick(int cls, const uint32_t* t) {
    if (cls < 0 || cls > 3) return {};
    const int at = cls == 0 ? 4 : cls == 2 ? 10 : 6;
    if (t[at] && t[at + 1]) return { t[at], t[at + 1] };
    return t[0] && t[1] ? Switch{ t[0], t[1] } : Switch{};
}
inline bool Near(const float a[3], const float b[3]) { const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2]; return x * x + y * y + z * z < 1.f; }
inline bool Sane(const ItemClangPayload& p) {
    if (!p.Key || p.ClassA > 3 || p.ClassB > 3 || p.Class > 3 || (p.Type > 2 && p.Type != 255)) return false;
    if (!std::isfinite(p.Speed) || p.Speed < 0.f || p.Speed > 1000.f) return false;
    for (float v : p.Pos) if (!std::isfinite(v) || std::fabs(v) > 20000.f) return false;
    return true;
}
}
