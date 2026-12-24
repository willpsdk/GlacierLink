#include "SaveFolder.h"
#include "FileLog.h"
#include <windows.h>
#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
namespace GL::SaveFolder {
namespace {
namespace fs = std::filesystem;
enum { kWrite = 0, kRead = 1, kForget = 5, kDelete = 6, kSetPlatforms = 8, kExists = 13, kPersisted = 14, kSize = 15, kTime = 16, kGetPlatforms = 17, kCount = 18, kNameAndSize = 19 };
std::mutex g_Mx; std::wstring g_Dir; void* const* g_Steam = nullptr;
std::vector<std::pair<std::string, int32_t>> g_List;
std::unordered_map<std::string, uint32_t> g_Platforms; std::unordered_set<std::string> g_Gone;
int g_Lines = 0;
template <class F> F Steam(int slot) { return (F)g_Steam[slot]; }
std::string Low(std::string s) { for (char& c : s) { if (c >= 'A' && c <= 'Z') c += 32; if (c == '\\') c = '/'; } return s; }
bool Ours(const char* file) {
    if (g_Dir.empty() || !file || !*file) return false; const std::string s = Low(file);
    if (s.size() > 120 || s[0] == '/' || s.find("..") != s.npos || s.find_first_of(":*?\"<>|") != s.npos || s.back() == '/' || s.back() == '.' || s.back() == ' ') return false;
    for (const char c : s) if ((unsigned char)c < 32 || (unsigned char)c > 126) return false;
    return true;
}
fs::path Path(const char* file) { std::string s = file; std::replace(s.begin(), s.end(), '/', '\\'); return fs::path(g_Dir) / fs::path(s); }
int32_t Size(const char* file) { std::error_code e; const fs::path p = Path(file); if (!fs::is_regular_file(p, e)) return -1; const auto n = fs::file_size(p, e); return e || n > 0x7fffffff ? -1 : (int32_t)n; }
bool WriteWhole(const fs::path& to, const void* d, size_t n) {
    std::error_code e; fs::create_directories(to.parent_path(), e); const fs::path tmp = to.wstring() + L".new";
    const HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr); if (h == INVALID_HANDLE_VALUE) return false;
    DWORD got = 0; const bool ok = (!n || (WriteFile(h, d, (DWORD)n, &got, nullptr) && got == n)) && FlushFileBuffers(h); CloseHandle(h);
    if (ok && MoveFileExW(tmp.c_str(), to.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return true;
    DeleteFileW(tmp.c_str()); return false;
}
void KeepGone() { std::string s; for (const std::string& g : g_Gone) s += g + "\n"; WriteWhole(fs::path(g_Dir) / L"deleted.txt", s.data(), s.size()); }

using WriteFn = bool (*)(void*, const char*, const void*, int32_t); using ReadFn = int32_t (*)(void*, const char*, void*, int32_t); using NameFn = bool (*)(void*, const char*); using SizeFn = int32_t (*)(void*, const char*);
using TimeFn = int64_t (*)(void*, const char*); using GetFn = uint32_t (*)(void*, const char*); using CountFn = int32_t (*)(void*); using EntryFn = const char* (*)(void*, int32_t, int32_t*);
bool Write(void* self, const char* file, const void* d, int32_t n) {
    std::lock_guard<std::mutex> l(g_Mx); if (!Ours(file) || n < 0 || (n && !d)) { FileLog("[GL-SAVE] a file with a name we do not expect is not written"); return false; }
    if (!WriteWhole(Path(file), d, (size_t)n)) { FileLog("[GL-SAVE] %s could not be written to this copy's folder (error %lu)", file, GetLastError()); return false; }
    if (g_Gone.erase(Low(file))) KeepGone();
    if (g_Lines++ < 40) FileLog("[GL-SAVE] %s: %d bytes, into this copy's folder", file, n);
    return true;
}
int32_t Read(void* self, const char* file, void* d, int32_t n) {
    std::lock_guard<std::mutex> l(g_Mx); if (!Ours(file)) return Steam<ReadFn>(kRead)(self, file, d, n);
    if (Size(file) < 0) return g_Gone.count(Low(file)) ? 0 : Steam<ReadFn>(kRead)(self, file, d, n);
    const HANDLE h = CreateFileW(Path(file).c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); if (h == INVALID_HANDLE_VALUE || n <= 0 || !d) { if (h != INVALID_HANDLE_VALUE) CloseHandle(h); return 0; }
    DWORD got = 0; const bool ok = ReadFile(h, d, (DWORD)n, &got, nullptr) != FALSE; CloseHandle(h); return ok ? (int32_t)got : 0;
}
bool Remove(void* self, const char* file) {
    std::lock_guard<std::mutex> l(g_Mx); if (!Ours(file)) return false;
    std::error_code e; const bool had = Size(file) >= 0; if (had) fs::remove(Path(file), e);
    const bool theirs = !g_Gone.count(Low(file)) && Steam<NameFn>(kExists)(self, file); if (theirs) { g_Gone.insert(Low(file)); KeepGone(); }
    return (had && !e) || theirs;
}
bool Delete(void* self, const char* file) { return Remove(self, file); }
bool Forget(void* self, const char* file) { return Remove(self, file); }
bool There(void* self, const char* file, int slot) { std::lock_guard<std::mutex> l(g_Mx); if (Ours(file)) { if (Size(file) >= 0) return true; if (g_Gone.count(Low(file))) return false; } return Steam<NameFn>(slot)(self, file); }
bool Exists(void* self, const char* file) { return There(self, file, kExists); }
bool Persisted(void* self, const char* file) { return There(self, file, kPersisted); }
int32_t FileSize(void* self, const char* file) { std::lock_guard<std::mutex> l(g_Mx); if (Ours(file)) { const int32_t n = Size(file); if (n >= 0) return n; if (g_Gone.count(Low(file))) return 0; } return Steam<SizeFn>(kSize)(self, file); }
int64_t Time(void* self, const char* file) {
    std::lock_guard<std::mutex> l(g_Mx); WIN32_FILE_ATTRIBUTE_DATA a;
    if (Ours(file) && Size(file) >= 0 && GetFileAttributesExW(Path(file).c_str(), GetFileExInfoStandard, &a)) return (int64_t)(((uint64_t)a.ftLastWriteTime.dwHighDateTime << 32 | a.ftLastWriteTime.dwLowDateTime) / 10000000ull - 11644473600ull);
    return Ours(file) && g_Gone.count(Low(file)) ? 0 : Steam<TimeFn>(kTime)(self, file);
}
bool SetPlatforms(void* self, const char* file, uint32_t which) { std::lock_guard<std::mutex> l(g_Mx); if (!Ours(file)) return false; g_Platforms[Low(file)] = which; return true; }
uint32_t GetPlatforms(void* self, const char* file) { std::lock_guard<std::mutex> l(g_Mx); if (!Ours(file) || Size(file) < 0) return Steam<GetFn>(kGetPlatforms)(self, file); const auto it = g_Platforms.find(Low(file)); return it == g_Platforms.end() ? 1 : it->second; }
int32_t Count(void* self) {
    std::lock_guard<std::mutex> l(g_Mx); g_List.clear(); std::unordered_set<std::string> have; const int32_t n = Steam<CountFn>(kCount)(self); if (g_Dir.empty()) return n;
    for (int32_t i = 0; i < n; ++i) {
        int32_t size = 0; const char* name = Steam<EntryFn>(kNameAndSize)(self, i, &size); if (!name) continue; const std::string low = Low(name); if (Ours(name)) { if (g_Gone.count(low)) continue; if (const int32_t mine = Size(name); mine >= 0) size = mine; }
        have.insert(low); g_List.push_back({ name, size });
    }
    std::error_code e;
    for (fs::recursive_directory_iterator it(g_Dir, e), end; !e && it != end; it.increment(e)) {
        if (!it->is_regular_file(e)) continue; std::string name; for (const wchar_t c : it->path().lexically_relative(g_Dir).wstring()) name += c == L'\\' ? '/' : c < 127 ? (char)c : '?';
        if (name.find('/') == name.npos || name.size() > 4 && name.compare(name.size() - 4, 4, ".new") == 0 || !Ours(name.c_str()) || !have.insert(Low(name)).second) continue;
        g_List.push_back({ name, std::max(0, Size(name.c_str())) });
    }
    return (int32_t)g_List.size();
}
const char* NameAndSize(void* self, int32_t i, int32_t* size) {
    if (g_Dir.empty()) return Steam<EntryFn>(kNameAndSize)(self, i, size); if (g_List.empty()) Count(self);
    std::lock_guard<std::mutex> l(g_Mx); if (i < 0 || (size_t)i >= g_List.size()) { if (size) *size = 0; return ""; }
    if (size) *size = g_List[(size_t)i].second; return g_List[(size_t)i].first.c_str();
}
uint64_t Refuse(void*, const char*, const void*, uint32_t) { FileLog("[GL-SAVE] a way of writing that the game never used before: refused"); return 0; }
const Slot kSlotsOurs[] = { { 2, (void*)&Refuse }, { 7, (void*)&Refuse }, { 9, (void*)&Refuse }, { 23, (void*)&Refuse },
    { kWrite, (void*)&Write }, { kRead, (void*)&Read }, { kForget, (void*)&Forget }, { kDelete, (void*)&Delete }, { kSetPlatforms, (void*)&SetPlatforms }, { kExists, (void*)&Exists }, { kPersisted, (void*)&Persisted },
    { kSize, (void*)&FileSize }, { kTime, (void*)&Time }, { kGetPlatforms, (void*)&GetPlatforms }, { kCount, (void*)&Count }, { kNameAndSize, (void*)&NameAndSize } };
}
void Open(const std::wstring& folder) {
    std::lock_guard<std::mutex> l(g_Mx); std::error_code e; g_List.clear(); g_Gone.clear(); g_Platforms.clear(); g_Dir = folder;
    fs::create_directories(folder, e); if (!fs::is_directory(folder, e)) { FileLog("[GL-SAVE] no folder for the saves of this test copy: nothing can be saved"); return; }
    if (const HANDLE h = CreateFileW((fs::path(g_Dir) / L"deleted.txt").c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING, 0, nullptr); h != INVALID_HANDLE_VALUE) {
        std::string s(65536, 0); DWORD n = 0; if (!ReadFile(h, s.data(), (DWORD)s.size(), &n, nullptr)) n = 0; CloseHandle(h); s.resize(n);
        for (size_t i = 0, k; i < s.size(); i = k + 1) { k = s.find('\n', i); if (k == s.npos) k = s.size(); if (k > i) g_Gone.insert(s.substr(i, k - i)); }
    }
    FileLog("[GL-SAVE] test copy: saves, settings and profile go into its own folder, the player's own are only read");
}
bool On() { return !g_Dir.empty(); }
const Slot* Replacements(int& n) { n = (int)(sizeof kSlotsOurs / sizeof *kSlotsOurs); return kSlotsOurs; }
void Original(void* const* table) { g_Steam = table; }
}
