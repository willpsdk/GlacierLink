#include "HudSync.h"
#include "HudLogic.h"
#include "GameAddress.h"
#include "EnginePatch.h"
#include "FileLog.h"
#include "NpcSync.h"
#include "WeaponReplay.h"
#include "NpcTwinLogic.h"
#include "Hooks.h"
#include <Windows.h>
#include <atomic>
#include <intrin.h>
#include <cstring>
#include <mutex>
namespace GL {
namespace {
const unsigned kReport = 0xbf020_rva, kMarkerVt = 0x1d69138_rva, kMarker = 0x122190_rva, kIconSet = 0x15d770_rva;
constexpr unsigned char kReportBytes[16] = { 0x40,0x53,0x55,0x57,0x48,0x83,0xec,0x70,0x4c,0x89,0x64,0x24,0x68,0x48,0x8b,0xea };
constexpr unsigned char kIconBytes[19] = { 0x48,0x89,0x5c,0x24,0x18,0x48,0x89,0x74,0x24,0x20,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57 };
using ReportFn = void (*)(unsigned char*, void*); ReportFn g_Report = nullptr;
using MarkerFn = void (*)(void*, void*); MarkerFn g_Marker = nullptr;
using IconFn = void (*)(void*, int, float, float, void*); IconFn g_Icon = nullptr;
thread_local bool t_Peers = false;
void* ActorOf(unsigned char* control) { __try { return *(void**)(control + 0x40); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }
void ReportHook(unsigned char* control, void* damage) {
    const bool was = t_Peers; t_Peers = NpcSyncPeerCaused(ActorOf(control)); g_Report(control, damage); t_Peers = was;
}
void MarkerHook(void* listener, void* event) {
    if (!t_Peers && !Hud::OthersMark(WeaponReplayPeerShotMs(), NpcSyncOwnActionMs(), GetTickCount64())) {
        static std::atomic<int> shown{ 0 }; int kind = -1; __try { kind = *(const int*)((const char*)event + 0x10); } __except (EXCEPTION_EXECUTE_HANDLER) {}
        if (shown++ < 60) FileLog("[GL-HUD] kill-message marker shown, kind %d, from exe+0x%llx", kind, (unsigned long long)((uintptr_t)_ReturnAddress() - (uintptr_t)GetModuleHandleA(nullptr)));
        g_Marker(listener, event); return; }
    static std::atomic<int> n{ 0 }; if (n++ < 20) FileLog("[GL-HUD] kill marker not shown: the partner did it");
}
void IconHook(void* actor, int state, float from, float to, void* id) { g_Icon(actor, Twin::LocalIcon(state, NpcSyncIconQuiet(actor)), from, to, id); }
const unsigned kLoadFail = 0x9f2c20_rva;
constexpr unsigned char kLoadFailBytes[21] = { 0x48,0x8b,0xc4,0x55,0x56,0x41,0x56,0x48,0x8d,0xa8,0xc8,0xfc,0xff,0xff,0x48,0x81,0xec,0x20,0x04,0,0 };
using LoadFailFn = uint64_t (*)(int*, void*, void*, void*, void*); LoadFailFn g_LoadFail = nullptr;
int StatusOf(const int* p) { __try { return *p; } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; } }
uint64_t LoadFailHook(int* status, void* a, void* b, void* c, void* d) {
    if (const int s = StatusOf(status); s != 0 && s != 2) FileLog("[GL-SAVE] the game could not load a save (status 0x%X%s)", s, s == 5 ? ": index and data do not match, or are empty" : "");
    return g_LoadFail(status, a, b, c, d);
}
const unsigned kRivalPicture = 0x4832b0_rva;
constexpr unsigned char kRivalPictureBytes[15] = { 0x48,0x89,0x74,0x24,0x20,0x57,0x48,0x83,0xec,0x20,0x48,0x83,0x79,0x18,0x00 };
using RivalPictureFn = void (*)(void*, void*); RivalPictureFn g_RivalPicture = nullptr;
void RivalPictureHook(void*, void*) { static std::atomic<int> n{ 0 }; if (n++ < 20) FileLog("[GL-HUD] the versus picture for the other player is not sent"); }
const unsigned kTallyA = 0x423030_rva, kTallyB = 0x425740_rva, kSay = 0xa2c8d0_rva, kNoteA = 0xb1e7a0_rva, kNoteB = 0xb1e830_rva;
constexpr unsigned char kTallyABytes[29] = { 0x48,0x8b,0xc4,0x48,0x89,0x50,0x10,0x48,0x89,0x48,0x08,0x53,0x56,0x57,0x41,0x54,0x41,0x55,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0xd0,0x01,0,0 };
constexpr unsigned char kTallyBBytes[20] = { 0x48,0x89,0x54,0x24,0x10,0x53,0x57,0x41,0x54,0x41,0x56,0x41,0x57,0x48,0x81,0xec,0xa0,0,0,0 };
constexpr unsigned char kSayBytes[18] = { 0x48,0x89,0x5c,0x24,0x08,0x48,0x89,0x74,0x24,0x10,0x57,0x48,0x81,0xec,0x90,0,0,0 };
using TallyFn = void (*)(unsigned char*, void**); TallyFn g_TallyA = nullptr, g_TallyB = nullptr;
using SayFn = void (*)(void*, const unsigned*, unsigned, unsigned char); SayFn g_Say = nullptr;
std::mutex g_BodyMu; Hud::Bodies g_Bodies; std::atomic<uint32_t> g_Kept{ 0 };
std::atomic<void*> g_LoudWho{ nullptr }; std::atomic<uint32_t> g_LoudHow{ 0 }; std::atomic<uint64_t> g_LoudMs{ 0 };
bool Totals(unsigned char* self, uint32_t (&out)[4]) { __try { std::memcpy(out, *(unsigned char**)(self + 8) + 0xb0, 16); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void PutTotals(unsigned char* self, const uint32_t (&in)[4]) { __try { std::memcpy(*(unsigned char**)(self + 8) + 0xb0, in, 16); } __except (EXCEPTION_EXECUTE_HANDLER) {} }
void* WhoOf(void** entry) { __try { return entry[1]; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }
void Tally(TallyFn f, unsigned char* self, void** entry) {
    uint32_t was[4] = {}, now[4] = {}; void* who = WhoOf(entry); const bool known = who && Totals(self, was); f(self, entry); if (!known || !Totals(self, now) || !std::memcmp(was, now, 16)) return;
    if (NpcSyncShownSlot(who)) { PutTotals(self, was); if (g_Kept++ == 0) FileLog("[GL-HUD] the alarm state of a person of the other game is left out of this player's status"); return; }
    const uint64_t ms = GetTickCount64(); for (const int i : { 0, 2 }) if (now[i] > was[i] && now[i] >= 7 && now[i] <= 8 && (now[i] >= g_LoudHow || ms - g_LoudMs > 700)) { g_LoudWho = who; g_LoudHow = now[i]; g_LoudMs = ms; }
}
void TallyAHook(unsigned char* self, void** entry) { Tally(g_TallyA, self, entry); }
void TallyBHook(unsigned char* self, void** entry) { Tally(g_TallyB, self, entry); }
bool TextOf(const unsigned* s, char (&out)[96]) { __try { const size_t n = s[0] & 0x3fffffff; const char* p = *(const char* const*)(s + 2); if (!p) return false; size_t i = 0; for (; i < n && i < 95; ++i) out[i] = p[i]; out[i] = 0; return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void SayHook(void* self, const unsigned* text, unsigned a, unsigned char b) {
    const uintptr_t from = (uintptr_t)_ReturnAddress() - (uintptr_t)GetModuleHandleA(nullptr); char t[96] = "?"; TextOf(text, t); const uint64_t now = GetTickCount64();
    const bool event = (from > kNoteA && from < kNoteA + 0x8b) || (from > kNoteB && from < kNoteB + 0x170);
    bool body, show = true; { std::lock_guard<std::mutex> l(g_BodyMu); body = Hud::IsBody(t, std::strlen(t)) || (event && g_Bodies.Recent(now)); if (body) show = g_Bodies.Show(now); }
    static std::atomic<uint32_t> n{ 0 }; if (n++ < 200) FileLog("[GL-HUD] message '%s' from exe+0x%llx%s", t, (unsigned long long)from, show ? "" : ": not shown, this body or another one was just reported");
    if (show) g_Say(self, text, a, b);
}
const unsigned kTextCopy = 0x545d0_rva, kGhostModeText = 0xf1154f94;
struct GameText { unsigned size, pad; const char* text; }; const GameText kTitle{ 0x80000000u | 11u, 0, "GlacierLink" };
class Texts { public: DECLARE_DETOUR_WITH_CONTEXT(Texts, bool, OnText, ZUIText* th, int32 nNameHash, ZString& sResult, int32_t& outMarkupResult); };
DEFINE_DETOUR_WITH_CONTEXT(Texts, bool, OnText, ZUIText* th, int32 nNameHash, ZString& sResult, int32_t& outMarkupResult) {
    if ((unsigned)nNameHash != kGhostModeText) return HookResult<bool>(HookAction::Continue());
    const bool r = p_Hook->CallOriginal(th, nNameHash, sResult, outMarkupResult); if (!r) return HookResult<bool>(HookAction::Return(), false);
    ((void* (*)(void*, const void*))((unsigned char*)GetModuleHandleA(nullptr) + kTextCopy))(&sResult, &kTitle);
    static std::atomic<bool> told{ false }; if (!told.exchange(true)) FileLog("[GL-HUD] the menus say GlacierLink instead of Ghost Mode");
    return HookResult<bool>(HookAction::Return(), true);
}
Texts g_Texts;
bool SwapMarker() {
    unsigned char* b = (unsigned char*)GetModuleHandleA(nullptr); void** slot = (void**)(b + kMarkerVt) + 1; DWORD old = 0;
    __try { if (*slot != b + kMarker) return false; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false;
    g_Marker = (MarkerFn)(b + kMarker); InterlockedExchangePointer(slot, (void*)&MarkerHook); VirtualProtect(slot, 8, old, &old); return true;
}
}
bool InstallHudSync() {
    static int done = -1; if (done >= 0) return done == 1;
    const bool report = HookPrologue(kReport, kReportBytes, sizeof kReportBytes, (void*)&ReportHook, (void**)&g_Report), marker = report && SwapMarker();
    const bool icon = HookPrologue(kIconSet, kIconBytes, sizeof kIconBytes, (void*)&IconHook, (void**)&g_Icon);
    FileLog("[GL-HUD] kill marker only for this player's kills: %s, icons over shown NPCs: %s", marker ? "ready" : "MISMATCH, OFF", icon ? "ready" : "MISMATCH, OFF");
    if (!HookPrologue(kLoadFail, kLoadFailBytes, sizeof kLoadFailBytes, (void*)&LoadFailHook, (void**)&g_LoadFail)) FileLog("[GL-SAVE] load errors are not logged: MISMATCH");
    if (!HookPrologue(kRivalPicture, kRivalPictureBytes, sizeof kRivalPictureBytes, (void*)&RivalPictureHook, (void**)&g_RivalPicture)) FileLog("[GL-HUD] the versus picture stays: MISMATCH");
    const bool ta = HookPrologue(kTallyA, kTallyABytes, sizeof kTallyABytes, (void*)&TallyAHook, (void**)&g_TallyA), tb = ta && HookPrologue(kTallyB, kTallyBBytes, sizeof kTallyBBytes, (void*)&TallyBHook, (void**)&g_TallyB);
    const bool say = HookPrologue(kSay, kSayBytes, sizeof kSayBytes, (void*)&SayHook, (void**)&g_Say);
    FileLog("[GL-HUD] status of this player only: %s, body messages once: %s", tb ? "ready" : "MISMATCH, OFF", say ? "ready" : "MISMATCH, OFF");
    Hooks::ZUIText_TryGetTextFromNameHash->AddDetour(&g_Texts, &Texts::OnText);
    done = marker && icon; return done == 1;
}
bool HudLoudest(void*& who, uint32_t& how) { who = g_LoudWho; how = g_LoudHow; return who && GetTickCount64() - g_LoudMs < 700; }
void RemoveHudSync() { Hooks::ZUIText_TryGetTextFromNameHash->RemoveDetoursWithContext(&g_Texts); }
void HudBodyFound(const char* id) { std::lock_guard<std::mutex> l(g_BodyMu); g_Bodies.Found(id && *id ? id : "?", GetTickCount64()); }
void HudClear() { std::lock_guard<std::mutex> l(g_BodyMu); g_Bodies.Clear(); }
}
