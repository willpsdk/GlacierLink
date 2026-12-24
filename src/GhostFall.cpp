#include "GhostFall.h"
#include "GameAddress.h"
#include "FileLog.h"
#include "NpcPose.h"
#include "SafeMem.h"
#include <Windows.h>
#include <atomic>
#include <cstring>
#include <vector>
namespace GL {
namespace {
const uint32_t kVt = 0x1eed908_rva, kSlot = 11, kUpdate = 0xd55090_rva;
using UpdateFn = void (*)(uint8_t*, uint64_t);
UpdateFn g_Orig = nullptr; std::atomic<bool> g_Down{ false }, g_Reset{ false };
Fall::State g_S; uint8_t* g_Who = nullptr; std::vector<uint8_t> g_Pose; bool g_Told = false;
uint8_t* Parts(uint8_t* r, uint32_t& n) {
    uint16_t c = 0; uint64_t fl = 0; if (!Rd(r + 0x174, c) || !c || !Rd(r + 0x130, fl)) return nullptr;
    n = c; uint8_t* p = (fl >> 62) & 1 ? r + 0x120 : RdPtr<uint8_t>(r, 0x120); return MemOk(p, (size_t)n * 0x50, true) ? p : nullptr;
}
void Hook(uint8_t* r, uint64_t time) {
    if (g_Reset.exchange(false)) { g_S = {}; g_Who = nullptr; g_Pose.clear(); }
    if (g_Who != r) { g_S = {}; g_Who = r; g_Pose.clear(); g_Told = false; }
    if (!g_S.frozen) g_Orig(r, time);
    float h = 0, at[3]; uint32_t n = 0; void* linked = RdPtr<uint8_t>(r, 0x90);
    if (!linked || !NpcPoseHeight(linked, h, at)) { if (g_S.frozen) { g_S = {}; g_Orig(r, time); } return; }
    const bool was = g_S.frozen; const Fall::Do d = Fall::Step(g_S, g_Down, h, at);
    if (!g_S.down) g_Told = false;
    if (d == Fall::Do::Pass) { if (was) g_Orig(r, time); return; }
    uint8_t* p = Parts(r, n); if (!p) return;
    if (d == Fall::Do::Keep) { g_Pose.resize((size_t)n * 0x20); for (uint32_t i = 0; i < n; ++i) std::memcpy(&g_Pose[(size_t)i * 0x20], p + (size_t)i * 0x50, 0x20); return; }
    if (g_Pose.size() != (size_t)n * 0x20) { g_S.frozen = false; return; }
    if (!was) {
        for (uint32_t i = 0; i < n; ++i) { uint8_t* e = p + (size_t)i * 0x50; std::memcpy(e + 0x20, &g_Pose[(size_t)i * 0x20], 0x20); const uint64_t from = time ? time - 1 : 0; std::memcpy(e + 0x40, &from, 8); std::memcpy(e + 0x48, &time, 8); }
        g_Orig(r, time);
        if (!g_Told) { g_Told = true; FileLog("[GL-DN] the partner's body started to get up while down (%.2f m above its lowest): held in the lying pose, %u parts", h - g_S.low, n); }
    }
}
}
bool InstallGhostFall() {
    if (g_Orig) return true;
    uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr); void** slot = (void**)(b + kVt) + kSlot; void* fn = nullptr; DWORD old = 0;
    const bool ok = Rd(slot, fn) && fn == b + kUpdate && VirtualProtect(slot, 8, PAGE_READWRITE, &old);
    if (ok) { g_Orig = (UpdateFn)fn; InterlockedExchangePointer(slot, (void*)&Hook); VirtualProtect(slot, 8, old, &old); }
    FileLog("[GL-DN] downed avatar stays down: %s", ok ? "ready" : "MISMATCH, OFF"); return ok;
}
void GhostFallPeerDown(bool down) { g_Down = down; }
void GhostFallClear() { g_Down = false; g_Reset = true; }
}
