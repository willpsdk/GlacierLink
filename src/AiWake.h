#pragma once
#include <cstdint>
#include <functional>

namespace GL {
bool InstallAiWake();
bool AiWakeLeaving(void* actor);
void AiWakeVisit(const std::function<void(void* actor, void* behaviour)>& fn);
bool AiWakeIsAct(void* behaviour);
void AiWakeTick(bool inMission, bool fix, uint64_t nowUs);
void AiWakeOnClearScene();
void AiWakeSetStopOrders(bool on);
}
