#pragma once
#include <cstdint>
#include <cstdlib>
#include <map>
#include <string>
#include <vector>
namespace GL::Loadout {
constexpr size_t kMost = 3;
constexpr uint64_t kSettledMs = 3000, kLookMs = 5000;
inline bool IsId(const std::string& s) {
    if (s.size() != 36) return false;
    for (size_t i = 0; i < s.size(); ++i) {
        const char c = s[i]; const bool dash = i == 8 || i == 13 || i == 18 || i == 23;
        if (dash ? c != '-' : !((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f'))) return false;
    }
    return true;
}
inline std::vector<std::string> Read(const std::string& text) {
    std::vector<std::string> ids; std::string line;
    for (size_t i = 0; i <= text.size(); ++i) {
        const char c = i < text.size() ? text[i] : '\n';
        if (c == '\n') { if (IsId(line) && ids.size() < kMost) ids.push_back(line); line.clear(); }
        else if (c != '\r') line += (char)(c >= 'A' && c <= 'F' ? c + 32 : c);
    }
    return ids;
}
inline std::vector<std::string> Missing(const std::vector<std::string>& wanted, std::map<std::string, int> carried) {
    std::vector<std::string> out;
    for (const auto& id : wanted) if (carried[id]-- <= 0) out.push_back(id);
    return out;
}
struct Start {
    uint64_t sinceMs = 0, gaveMs = 0; bool looked = false;
    void Reset() { *this = {}; }
    bool Give(bool playing, uint64_t ms) {
        if (gaveMs) return false;
        if (!playing) { sinceMs = 0; return false; }
        if (!sinceMs) sinceMs = ms;
        if (ms - sinceMs < kSettledMs) return false;
        gaveMs = ms; return true;
    }
    bool Look(uint64_t ms) { if (!gaveMs || looked || ms - gaveMs < kLookMs) return false; looked = true; return true; }
};
}
