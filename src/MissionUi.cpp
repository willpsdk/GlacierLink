#include "SafeMem.h"
#include "MissionUi.h"
#include "GameAddress.h"
#include "FileLog.h"
#include <Windows.h>
#include <cstring>

namespace GL {
namespace {
const uint32_t kGate = 0xa23f30_rva;
const uint32_t kCfgGlobal = 0x3c26e00_rva;
constexpr uint32_t kFlag = 0x1e;
constexpr int kStageSceneStarted = 5;
constexpr int kStageScenePlaying = 8;

uint8_t* g_StaleCfg = nullptr;

uint8_t* ExeBase() { return (uint8_t*)GetModuleHandleA(nullptr); }
uint8_t* ReadCfgGlobal() { __try { return *(uint8_t**)(ExeBase() + kCfgGlobal); } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }

bool ObjectivesDisabledByIni(uint64_t nowUs) {
    static uint64_t s_Last = 0; static bool s_Off = false;
    if (s_Last && nowUs - s_Last < 2000000) return s_Off;
    s_Last = nowUs;
    char f[MAX_PATH]; GetModuleFileNameA(nullptr, f, MAX_PATH); if (char* q = strrchr(f, '\\')) *q = 0;
    strncat(f, "\\mods\\GlacierLink\\perf.ini", MAX_PATH - strlen(f) - 1);
    const bool off = GetPrivateProfileIntA("off", "objectives", 0, f) != 0;
    if (off != s_Off) FileLog("[GR-15] perf.ini: objectives %s", off ? "DISABLED" : "enabled");
    s_Off = off;
    return s_Off;
}

void NotebookOn(uint8_t* cfg) {
    __try {
        uint8_t was[5]; std::memcpy(was, cfg + 0x18, 5);
        for (int i = 0; i < 5; ++i) if (was[i] > 1) return;
        if ((was[0] && was[1] && was[2] && was[3] && was[4]) || !MemOk(cfg + 0x18, 5, true)) return;
        std::memset(cfg + 0x18, 1, 5);
        FileLog("[GR-11] notebook, map and intel switched on (were %u %u %u %u %u, pause byte %u)", was[0], was[1], was[2], was[3], was[4], cfg[0x1d]);
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
}

int VerifyGate() {
    uint8_t* f = ExeBase() + kGate;
    static const uint8_t ex[] = { 0x40, 0x53, 0x48, 0x83, 0xec, 0x20, 0x48, 0x8b, 0x05 };
    __try {
        return (memcmp(f, ex, 9) == 0 && f[13] == 0x48 && f[22] == 0x78 && f[23] == kFlag &&
                (uint32_t)(kGate + 13 + *(int32_t*)(f + 9)) == kCfgGlobal) ? 1 : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
}

void ObjectivesBarOnClearScene() { g_StaleCfg = ReadCfgGlobal(); }

void TickObjectivesBar(bool active, int loadingStage, bool isHost, uint64_t now) {
    if (!active || loadingStage < kStageSceneStarted || ObjectivesDisabledByIni(now)) return;
    static int gate = -1; static uint8_t* lastCfg = nullptr; static long forced = 0, fails = 0;
    if (gate < 0) {
        gate = VerifyGate();
        FileLog("[GR-11] objectives gate 0x%x %s", kGate, gate ? "verified (cfg global 0x3c1aa60, flag +0x1e)" : "MISMATCH -> objectives fix disabled");
    }
    if (gate != 1) return;
    uint8_t* cfg = ReadCfgGlobal();
    if (!cfg || (cfg == g_StaleCfg && loadingStage < kStageScenePlaying)) return;
    NotebookOn(cfg);
    uint8_t before = 0xff, after = 0xff;
    __try {
        before = cfg[kFlag];
        if (before == 0 && MemOk(cfg + kFlag, 1, true)) { cfg[kFlag] = 1; ++forced; }
        else if (before == 0) ++fails;
        after = cfg[kFlag];
    } __except (EXCEPTION_EXECUTE_HANDLER) { ++fails; }
    if (cfg != lastCfg || before != after) {
        lastCfg = cfg;
        FileLog("[GR-11] objectives bar %s: menu cfg %p flag %u -> %u at loading stage %d (forced %ld, fails %ld)", isHost ? "HOST" : "CLIENT", cfg, before, after, loadingStage, forced, fails);
    }
}
}
