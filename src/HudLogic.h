#pragma once
#include <cctype>
#include <cstdint>
#include <string>
#include <unordered_set>
namespace GL::Hud {
constexpr uint64_t kGapMs = 15000, kFreshMs = 3000, kSameMs = 100;
constexpr uint64_t kPeerShotMs = 2000, kMineMs = 4000;
inline bool OthersMark(uint64_t peerShot, uint64_t mine, uint64_t now) { return peerShot && now - peerShot < kPeerShotMs && !(mine && now - mine < kMineMs); }
enum : int { kHit = 0, kKilled = 1, kHeadShot = 2, kCloseShot = 3, kPlayerHit = 4 };
inline bool ShowsHit(int kind, bool mine) { return mine || kind < kHit || kind > kCloseShot; }
inline bool Has(const char* s, size_t n, const char* word) {
    const size_t w = std::char_traits<char>::length(word);
    for (size_t i = 0; i + w <= n; ++i) { size_t k = 0; while (k < w && std::toupper((unsigned char)s[i + k]) == word[k]) ++k; if (k == w) return true; }
    return false;
}
inline bool IsBody(const char* s, size_t n) { return Has(s, n, "BODY") && Has(s, n, "FOUND"); }
struct Bodies {
    std::unordered_set<std::string> told; uint64_t event = 0, fresh = 0, shown = 0;
    void Found(const std::string& id, uint64_t now) { event = now; if (told.insert(id).second) fresh = now; }
    bool Recent(uint64_t now) const { return event && now - event < kSameMs; }
    bool Show(uint64_t now) {
        if (shown && now - shown < kGapMs) return false;
        const bool isNew = fresh && now - fresh < kFreshMs; if (!isNew && Recent(now)) return false;
        shown = now; fresh = 0; return true;
    }
    void Clear() { *this = {}; }
};
}
