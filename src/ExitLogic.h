#pragma once
#include <cstdint>
#include <deque>

namespace GL::Exit {
enum Word : uint32_t { kAway = 0, kReady = 1, kGo = 2 };
constexpr uint32_t kOnCurrent = 0xac61b818u;
constexpr uint64_t kAreaState = 0x101c483d6ac6d733ull, kAreas[] = { 0x5fc9012715844384ull, 0xbe9519534c72ca13ull }, kSceneRoot = 0xfffffffffffffffeull;
constexpr int kLevels = 3;
constexpr int64_t kMostParts = 300;
constexpr uint64_t kEndWaitMs = 3000, kEndWaitLeavingMs = 20000;
constexpr float kNear2 = 25.f;

inline bool AreaPin(uint32_t pin, uint64_t id, uint64_t above) {
    if (pin != kOnCurrent || id != kAreaState) return false;
    for (uint64_t a : kAreas) if (a == above) return true;
    return false;
}

class Together {
public:
    bool Use(bool area) {
        if (m_Leaving) return false;
        if (!m_Mine) m_Out.push_back(kReady);
        m_Used = m_Mine = true; m_Area = m_Area || area; return true;
    }
    bool WalkedAway() { if (!m_Mine || m_Area || m_Leaving) return false; m_Mine = false; m_Out.push_back(kAway); return true; }
    void Heard(uint32_t word) { if (word == kGo) m_Go = true; else m_Theirs = word == kReady; }
    bool Leave(bool host) {
        if (m_Leaving) return false;
        if (host) { if (!m_Mine || !m_Theirs) return false; m_Out.push_back(kGo); }
        else if (!m_Go || !m_Used) return false;
        m_Leaving = true; return true;
    }
    bool Next(uint32_t& word) { if (m_Out.empty()) return false; word = m_Out.front(); m_Out.pop_front(); return true; }
    bool Mine() const { return m_Mine; }
    bool Theirs() const { return m_Theirs; }
    bool Area() const { return m_Area; }
    bool Leaving() const { return m_Leaving; }
    const char* Text() const {
        if (m_Leaving || (!m_Mine && !m_Theirs)) return nullptr;
        return m_Mine && m_Theirs ? "Exit 2/2" : m_Mine ? "Exit 1/2. Waiting for the other player." : "Exit 1/2. The other player is waiting at the exit.";
    }
private:
    std::deque<uint32_t> m_Out;
    bool m_Mine = false, m_Theirs = false, m_Go = false, m_Used = false, m_Area = false, m_Leaving = false;
};

class End {
public:
    void Theirs(uint64_t now, uint32_t how) { if (!m_At) { m_At = now ? now : 1; m_How = how; } }
    bool Due(bool running, bool leaving, uint64_t now, uint32_t& how) {
        if (!m_At || !running || now - m_At < (leaving ? kEndWaitLeavingMs : kEndWaitMs)) return false;
        how = m_How; m_At = 0; return true;
    }
    void Clear() { m_At = 0; }
private:
    uint64_t m_At = 0; uint32_t m_How = 0;
};
}
