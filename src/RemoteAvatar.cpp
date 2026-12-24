#include "RemoteAvatar.h"
#include <cstring>

namespace GL {

SMatrix InterpolateSnapshots(const TransformSnapshot& a, const TransformSnapshot& b, int count, uint64_t nowUs, float delayMs) {
    float pos[3];
    std::memcpy(pos, b.T.Pos, sizeof(pos));
    if (count >= 2 && b.RecvUs > a.RecvUs) {
        const double renderT = (double)nowUs - (double)delayMs * 1000.0;
        float t = (float)((renderT - (double)a.RecvUs) / (double)(b.RecvUs - a.RecvUs));
        t = t < 0.f ? 0.f : (t > 1.5f ? 1.5f : t);
        for (int i = 0; i < 3; ++i)
            pos[i] = a.T.Pos[i] + (b.T.Pos[i] - a.T.Pos[i]) * t;
    }
    SMatrix world{};
    world.XAxis = float4(b.T.XAxis[0], b.T.XAxis[1], b.T.XAxis[2], 0.f);
    world.YAxis = float4(b.T.YAxis[0], b.T.YAxis[1], b.T.YAxis[2], 0.f);
    world.ZAxis = float4(b.T.ZAxis[0], b.T.ZAxis[1], b.T.ZAxis[2], 0.f);
    world.Trans = float4(pos[0], pos[1], pos[2], 1.f);
    return world;
}

}
