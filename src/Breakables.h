#pragma once
#include "ItemSync.h"
namespace GL {
bool InstallBreakables();
void BreakablesTick(bool active, uint64_t nowMs, const ItemSendFn& send);
void BreakablesOnPacket(const uint8_t* body, size_t len);
void BreakablesOnClearScene();
}
