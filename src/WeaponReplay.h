#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include "Packet.h"

class ZHM5ItemWeapon;
class ZEntityRef;
namespace GL {
using ShotSendFn = std::function<void(PacketType, const void*, size_t, bool)>;
bool InstallWeaponReplay();
void* InstallNearHook(uint32_t rva, const uint8_t* expected, int n, void* hook);
const char* WeaponReplayStatus();
void WeaponReplayTick(const ShotSendFn& send);
void WeaponReplayOnEndFire(const ZEntityRef& weapon);
void WeaponReplaySetActive(bool active);
void WeaponReplayOnLocalFire(ZHM5ItemWeapon* w, bool mayStartSound, const ShotSendFn& send);
bool WeaponReplayInProgress();
bool WeaponReplayBlockNpcHit(const void* hitInfo);
uint64_t WeaponReplayPeerShotMs();
int WeaponReplayNpcShot(const NpcShotPayload& p);
void WeaponReplayOnPacket(const uint8_t* body, size_t len);
void WeaponReplayOnClearScene();
void WeaponReplayWatchHits(int n);
bool HeroAiStateEnd(int id);
bool HeroAiStateActive(int id);
void HeroForceMovement(void* hero, int type);
}
