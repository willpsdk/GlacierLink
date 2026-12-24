#pragma once
#include <cstdint>
#include <cstddef>
namespace GhostTrace {
bool Enabled();
void Install();
void Shutdown();
void OpenWindow(double ms, const char* why);
void Event(const char* fmt, ...);
void ReadyMark(const char* what, bool isLoad);
void ActorsBegin(); void ActorAdd(void* actor, int kind, const char* name); int ActorsEnd();
void HitmenSnapshot(void** out, int cap, int* n);
bool TakeRebuildRequest();
void TagPtr(const void* p, char* out, size_t cap);
    void SafeZStr(const void* zs, char* out, size_t cap);
    uint64_t SafeQ(const void* p);
    size_t SafeCopy(void* dst, const void* src, size_t n);
    void HexDump(char* out, size_t cap, const void* p, size_t n);
    void Stack(const char* tag, int skip);
    uint32_t TagBusyCount();
void Shim(const char* name, const void* p, size_t n, const char* fmt, ...);
void* GhostDest(); void* GhostAspect(); void* GhostArg(); bool GhostCharacter(uint64_t* ref, uint64_t* iface); uint64_t GhostDestLastTick(); uint64_t GhostDestCalls(); void ResetGhostCapture();
size_t SafeReadPub(void* dst, const void* src, size_t n);
bool OriginalMatches(uint32_t rva, const uint8_t* ex, size_t n);
bool CaptureActive(); const char* CaptureReport();
uint64_t SpawnSelectInfo(void** thisp, uint32_t* chosen, uint64_t* tick);
}
#define GT_SHIM(name, p, n, ...) do { if (GhostTrace::Enabled()) GhostTrace::Shim(name, p, n, __VA_ARGS__); } while (0)
