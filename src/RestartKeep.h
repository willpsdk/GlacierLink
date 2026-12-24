#pragma once
#include <cstdint>
#include <functional>
namespace GL {
bool RestartKeepInstall(std::function<void()> tellOther, std::function<bool(void*)> sameLevel);
void RestartKeepArm(bool coopMission);
bool RestartKeepOnLoad(bool frontend, bool same);
void RestartKeepTick(bool playing);
void RestartKeepFollow(const char* why);
bool RestartKeepsLobby();
uint32_t RestartRun();
inline uint64_t RestartSeed(uint64_t seed, uint32_t run) { uint64_t h = seed ^ (run * 0x9E3779B97F4A7C15ull); h ^= h >> 31; h *= 0xBF58476D1CE4E5B9ull; h ^= h >> 29; return h ? h : 1; }
void RestartPeerRun(uint32_t run);
}
