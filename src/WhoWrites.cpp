#include "WhoWrites.h"
#include <Windows.h>
#include <TlHelp32.h>
#include <atomic>
#include <cstdio>
#include <string>
#include "FileLog.h"
namespace GL {
namespace {
struct Hit { uint64_t at, back[14]; int depth; uint32_t times; DWORD thread; float value; };
Hit g_Hit[24]; int g_Hits = 0; uint32_t g_More = 0; std::atomic<const void*> g_At{ nullptr }; std::atomic_flag g_Busy = ATOMIC_FLAG_INIT; std::atomic<bool> g_Run{ false };
char g_What[96]; uint32_t g_For = 0;
LONG CALLBACK OnStep(EXCEPTION_POINTERS* e) {
    const void* at = g_At.load(); if (e->ExceptionRecord->ExceptionCode != EXCEPTION_SINGLE_STEP || !at || !(e->ContextRecord->Dr6 & 1)) return EXCEPTION_CONTINUE_SEARCH;
    e->ContextRecord->Dr6 = 0; Hit h{}; h.at = e->ContextRecord->Rip; h.thread = GetCurrentThreadId(); h.times = 1; h.value = *(const float*)at; CONTEXT c = *e->ContextRecord;
    __try {
        for (int i = 0; i < 14 && c.Rip; ++i) {
            DWORD64 base = 0; PRUNTIME_FUNCTION f = RtlLookupFunctionEntry(c.Rip, &base, nullptr);
            if (f) { void* data = nullptr; DWORD64 frame = 0; RtlVirtualUnwind(UNW_FLAG_NHANDLER, base, c.Rip, f, &c, &data, &frame, nullptr); } else { c.Rip = *(const DWORD64*)c.Rsp; c.Rsp += 8; }
            if (!c.Rip) break; h.back[h.depth++] = c.Rip;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    while (g_Busy.test_and_set(std::memory_order_acquire)) YieldProcessor();
    int i = 0; for (; i < g_Hits; ++i) if (g_Hit[i].at == h.at && g_Hit[i].back[0] == h.back[0] && g_Hit[i].back[1] == h.back[1] && g_Hit[i].back[2] == h.back[2]) { ++g_Hit[i].times; g_Hit[i].value = h.value; break; }
    if (i == g_Hits) { if (g_Hits < 24) g_Hit[g_Hits++] = h; else ++g_More; }
    g_Busy.clear(std::memory_order_release); return EXCEPTION_CONTINUE_EXECUTION;
}
int Everywhere(const void* at) {
    int n = 0; const HANDLE s = CreateToolhelp32Snapshot(TH32CS_SNAPTHREAD, 0); THREADENTRY32 t{ sizeof t };
    for (BOOL ok = Thread32First(s, &t); ok; ok = Thread32Next(s, &t)) {
        if (t.th32OwnerProcessID != GetCurrentProcessId() || t.th32ThreadID == GetCurrentThreadId()) continue;
        const HANDLE h = OpenThread(THREAD_SUSPEND_RESUME | THREAD_GET_CONTEXT | THREAD_SET_CONTEXT, FALSE, t.th32ThreadID); if (!h) continue;
        if (SuspendThread(h) != (DWORD)-1) { CONTEXT c{}; c.ContextFlags = CONTEXT_DEBUG_REGISTERS; if (GetThreadContext(h, &c)) { c.Dr0 = (DWORD64)at; c.Dr6 = 0; c.Dr7 = at ? 0xD0001 : 0; if (SetThreadContext(h, &c)) ++n; } ResumeThread(h); }
        CloseHandle(h);
    }
    CloseHandle(s); return n;
}
std::string Name(uint64_t a) {
    HMODULE m = nullptr; char p[MAX_PATH] = "", o[96]; GetModuleHandleExA(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, (LPCSTR)a, &m); if (!m) { snprintf(o, sizeof o, "%llx", (unsigned long long)a); return o; }
    GetModuleFileNameA(m, p, MAX_PATH); std::string f(p); f = f.substr(f.find_last_of("\\/") + 1); snprintf(o, sizeof o, "%s+%llx", m == GetModuleHandleA(nullptr) ? "exe" : f.c_str(), (unsigned long long)(a - (uint64_t)m)); return o;
}
DWORD WINAPI Watch(void*) {
    const int n = Everywhere(g_At.load()); Sleep(g_For); Everywhere(nullptr); Sleep(20); g_At = nullptr;
    FileLog("[GL-WHO] %s: watched in %d threads for %u ms, %d places wrote to it%s", g_What, n, g_For, g_Hits, g_More ? " (and more)" : "");
    for (int i = 0; i < g_Hits; ++i) { const Hit& h = g_Hit[i]; std::string s; for (int k = 0; k < h.depth; ++k) s += " < " + Name(h.back[k]); FileLog("[GL-WHO]   %ux %s (thread %lu, last value %.3f)%s", h.times, Name(h.at).c_str(), h.thread, h.value, s.c_str()); }
    g_Run = false; return 0;
}
}
bool WhoWrites(const void* address, uint32_t forMs, const char* what) {
    if (g_Run.exchange(true)) return false; static void* veh = nullptr; if (!veh) veh = AddVectoredExceptionHandler(1, OnStep);
    g_Hits = 0; g_More = 0; g_For = forMs; snprintf(g_What, sizeof g_What, "%s", what); g_At = address; const HANDLE h = CreateThread(nullptr, 0, &Watch, nullptr, 0, nullptr); if (!h) { g_Run = false; return false; } CloseHandle(h); return true;
}
}
