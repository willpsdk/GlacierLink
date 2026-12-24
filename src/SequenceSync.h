#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include "Packet.h"
namespace GL {
using SequenceSendFn = std::function<void(PacketType, const void*, size_t, bool)>;
bool InstallSequenceSync(bool on);
void SequenceBegan(uint8_t* seq);
void SequenceTick(bool active, bool host, uint64_t ms, float pingMs, const SequenceSendFn& send);
void SequenceOnPacket(const uint8_t* b, size_t n);
void SequenceClear();
}
