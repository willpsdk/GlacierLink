#pragma once
#include <windows.h>
#include <delayimp.h>
#include <string>
namespace GL {
inline constexpr char kEosDll[] = "EOSSDK-Win64-Shipping.dll";
inline HMODULE g_OwnEos = nullptr;
inline bool LoadOwnEos(const std::wstring& folder, std::string& error) {
    if (g_OwnEos) return true;
    const std::wstring file = folder + L"EOSSDK-Win64-Shipping.dll";
    const HMODULE m = LoadLibraryExW(file.c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_SYSTEM32); if (!m) { error = "EOS Win64 runtime unavailable"; return false; }
    wchar_t got[32768]; const DWORD n = GetModuleFileNameW(m, got, 32768);
    if (!n || n >= 32768 || CompareStringOrdinal(got, (int)n, file.c_str(), (int)file.size(), TRUE) != CSTR_EQUAL) { FreeLibrary(m); error = "EOS runtime loaded from another place"; return false; }
    g_OwnEos = m; return true;
}
inline FARPROC WINAPI EosDelayHook(unsigned what, PDelayLoadInfo info) {
    return what == dliNotePreLoadLibrary && info && info->szDll && !_stricmp(info->szDll, kEosDll) ? (FARPROC)g_OwnEos : nullptr;
}
}
extern "C" const PfnDliHook __pfnDliNotifyHook2 = GL::EosDelayHook;
