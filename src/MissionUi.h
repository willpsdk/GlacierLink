#pragma once
#include <cstdint>
namespace GL {
void TickObjectivesBar(bool active, int loadingStage, bool isHost, uint64_t nowUs);
void ObjectivesBarOnClearScene();
}
