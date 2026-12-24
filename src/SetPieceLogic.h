#pragma once
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace GL::SetPiece {
inline bool HandPin(uint32_t pin) {
    static constexpr uint32_t k[] = { 0x4f1066fbu, 0x05a2e942u, 0x9cabb8f8u, 0xebac886eu, 0x75c81dcdu, 0xbf7fac8cu, 0x2676fd36u, 0x5171cda0u, 0xcf155803u,
        0x317305eeu, 0x46743578u, 0xdf7d64c2u, 0xa87a5454u, 0x361ec1f7u, 0x4119f161u, 0xd810a0dbu, 0xaf17904du };
    for (uint32_t v : k) if (v == pin) return true;
    return false;
}
constexpr uint32_t kEntering = 0xcd9708dcu, kEntered = 0x030499a6u, kLooping = 0x9fbe5ee7u, kLeaving = 0x7c7908d5u, kLeft = 0x92df477cu;
inline bool ZonePin(uint32_t pin) { return pin == kEntering || pin == kEntered || pin == kLooping || pin == kLeaving || pin == kLeft; }
inline bool ActPin(uint32_t pin) { return pin == 0x5760aaadu || pin == 0xd49c8e35u || pin == 0xd356bf4eu; }

struct Uses {
    uint64_t mine = 0, theirs = 0;
    bool PeerDecides(uint64_t now, bool host) const {
        constexpr uint64_t kRecent = 15000;
        const bool m = mine && now - mine < kRecent, t = theirs && now - theirs < kRecent;
        if (m || t) return t && (!m || theirs > mine);
        return !host;
    }
};

class Echo {
    static constexpr uint64_t kGap = 2000;
    std::unordered_map<uint64_t, uint64_t> sent, got;
    static uint64_t Key(uint64_t key, uint32_t pin) { return key ^ ((uint64_t)pin * 0x9E3779B97F4A7C15ull); }
    static bool Fresh(const std::unordered_map<uint64_t, uint64_t>& m, uint64_t k, uint64_t now) { const auto i = m.find(k); return i != m.end() && now - i->second < kGap; }
public:
    bool Send(uint64_t key, uint32_t pin, uint64_t now) { const uint64_t k = Key(key, pin); if (Fresh(got, k, now)) return false; sent[k] = now; return true; }
    bool Take(uint64_t key, uint32_t pin, uint64_t now) { const uint64_t k = Key(key, pin); if (Fresh(sent, k, now)) return false; got[k] = now; return true; }
    void Clear() { sent.clear(); got.clear(); }
};

class Hands {
    std::unordered_map<const void*, uint64_t> until;
public:
    void Begin(const void* prompt, uint64_t now) { if (prompt) until[prompt] = now + 30000; }
    void Hold(const void* prompt) { if (prompt) until[prompt] = ~0ull; }
    void End(const void* prompt, uint64_t now) { const auto i = until.find(prompt); if (i != until.end()) i->second = now + 1500; }
    bool Mine(const void* prompt, uint64_t now) const { const auto i = until.find(prompt); return i != until.end() && now < i->second; }
    void Clear() { until.clear(); }
};

class Zones {
    std::unordered_map<uint64_t, bool> mine;
    std::unordered_set<uint64_t> theirs;
public:
    bool Own(uint64_t key, uint32_t pin) {
        if (pin == kEntering) { mine[key] = false; return true; }
        const auto i = mine.find(key); if (i == mine.end()) return false;
        if (pin == kLooping) { const bool first = !i->second; i->second = true; return first; }
        if (pin == kLeft) mine.erase(i);
        return true;
    }
    bool Theirs(uint64_t key, uint32_t pin) {
        if (pin == kEntering) { theirs.insert(key); return !mine.count(key); }
        if (!theirs.count(key)) return false;
        if (pin == kLeft) theirs.erase(key);
        return !mine.count(key);
    }
    std::vector<uint64_t> Free() { std::vector<uint64_t> left; for (uint64_t k : theirs) if (!mine.count(k)) left.push_back(k); theirs.clear(); return left; }
    void Clear() { mine.clear(); theirs.clear(); }
};
}
