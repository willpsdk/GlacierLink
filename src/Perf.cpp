#include "Perf.h"
#include "FileLog.h"
#include <atomic>
#include <cstdio>
#include <cstring>

namespace GL { namespace Perf {
namespace {
const char* kName[Count] = { "OnFrameUpdate(all)", "ItemSync", "NpcSync", "AiWake", "Downed", "AiResend", "PinRecording", "GhostTrace", "OnDrawUI", "OnDraw3D", "H_SetOrder", "OnInPin", "OnOutPin", "RegActivate", "Maps", "ObjectivesBar", "(NPCs shown)", "(poses)", "(poses, workers)", "CrowdSync", "NpcBrain", "Breakables", "link in", "link out", "lobby", "avatar", "GhostSync", "missions", "SafeMem", "start of the frame", "other" };
std::atomic<int64_t> g_Total[Count], g_Max[Count]; std::atomic<uint32_t> g_Calls[Count];
}
void Add(int id, int64_t ticks) {
    if (id < 0 || id >= Count) return;
    g_Total[id].fetch_add(ticks, std::memory_order_relaxed); g_Calls[id].fetch_add(1, std::memory_order_relaxed);
    int64_t m = g_Max[id].load(std::memory_order_relaxed); while (ticks > m && !g_Max[id].compare_exchange_weak(m, ticks, std::memory_order_relaxed)) {}
}
void Report() {
    static LARGE_INTEGER s_Freq = [] { LARGE_INTEGER f; QueryPerformanceFrequency(&f); return f; }();
    static uint64_t s_Next = 0, s_Last = 0; static uint32_t s_Frames = 0;
    ++s_Frames; const uint64_t now = GetTickCount64(); if (!s_Next) { s_Next = now + 5000; s_Last = now; return; } if (now < s_Next) return;
    const double secs = (now - s_Last) / 1000.0, fps = s_Frames / (secs > 0 ? secs : 1), tick = 1000.0 / (double)s_Freq.QuadPart;
    char line[1800]; int n = snprintf(line, sizeof line, "[GL-PERF] %.1f s: %.1f fps (frame %.1f ms) |", secs, fps, fps > 0 ? 1000.0 / fps : 0.0);
    for (int i = 0; i < Count && n < (int)sizeof line - 90; ++i) {
        const int64_t tot = g_Total[i].exchange(0), mx = g_Max[i].exchange(0); const uint32_t calls = g_Calls[i].exchange(0);
        const double msPerSec = tot * tick / (secs > 0 ? secs : 1);
        if (msPerSec >= 0.2 || mx * tick >= 8.0) n += snprintf(line + n, sizeof line - n, " %s %.1f ms/s (%u calls, worst %.1f ms)", kName[i], msPerSec, calls, mx * tick);
    }
    FileLog("%s", line); s_Frames = 0; s_Last = now; s_Next = now + 5000;
}
} }
