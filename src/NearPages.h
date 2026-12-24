#pragma once
#include <windows.h>
#include <cstdint>
#include <mutex>
namespace GL::NearPages {
constexpr size_t kPage = 4096, kPages = 256;
constexpr uintptr_t kReach = 0x70000000;
struct Held { std::mutex lock; uint8_t* start = nullptr; size_t used = 0; };
inline Held g_Held;

inline uint8_t* Search(const uint8_t* site, size_t size, DWORD kind, DWORD access) {
    SYSTEM_INFO si; GetSystemInfo(&si); const uintptr_t step = si.dwAllocationGranularity, start = (uintptr_t)site & ~(step - 1);
    for (uintptr_t a = start; a < start + kReach; a += step) if (void* m = VirtualAlloc((void*)a, size, kind, access)) return (uint8_t*)m;
    for (uintptr_t a = start - step; a > (start > kReach ? start - kReach : 0) && a > 0x10000; a -= step) if (void* m = VirtualAlloc((void*)a, size, kind, access)) return (uint8_t*)m;
    return nullptr;
}
inline bool Hold(const uint8_t* site) {
    std::lock_guard l(g_Held.lock); if (g_Held.start) return true;
    g_Held.start = Search(site, kPage * kPages, MEM_RESERVE, PAGE_EXECUTE_READWRITE); g_Held.used = 0; return g_Held.start != nullptr;
}
inline uint8_t* Take(const uint8_t* site) {
    {
        std::lock_guard l(g_Held.lock);
        if (g_Held.start && g_Held.used < kPages) {
            uint8_t* page = g_Held.start + g_Held.used * kPage; const intptr_t far_ = page - site;
            if (far_ < 0x7fff0000ll && far_ > -0x7fff0000ll && VirtualAlloc(page, kPage, MEM_COMMIT, PAGE_EXECUTE_READWRITE)) { ++g_Held.used; return page; }
        }
    }
    return Search(site, kPage, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
}
}
