#pragma once
#include <cstdint>
namespace GL {
bool InstallDownedHooks();
void RemoveDownedHooks();
const char* DownedStatus();
void SetDownedHold(bool hold);
bool LocalDowned();
uint64_t LocalDownedSinceUs();
void DownedLeaveLevel(const char* why);
void ResetDowned();
void DownedRequestRevive();
bool DownedTick();
void DownedAddLook(float dyaw, float dpitch);
bool DownedCameraActive();
void DownedSetFreeLook(bool on);
}
