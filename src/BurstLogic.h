#pragma once
#include <cstdint>
#include <unordered_map>
#include <vector>

namespace GL {
constexpr uint32_t kEndFire = 0x0cbb43eau;
constexpr uint64_t kBurstGapUs = 600000;

class Bursts {
    struct Gun { uint64_t at = 0; uint32_t seq = 0; };
    std::unordered_map<void*, Gun> guns;
    std::unordered_map<uint64_t, uint32_t> over;
public:
    bool Sounds(void* gun) const { return guns.count(gun) != 0; }
    size_t Count() const { return guns.size(); }
    bool Fired(void* gun, uint64_t shooter, uint32_t seq, uint64_t now) {
        const auto o = over.find(shooter); if (o != over.end() && seq <= o->second) { guns.erase(gun); return false; }
        guns[gun] = Gun{ now, seq }; return true;
    }
    bool Over(void* gun, uint64_t shooter, uint32_t seq) {
        uint32_t& o = over[shooter]; if (seq > o) o = seq;
        const auto g = guns.find(gun); if (g == guns.end() || g->second.seq > seq) return false;
        guns.erase(g); return true;
    }
    std::vector<void*> Late(uint64_t now) {
        std::vector<void*> late;
        for (auto g = guns.begin(); g != guns.end();) if (now - g->second.at >= kBurstGapUs) { late.push_back(g->first); g = guns.erase(g); } else ++g;
        return late;
    }
    std::vector<void*> All() { std::vector<void*> all; for (const auto& g : guns) all.push_back(g.first); guns.clear(); return all; }
    void Clear() { guns.clear(); over.clear(); }
};
}
