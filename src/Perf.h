#pragma once
#include <cstdint>
#include <Windows.h>
namespace GL { namespace Perf {
enum Id { Frame, Item, Npc, AiWake, Downed, Resend, PinRec, GtTick, Ui, Draw3D, SetOrder, InPin, OutPin, Activate, Maps, Objectives, Twin, Pose, PoseWork, Crowd, Brain, Break, Net, NetOut, Lobby, Avatar, Ghost, Mission, Memory, Start, Other, Count };
void Add(int id, int64_t ticks);
void Report();
struct Scope {
    int id; LARGE_INTEGER t0;
    explicit Scope(int i) : id(i) { QueryPerformanceCounter(&t0); }
    ~Scope() { LARGE_INTEGER t1; QueryPerformanceCounter(&t1); Add(id, t1.QuadPart - t0.QuadPart); }
};
} }
