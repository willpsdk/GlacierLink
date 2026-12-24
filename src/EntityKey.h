#pragma once
#include <Windows.h>
#include <cstdint>
#include "GameAddress.h"
#include "Glacier/ZEntity.h"

namespace GL {
inline uint64_t EntityKey(const ZEntityRef& e) {
    uint64_t h = 1469598103934665603ull;
    ZEntityRef cur = e;
    for (int depth = 0; depth < 8 && cur; ++depth) {
        const auto* t = cur->GetType();
        if (!t) break;
        uint64_t id = t->m_nEntityID;
        for (int b = 0; b < 8; ++b) { h ^= (id >> (b * 8)) & 0xFF; h *= 1099511628211ull; }
        cur = cur.GetLogicalParent();
    }
    return h;
}
inline bool EntityOf(void* obj, ZEntityRef& out) {
    static uint8_t* const own = (uint8_t*)GetModuleHandleA(nullptr) + 0xf40eb0_rva;
    if (!obj) return false;
    void** vt = *(void***)obj; if (vt[5] != own) return false;
    ((void* (*)(void*, ZEntityRef*))own)(obj, &out);
    return (bool)out;
}
}
