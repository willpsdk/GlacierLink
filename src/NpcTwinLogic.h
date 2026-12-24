#pragma once
#include <algorithm>
#include <cstdint>
#include "NpcGuardLogic.h"
namespace GL::Twin {
enum Claim : uint8_t { kAlert = 1 , kLook = 2 , kHunt = 4 , kTouch = 8 ,
    kCrime = 16 , kSight = 32 , kBusy = 64 ,
    kHeld = 128  };
constexpr uint64_t kTouchMs = 2500, kCrimeMs = 2500, kLookMs = 1500, kRepeatMs = 400;
struct Times { uint64_t touch = 0, crime = 0, hunt = 0, look = 0, sight = 0, busy = 0, held = 0, alert = 0; };
inline bool Within(uint64_t at, uint64_t now, uint64_t ms) { return at && now >= at && now - at < ms; }
inline uint8_t Claims(const Times& t, uint64_t now) {
    return (uint8_t)((Guard::Alerted(t.alert, now) ? kAlert : 0) | (Within(t.look, now, kLookMs) ? kLook : 0) | (Guard::Fresh(t.hunt, now) ? kHunt : 0) | (Within(t.touch, now, kTouchMs) ? kTouch : 0)
        | (Within(t.crime, now, kCrimeMs) ? kCrime : 0) | (Within(t.sight, now, kLookMs) ? kSight : 0) | (Within(t.busy, now, kLookMs) ? kBusy : 0) | (Within(t.held, now, kLookMs) ? kHeld : 0));
}
inline void Note(Times& t, uint8_t what, uint64_t now) {
    if (what & (kAlert | kHunt | kTouch | kCrime | kHeld)) t.alert = now;
    if (what & kLook) t.look = now; if (what & kHunt) t.hunt = now; if (what & kTouch) t.touch = now; if (what & kCrime) t.crime = now; if (what & kSight) t.sight = now; if (what & kBusy) t.busy = now; if (what & kHeld) t.held = now;
}
inline void Hear(Times& t, uint8_t what, uint64_t now) {
    if (!what) { t = {}; return; } Note(t, what, now); if (!(what & (kAlert | kHunt | kTouch | kCrime | kHeld))) t.alert = 0;
    if (!(what & kLook)) t.look = 0; if (!(what & kHunt)) t.hunt = 0; if (!(what & kTouch)) t.touch = 0; if (!(what & kCrime)) t.crime = 0; if (!(what & kSight)) t.sight = 0; if (!(what & kBusy)) t.busy = 0; if (!(what & kHeld)) t.held = 0;
}
inline bool SendClaim(uint8_t what, uint8_t last, uint64_t lastMs, uint64_t now) { return what != last || (what && now - lastMs >= kRepeatMs); }
constexpr int kMaxSent = 500;
struct Need { uint32_t every; float off; bool seen; };
constexpr float kCloseM = 20.f;
inline Need Wanted(float metres, float zoom, bool drawn, bool lively) {
    const float d = drawn && zoom > 1.f ? metres / zoom : metres, pixel = std::max(0.0005f, d * 0.0005f);
    if (drawn) return { d < 20.f || (lively && d < 35.f) ? 33u : d < 50.f || (lively && d < 70.f) ? 50u : d < 90.f ? 80u : d < 150.f ? 130u : 200u, pixel, true };
    return { d < kCloseM ? lively ? 50u : 80u : d < 35.f ? 150u : d < 60.f ? 400u : d < 120.f ? 1000u : 1500u, std::max(0.01f, pixel * 5), d < kCloseM };
}
inline uint32_t PlaceEvery(bool drawn) { return drawn ? 0u : 50u; }
inline uint8_t SharedIcon(int state) { return state == 1 || state == 3 ? 1 : (state >= 5 && state <= 7) || state == 9 || state == 10 ? (uint8_t)state : 0; }
inline int LocalIcon(int state, bool quiet) { return !quiet ? state : state == 1 ? 0 : state == 3 ? 2 : state; }
constexpr uint64_t kQuietMs = 3000;
constexpr uint64_t kWaitMs = 1000;
constexpr uint64_t kCoolMs = 1500;
struct View { bool alive, running, engine, ready; float weight; };
enum class Step : uint8_t { Wait, Enter, Hold, End };
inline Step Next(bool held, const View& v, uint64_t lastGood, uint64_t now) {
    if (!v.alive || v.running || v.engine) return Step::End;
    if (!v.ready && now > lastGood && now - lastGood > kQuietMs) return Step::End;
    if (held) return Step::Hold;
    return v.ready && v.weight >= 1.f ? Step::Enter : Step::Wait;
}
}
