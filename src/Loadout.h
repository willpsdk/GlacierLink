#pragma once
#include <string>
namespace GL {
bool InstallLoadout();
void LoadoutTick(bool playing);
void LoadoutOnClearScene();
std::string GiveItem(const std::string& id);
}
