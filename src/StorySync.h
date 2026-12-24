#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include "Packet.h"

namespace GL {
using StorySendFn = std::function<void(PacketType, const void*, size_t, bool)>;
void InstallStorySync();
void StoryTick(bool active, bool host, uint64_t nowMs, const StorySendFn& send);
void StoryOnPacket(const uint8_t* body, size_t len);
void StoryOnClearScene();
void StoryLogStats();
}
