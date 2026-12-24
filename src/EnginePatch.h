#pragma once
#include <cstddef>
namespace GL {
bool HookPrologue(unsigned rva, const unsigned char* expect, size_t n, void* hook, void** original);
bool InstallSkipHook();
void RemoveSkipHook();
void SetSkipMode(int m);
unsigned TakeHostSkips();
unsigned SkipBlockedCount();
const char* SkipHookStatus();
int ActiveSkippables();
bool ApplyRemoteSkip();
bool InstallWalkWait(); void ArmWalkWait(bool on); void WalkWaitStage(int loadingStage, int playingStage);
bool InstallAiHold(); void ArmAiHold(bool on);
bool InstallContractProbe(); const char* ContractProbeStatus(); unsigned ContractProbeHits();

bool InstallPlanningCapture(); void* PlanningController(); const char* PlanningStatus(); int TakeStartResult();
int StartContractViaPlanning(const char* p_Id);
}
