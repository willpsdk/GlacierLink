#pragma once
#include <windows.h>
#include <cstdint>
#include <cstring>
namespace GL {
bool MemOk(const void* p, size_t n, bool write = false);
void SafeMemFrame();
template <class T> inline bool Rd(const void* p, T& out) { if (!MemOk(p, sizeof(T))) return false; std::memcpy(&out, p, sizeof(T)); return true; }
template <class T> inline bool Wr(void* p, const T& v) { if (!MemOk(p, sizeof(T), true)) return false; std::memcpy(p, &v, sizeof(T)); return true; }
template <class T> inline T* RdPtr(const void* base, size_t off) { T* r = nullptr; return Rd((const uint8_t*)base + off, r) ? r : nullptr; }
}
