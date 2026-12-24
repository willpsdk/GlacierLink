#pragma once
#include "Glacier/ZEntity.h"

namespace GL {
bool InstallHeroGate(bool on);
void HeroGateUsed(const ZEntityRef& prompt, bool theirs);
void HeroGateClear();
bool HeroGateOnly(const ZEntityRef& source);
}
