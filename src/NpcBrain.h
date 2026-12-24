#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include "Packet.h"
namespace GL {
void NpcBrainTick(bool active, bool host, uint64_t nowUs, const std::function<void(PacketType, const void*, size_t, bool)>& send);
void NpcBrainOnPacket(const uint8_t* body, size_t len);
void NpcBrainOnClearScene();
bool NpcBrainHostEntry(uint64_t npcKey, NpcBrainEntry& out, uint64_t& ageMs);
}
