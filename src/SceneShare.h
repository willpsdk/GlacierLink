#pragma once
#include <cstdint>
namespace GL {
bool InstallSceneShare();
void SceneLocalUse(uint64_t ms);
void ScenePeerUse(uint64_t ms);
void SceneLeaving();
bool SceneTheirsRunning();
bool SceneStep(const void* seq);
void SceneStepped(bool before);
void SceneShareClear();
bool GhostApplying();
void GhostSetApplying(bool on);
}
