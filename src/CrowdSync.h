#pragma once
#include "ItemSync.h"
namespace GL {
bool InstallCrowdSync();
void CrowdTick(bool active, const ItemSendFn& send);
void CrowdOnPacket(const uint8_t* body, size_t len);
void CrowdOnClearScene();
}
