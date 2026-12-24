#pragma once
#include <windows.h>
namespace GL::SecondGame {
#ifdef GL_TEST_SECOND
constexpr const wchar_t* kOpen = L"Local\\GlacierLink_SecondGame_Test"; constexpr const char* kRoom = "27951 0 0 0";
#else
constexpr const wchar_t* kOpen = L"Local\\GlacierLink_SecondGame"; constexpr const char* kRoom = "27950 0 0 0";
#endif
inline bool Mine() { static const bool is = GetEnvironmentVariableW(L"GLACIERLINK_SECOND", nullptr, 0) != 0; return is; }
inline void Announce() { if (Mine()) CreateMutexW(nullptr, FALSE, kOpen); }
inline bool Open() { if (Mine()) return true; const HANDLE h = OpenMutexW(SYNCHRONIZE, FALSE, kOpen); if (h) CloseHandle(h); return h != nullptr; }
}
