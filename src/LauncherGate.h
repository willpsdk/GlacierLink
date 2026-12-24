#pragma once
#include <windows.h>
#include <cwchar>
namespace GL {
inline bool LauncherToken(wchar_t (&token)[33]) {
    const auto good = [&] { return wcslen(token) == 32 && wcsspn(token, L"0123456789abcdef") == 32; };
    if (const DWORD n = GetEnvironmentVariableW(L"GLACIERLINK_LAUNCH", token, 33)) return n == 32 && good();
    wchar_t file[MAX_PATH]{}; const DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", file, MAX_PATH); if (!n || n > MAX_PATH - 40) return false;
    wcscat_s(file, L"\\GlacierLink\\launch.txt");
    const HANDLE h = CreateFileW(file, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING, 0, nullptr); if (h == INVALID_HANDLE_VALUE) return false;
    char text[33]{}; DWORD got = 0; const bool read = ReadFile(h, text, 33, &got, nullptr) != FALSE; CloseHandle(h); if (!read || got != 32) return false;
    for (int i = 0; i < 32; ++i) token[i] = (unsigned char)text[i];
    token[32] = 0; return good();
}
inline HANDLE LauncherRequest() {
    wchar_t token[33]{}, name[80]{}; if (!LauncherToken(token)) return nullptr;
    swprintf_s(name, L"Local\\GlacierLink_Start_%ls", token); return OpenEventW(EVENT_MODIFY_STATE, FALSE, name);
}
}
