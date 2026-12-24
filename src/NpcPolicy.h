#pragma once
#include <cstdint>
namespace NpcPolicy {
constexpr bool newer(uint32_t incoming, uint32_t last) {
    return incoming != last && uint32_t(incoming - last) < 0x80000000u;
}
constexpr bool acceptWalk(uint32_t epoch, uint32_t incoming, bool known, uint32_t last, uint32_t seq) {
    return epoch == incoming && (!known || newer(seq,last));
}
constexpr bool correctDrift(bool correcting, float metres, uint64_t elapsed) {
    return correcting ? metres > 0.35f : (metres > 2.0f || (metres > 0.75f && elapsed >= 300));
}
constexpr bool exitStalled(bool gateGuest, uint8_t flags, int64_t end, int64_t clock, int64_t grace) {
    return (end<=0 && (!(flags&0x20) || gateGuest)) || (end>0 && clock>end && clock-end>grace);
}
constexpr bool combatPriority(uint8_t cls) { return cls==5 || cls==8 || cls==9 || cls==11 || cls==13 || cls==15; }
}
