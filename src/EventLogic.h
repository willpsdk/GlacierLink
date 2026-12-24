#pragma once
#include <cstdint>
namespace GL::Event {
enum Kind : int { kNone = 0, kShot = 3, kBlast = 5, kCounter = 6, kContact = 7 };
constexpr uint32_t kHit = 0x5aa60106u, kHitAfter = 0x0ce9af36u, kBlown = 0x2b6110acu, kReached = 0x32a8d7ffu, kReachedByPlayer = 0x837ea670u, kTouched = 0x3c715c02u;
constexpr uint64_t kTwinMs = 3000, kContactGapMs = 300, kCounterGapMs = 60;
inline Kind Of(uint32_t pin) {
    switch (pin) {
    case kHit: return kShot;
    case kBlown: return kBlast;
    case kReached: case kReachedByPlayer: return kCounter;
    case kTouched: return kContact;
    default: return kNone;
    }
}
inline bool Direct(Kind k) { return k == kCounter || k == kContact; }
inline uint64_t Slot(uint64_t key, uint32_t pin) { return key ^ (uint64_t)pin * 0x9E3779B97F4A7C15ull; }
struct Twin {
    enum Act { Send, Keep, Swallow };
    uint64_t own = 0, theirs = 0; uint8_t ahead = 0, owed = 0;
    Act Own(uint64_t ms, uint64_t gap) {
        if (owed && ms - theirs < kTwinMs) { --owed; return Swallow; }
        if (own && ms - own < gap) return Keep;
        if (!own || ms - own >= kTwinMs) ahead = 0;
        own = ms; if (ahead < 8) ++ahead;
        return Send;
    }
    bool Theirs(uint64_t ms) {
        if (ahead && ms - own < kTwinMs) { --ahead; return false; }
        if (!theirs || ms - theirs >= kTwinMs) owed = 0;
        theirs = ms; if (owed < 8) ++owed;
        return true;
    }
};
}
