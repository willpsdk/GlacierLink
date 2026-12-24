#pragma once
#include <cstdint>

namespace GL::Leave {
enum class Why : uint8_t { None, Left, Lost };
inline constexpr uint64_t kAwayUs = 1500000, kGoneUs = 5000000, kSilentUs = 40000000, kSayUs = 5000000, kAgainUs = 4000000;
inline constexpr int kTries = 3;
struct In { bool here, menu, ready, connected, fresh, bye, finished; uint64_t mine, peer, peerUs; };
struct Watch {
    bool together = false; Why why = Why::None; uint64_t awayUs = 0, goneUs = 0, sayUs = 0, triedUs = 0; int tries = 0;
    void Reset() { *this = Watch{}; }
    bool Saying() const { return why != Why::None; }
    int Step(uint64_t now, const In& in) {
        if (in.menu) { Reset(); return 0; }
        if (in.ready) { Reset(); together = true; return 0; }
        if (!in.here || !together || in.finished) { awayUs = goneUs = 0; if (why != Why::None && tries == 0) { why = Why::None; sayUs = 0; } return 0; }
        if (why == Why::None) {
            const bool away = in.bye || (in.fresh && in.peer && in.peer != in.mine);
            const bool silent = in.peerUs && now > in.peerUs && now - in.peerUs > kSilentUs;
            if (!away) awayUs = 0; else if (!awayUs) awayUs = now;
            if (in.connected && !silent) goneUs = 0; else if (!goneUs) goneUs = silent ? now - kGoneUs : now;
            if (away && now - awayUs >= kAwayUs) why = Why::Left; else if (goneUs && now - goneUs >= kGoneUs) why = in.bye ? Why::Left : Why::Lost;
            if (why != Why::None) sayUs = now;
            return 0;
        }
        if (now - sayUs < kSayUs || tries >= kTries || (triedUs && now - triedUs < kAgainUs)) return 0;
        triedUs = now; return ++tries;
    }
};
}
