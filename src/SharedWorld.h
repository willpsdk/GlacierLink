#pragma once
#include <cstdint>
#include <functional>
namespace GL {
void InstallSharedWorld(bool dice, bool zones);
void SharedDiceArm(uint64_t sessionSeed);
void SharedWorldOnEntity(const void* entityRef);
void SharedWorldClearScene();
using ZoneSendFn = std::function<void(uint64_t key, bool occupied)>;
void SharedZonesTick(bool active, uint64_t nowUs, const ZoneSendFn& send);
void SharedZonesOnPeer(uint64_t key, bool occupied);
void SharedWorldLogStats();
}
