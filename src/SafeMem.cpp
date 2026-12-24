#include "SafeMem.h"
#include <psapi.h>
#include <unordered_map>
namespace GL {
static thread_local std::unordered_map<uintptr_t, uint8_t> t_Pg;
static thread_local uint64_t t_Gen = 0; static volatile LONG64 s_Gen = 0;
void SafeMemFrame() { InterlockedIncrement64(&s_Gen); }
static bool PageOk(uintptr_t pg, bool write) {
    if (t_Gen != (uint64_t)s_Gen || t_Pg.size() > 65536) { t_Pg.clear(); t_Gen = (uint64_t)s_Gen; }
    const auto got = t_Pg.try_emplace(pg, (uint8_t)0); uint8_t& b = got.first->second;
    if (got.second) { uint8_t c; SIZE_T n = 0; if (ReadProcessMemory(GetCurrentProcess(), (const void*)pg, &c, 1, &n) && n == 1) b |= 1; }
    if (!(b & 1) || !write) return b & 1;
    if (!(b & 2)) { b |= 2; PSAPI_WORKING_SET_EX_INFORMATION w{}; w.VirtualAddress = (void*)pg; if (K32QueryWorkingSetEx(GetCurrentProcess(), &w, sizeof w) && w.VirtualAttributes.Valid && (w.VirtualAttributes.Win32Protection & (PAGE_READWRITE | PAGE_EXECUTE_READWRITE))) b |= 4; }
    return (b & 4) != 0;
}
bool MemOk(const void* p, size_t n, bool write) {
    const uintptr_t a = (uintptr_t)p; if (a < 0x10000 || a > 0x00007FFFFFFEFFFFull || n == 0 || n > 0x10000) return false;
    for (uintptr_t pg = a & ~(uintptr_t)0xFFF; pg <= ((a + n - 1) & ~(uintptr_t)0xFFF); pg += 0x1000) if (!PageOk(pg, write)) return false;
    return true;
}
}
