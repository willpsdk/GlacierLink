#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "NpcTwinLogic.h"
#include "Packet.h"
namespace GL {
using PoseSendFn = std::function<void(PacketType, const void*, size_t, bool)>;
void* NpcPoseMesh(void* actor);
bool NpcPoseHeight(void* linked, float& mean, float* at);
bool NpcPoseInstall();
void NpcPoseWatch(uint64_t key, uint8_t why, uint64_t forMs, uint32_t everyMs = 33, float off = 0.0015f);
Twin::Need NpcPoseNeed(uint64_t key, const float at[3], float toHero, bool lively);
uint32_t NpcPoseNews();
void NpcPoseOnSeen(const uint8_t* body, size_t len);
void NpcPosePing(float ms);
void NpcPoseUnwatch(uint64_t key, uint8_t why);
void NpcPoseCheck(uint64_t key);
uint8_t NpcPoseWatched(uint64_t key);
void NpcPoseClip(uint64_t key, const float* m);
void NpcPoseTick(const PoseSendFn& send, const std::function<void*(uint64_t)>& actorOf, const std::function<int(uint64_t, uint8_t)>& mayMirror, const std::function<uint8_t(void*)>& flagsOf);
struct PoseView { alignas(16) float place[16]; float weight; uint8_t why, flags; bool ready, onOutfit, drawn; double quietMs; uint32_t gapMs; };
bool NpcPoseSee(uint64_t key, PoseView& v);
void NpcPosePlaced(uint64_t key, bool on);
void NpcPoseKeys(std::vector<uint64_t>& out);
uint8_t NpcPoseShown(uint64_t key);
void NpcPoseOnPacket(const uint8_t* body, size_t len);
void NpcPoseClear();
std::string NpcPoseTell(uint64_t key);
bool NpcPoseDrawn(void* actor);
bool NpcPoseFall(const void* limbs, float v[3]);
uint32_t NpcPoseLed(uint64_t key);
float NpcPoseWeight(uint64_t key);
bool NpcPoseRead(void* actor, float (*out)[3], int count);
}
