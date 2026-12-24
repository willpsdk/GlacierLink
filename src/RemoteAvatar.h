#pragma once
#include <cstdint>
#include "Packet.h"
#include "Glacier/ZMath.h"

namespace GL {

struct TransformSnapshot {
    uint64_t RecvUs = 0;
    uint32_t Seq = 0;
    TransformPayload T{};
};

SMatrix InterpolateSnapshots(const TransformSnapshot& a, const TransformSnapshot& b, int count, uint64_t nowUs, float delayMs);

}
