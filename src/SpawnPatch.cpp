#include "SpawnPatch.h"
#include "GameAddress.h"
#include "FileLog.h"
#include <Windows.h>
#include <cstdint>
#include <cstring>
#include <cstdio>

namespace GL {
namespace {
struct Guard { uint32_t rva; uint8_t bytes[8]; };
const Guard kGuards[] = {
    { 0xef190_rva, { 0x40, 0x53, 0x48, 0x83, 0xec, 0x30, 0x80, 0x3d } },
    { 0x1160f0_rva, { 0x48, 0x89, 0x5c, 0x24, 0x08, 0x57, 0x48, 0x83 } },
};
struct Site { uint32_t rva; uint8_t len; uint8_t orig[7]; uint8_t patched[7]; };
const Site kSites[] = {
    { 0xef1e9_rva, 5, { 0x83, 0xf8, 0x02, 0x75, 0x0e }, { 0x83, 0xf8, 0x7f, 0x75, 0x0e } },
    { 0xef23b_rva, 5, { 0x83, 0xfa, 0x02, 0x74, 0x39 }, { 0x83, 0xfa, 0x7f, 0x74, 0x39 } },
    { 0x1161f9_rva, 7, { 0x44, 0x88, 0x93, 0x78, 0x01, 0x00, 0x00 },
                   { 0xc6, 0x83, 0x78, 0x01, 0x00, 0x00, 0x01 } },
};
bool g_Patched = false;
char g_Status[192] = "not installed";

uint8_t* Base() { return (uint8_t*)GetModuleHandleA(nullptr); }

bool Matches(uint32_t rva, const uint8_t* want, size_t len) {
    __try { return std::memcmp(Base() + rva, want, len) == 0; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool Write(uint32_t rva, const uint8_t* bytes, size_t len) {
    uint8_t* p = Base() + rva;
    DWORD old;
    if (!VirtualProtect(p, len, PAGE_EXECUTE_READWRITE, &old)) return false;
    std::memcpy(p, bytes, len);
    VirtualProtect(p, len, old, &old);
    FlushInstructionCache(GetCurrentProcess(), p, len);
    return true;
}
void Restore() {
    for (const Site& s : kSites) if (Matches(s.rva, s.patched, s.len)) Write(s.rva, s.orig, s.len);
}
}

bool InstallMissionSpawnPatch() {
    if (g_Patched) return true;
    for (const Guard& g : kGuards) {
        if (!Matches(g.rva, g.bytes, sizeof(g.bytes))) {
            sprintf_s(g_Status, "prologue mismatch at +0x%X -> NOT patched, Ghost Mode spawn points stay", g.rva);
            FileLog("[GL-SP] mission spawn patch: %s", g_Status);
            return false;
        }
    }
    for (const Site& s : kSites) {
        if (!Matches(s.rva, s.orig, s.len)) {
            sprintf_s(g_Status, "bytes mismatch at +0x%X -> NOT patched, Ghost Mode spawn points stay", s.rva);
            FileLog("[GL-SP] mission spawn patch: %s", g_Status);
            return false;
        }
    }
    for (const Site& s : kSites) {
        if (!Write(s.rva, s.patched, s.len)) {
            Restore();
            strcpy_s(g_Status, "VirtualProtect failed -> NOT patched");
            FileLog("[GL-SP] mission spawn patch: %s", g_Status);
            return false;
        }
    }
    g_Patched = true;
    sprintf_s(g_Status, "active (+0x%X, +0x%X: Versus uses the contract entrance; +0x%X: Versus loading gate accepts maps without Ghost Mode spawns)",
              kSites[0].rva, kSites[1].rva, kSites[2].rva);
    FileLog("[GL-SP] mission spawn patch: %s", g_Status);
    return true;
}

void RemoveMissionSpawnPatch() {
    if (!g_Patched) return;
    Restore();
    g_Patched = false;
    strcpy_s(g_Status, "removed");
}

const char* MissionSpawnPatchStatus() { return g_Status; }
}
