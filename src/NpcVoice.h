#pragma once
#include "NpcSync.h"
#include <cstdint>
#include <string>
#include <vector>
namespace GL {
struct VoicePerson { const void* actor; uint64_t key; bool here; };
bool InstallNpcVoice();
void NpcVoicePeople(std::vector<VoicePerson>&& now);
void NpcVoicePeer(bool known, const float at[3]);
void NpcVoicePing(float ms);
void NpcVoiceTick(bool on, const NpcSendFn& send);
void NpcVoiceOnPacket(const uint8_t* body, size_t len);
void NpcVoiceClear();
std::string NpcVoiceShow(uint64_t key);
}
