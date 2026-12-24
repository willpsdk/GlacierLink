#pragma once
#include "ItemSync.h"
#include <cstdint>
#include <vector>
namespace GL {
struct NoisyItem { uint64_t key; void* body; uint64_t geom, item; };
bool InstallImpactAudio();
void ImpactAudioItems(const std::vector<NoisyItem>& now);
void ImpactAudioTick(const ItemSendFn& send);
void ImpactAudioOnPacket(const uint8_t* body, size_t len);
void ImpactAudioClear();
}
