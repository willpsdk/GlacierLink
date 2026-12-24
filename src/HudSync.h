#pragma once
#include <cstdint>
namespace GL {
bool InstallHudSync();
void RemoveHudSync();
void HudBodyFound(const char* id);
void HudClear();
bool HudLoudest(void*& who, uint32_t& how);
}
