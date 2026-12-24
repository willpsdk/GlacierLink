#pragma once
#include <cstdint>
#include <Glacier/ZEntity.h>
namespace GL {
bool ReviveActionTick(bool want, const float pos[3]);
bool ReviveActionOwns(ZEntityRef entity);
void ReviveActionOnOutPin(ZEntityRef entity, uint32_t pinId);
bool ReviveActionConsume();
void ReviveActionReset();
const char* ReviveActionStatus();
}
