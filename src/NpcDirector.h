#pragma once
#include <cstdint>
#include "NpcTwinLogic.h"
namespace GL::Director {
using Twin::kAlert; using Twin::kLook; using Twin::kHunt; using Twin::kTouch; using Twin::kCrime; using Twin::kSight; using Twin::kBusy; using Twin::kHeld;
constexpr uint8_t kAfter = kHunt | kCrime, kHands = kTouch | kHeld, kCares = kHands | kHunt | kCrime | kLook;
constexpr uint64_t kQuickMs = 400, kDwellMs = 800, kBusyDwellMs = 3000, kLongLookMs = 1000, kHomeMs = 8000, kHomeNearMs = 20000;
constexpr uint64_t kBetterMs = 1500, kStayMs = 2500, kBlindBetterMs = 400, kBlindStayMs = 1000, kWantedMs = 10000, kFightMs = 3000;
constexpr uint64_t kCalledMs = 200, kSearchMs = 800, kAreaMs = 500, kAreaStayMs = 2000, kSettledMs = 12000, kUrgentMs = 2000, kPatientMs = 10000;
constexpr float kBetterM = 8.f, kBlindBetterM = 4.f, kNearM = 12.f, kAreaM = 40.f, kAreaHomeM = 60.f, kKeepM = 30.f, kNearerM = 10.f;
constexpr int kMargin = 50, kMaxFlips = 4;
enum Duty : uint8_t { kFree, kTied, kWarn, kSearch, kArrest, kFight };
constexpr int kDuties = 6;
inline uint8_t DutyOf(int situation) {
    switch (situation) {
    case 0: return kFree;
    case 14: case 15: case 21: case 23: return kFight;
    case 16: case 17: return kArrest;
    case 4: case 8: case 9: case 13: return kSearch;
    case 1: case 2: case 7: case 11: case 12: return kWarn;
    default: return kTied;
    }
}
struct Side { uint8_t what = 0; float metres = 1e6f; bool down = false, wanted = false, fights = false; uint8_t duty = 0; };
enum class Why : uint8_t { Stay, Hands, Crime, Look, Better, Home, Called, Area };
constexpr int kWhys = 8;
struct Seat { uint8_t side = 0; uint64_t since = 0, wish = 0, calm = 0; Why want = Why::Stay; uint8_t flips = 0; };
inline const char* Say(Why w) { static const char* n[] = { "stays", "the other player has hold of it", "the other player's crime", "it notices the other player", "the other player is the better target", "calm again", "called to help in the other game", "it stands near the other player's fight" }; return n[(int)w]; }
inline void Move(Seat& s, uint8_t side, uint64_t now, bool counts) {
    const uint8_t flips = !s.since || now - s.since >= kSettledMs ? 0 : counts ? (uint8_t)(s.flips < kMaxFlips ? s.flips + 1 : kMaxFlips) : s.flips;
    s = Seat{}; s.side = side; s.since = now; s.flips = flips;
}
inline bool After(const Side& x, bool guard) { return !x.down && ((x.what & kAfter) || x.duty >= kArrest || (guard && x.wanted && (x.what & kSight))); }
inline int Pull(const Side& x, bool guard, bool runs) {
    const bool sees = x.what & kSight; const float far1 = x.metres < kAreaM ? x.metres : kAreaM; int p = 0; const auto up = [&](float v) { if ((int)v > p) p = (int)v; };
    if (!x.down) {
        if (After(x, guard)) up((sees ? 800.f : (x.what & kAfter) || runs ? 600.f : 560.f) - 5.f * far1);
        if ((x.what & kLook) || x.duty == kWarn) up(sees ? 280.f : 240.f);
        if (guard && x.fights && x.metres < kAreaM) up(230.f - 2.f * far1);
    }
    if (x.duty == kSearch) up(runs ? 200.f : 180.f);
    if (runs) up(x.what & kBusy ? x.duty == kSearch ? 220.f : 160.f : x.duty == kTied || (x.what & kAlert) ? 100.f : 0.f);
    return p;
}
inline Why Wish(const Side& c, const Side& o, bool guard) {
    const int mine = Pull(c, guard, true), theirs = Pull(o, guard, false); if (!theirs) return Why::Stay;
    if (After(o, guard)) {
        if (After(c, guard)) return (float)(theirs - mine) > 5.f * (c.what & kSight ? kBetterM : kBlindBetterM) ? Why::Better : Why::Stay;
        return o.what & (kAfter | kSight) ? Why::Crime : Why::Called;
    }
    if (theirs - mine < kMargin) return Why::Stay;
    if ((o.what & kLook) || o.duty == kWarn) return guard && c.fights && c.metres < kAreaM ? Why::Stay : Why::Look;
    return guard && o.fights && o.metres < kAreaM ? Why::Area : Why::Called;
}
struct Wait { uint64_t hold, dwell, most; uint64_t Dwell(uint8_t flips) const { const uint64_t d = dwell << flips; return d < most ? d : most; } };
inline Wait Patience(Why w, const Side& c, const Side& o) {
    const bool quiet = !(c.what & (kAlert | kBusy)) && c.duty <= kTied;
    switch (w) {
    case Why::Crime: return { 0, kQuickMs, kUrgentMs };
    case Why::Better: return c.what & kSight ? Wait{ kBetterMs, kStayMs, kPatientMs } : Wait{ kBlindBetterMs, kBlindStayMs, kUrgentMs };
    case Why::Look: return quiet ? Wait{ 0, kDwellMs, kPatientMs / 2 } : Wait{ kLongLookMs, kBusyDwellMs, kPatientMs };
    case Why::Area: return { kAreaMs, kAreaStayMs, kPatientMs };
    case Why::Called: return o.duty >= kArrest ? Wait{ kCalledMs, kQuickMs, kUrgentMs } : Wait{ kSearchMs, quiet && o.wanted ? kDwellMs : kBusyDwellMs, kPatientMs };
    default: return { 0, 0, 0 };
    }
}
inline Why Decide(Seat& s, const Side (&in)[2], bool guard, uint64_t now) {
    const Side& c = in[s.side]; const Side& o = in[s.side ^ 1]; const auto go = [&](Why w) { Move(s, s.side ^ 1, now, w != Why::Hands); return w; };
    const bool calm = !(c.what & (kCares | kAlert | kBusy)) && c.duty <= kTied; if (!calm) s.calm = 0; else if (!s.calm) s.calm = now;
    if (c.what & kHeld) return Why::Stay;
    if (o.what & kHeld) return go(Why::Hands);
    if (c.what & kTouch) return Why::Stay;
    if (o.what & kTouch) return go(Why::Hands);
    const Why w = o.down || (!guard && (c.what & kAlert) && !(c.down && After(o, guard))) ? Why::Stay : Wish(c, o, guard);
    if (w != s.want) { s.want = w; s.wish = now; }
    if (w != Why::Stay) { const Wait p = Patience(w, c, o); return now - s.wish >= p.hold && now - s.since >= p.Dwell(s.flips) ? go(w) : Why::Stay; }
    const bool keeps = c.metres < kKeepM && c.metres + kNearerM < o.metres;
    if (s.side == 1 && calm && !keeps && !o.down && !(c.wanted && c.metres < kAreaHomeM) && now - s.calm >= (c.metres < kNearM ? kHomeNearMs : kHomeMs)) return go(Why::Home);
    return Why::Stay;
}
inline bool NoCall(const Side& o, float metres, bool guard) {
    if ((o.what & kHands) || (!guard && (o.what & kAlert))) return true;
    if (!After(o, guard)) return false;
    Side called; called.duty = kFight; called.metres = metres; return (float)(Pull(called, guard, false) - Pull(o, guard, true)) <= 5.f * kBlindBetterM;
}
inline bool Wakes(bool runsHere, bool hands, bool held, bool shot) { return runsHere || held || (hands && !shot); }
inline bool LetsGo(bool runsHere, bool mineHeld, bool theirsHeld) { return !runsHere && mineHeld && theirsHeld; }
constexpr uint64_t kTrustMs = 3000, kRefusedMs = 1500;
struct Word { uint8_t side = 0; uint32_t epoch = 0; };
struct Grab { Seat seat; uint32_t seen = 0, epoch = 0; uint64_t at = 0, no = 0; bool known = false; };
inline bool ClientRuns(const Word& w, Grab& g, const Side (&in)[2], bool guard, uint64_t now, Why* why = nullptr) {
    if (!g.known || g.seen != w.epoch || (!g.at && g.seat.side != w.side)) {
        const bool refused = g.known && g.at && !w.side; g.at = 0; g.seen = w.epoch; g.known = true; if (refused) g.no = now + kRefusedMs;
        if (g.seat.side != w.side || refused) Move(g.seat, w.side, now, true);
    }
    if (g.at) { if (now - g.at < kTrustMs) return true; g.at = 0; g.no = now + kRefusedMs; Move(g.seat, 0, now, true); }
    if (w.side) return true;
    Seat s = g.seat; const Why y = Decide(s, in, guard, now); if (!s.side) { g.seat = s; return false; }
    if (now < g.no && y != Why::Hands) return false;
    g.seat = s; g.at = now; g.epoch = w.epoch; if (why) *why = y; return true;
}
enum class Reply : uint8_t { Nothing, Granted, Refused };
inline Reply HostHears(Seat& s, uint32_t epoch, uint32_t asked, uint8_t mine, uint8_t theirs, uint64_t now) {
    if (s.side || asked != epoch) return Reply::Nothing;
    if ((mine & kHeld) || ((mine & kTouch) && !(theirs & kHeld))) return Reply::Refused;
    Move(s, 1, now, !(theirs & kHands)); return Reply::Granted;
}
constexpr uint8_t kGlance = 128;
constexpr uint64_t kGlanceMs = 200;
inline uint8_t Meaning(int note, float age, bool endless) {
    switch (note) {
    case 66: return kSight;
    case 76: case 77: case 79: case 80: return kGlance;
    case 124: case 125: return kCrime;
    case 8: case 9: case 18: case 50: case 121: case 127: case 128: case 129: case 151: case 152: case 153: case 154: case 222: case 223: case 224:
        return !endless || age < 6.f ? kCrime : 0;
    case 10: case 17: case 86: case 87: case 90: case 92: case 93: case 94: case 97: case 98: case 100: case 143: case 155: case 163: case 164: return age < 3.f ? kLook : 0;
    default: return note > 176 && note < 220 && age < 3.f ? kLook : 0;
    }
}
inline uint8_t Noise(int type) {
    if (type == 50) return kCrime;
    return type == 26 || type == 27 || type == 28 || (type >= 32 && type <= 35) || type == 43 || type == 45 || (type >= 47 && type <= 49) || (type >= 53 && type <= 57) ? kLook : 0;
}
constexpr uint64_t kBlowMs = 1500, kThrowMs = 6000;
inline bool Ours(int type, uint64_t sinceBlow, uint64_t sinceThrow) { return sinceBlow < kBlowMs || (sinceThrow < kThrowMs && (type == 26 || type == 43 || type == 45 || (type >= 53 && type <= 57))); }
inline bool Unfinished(int behaviour) {
    switch (behaviour) {
    case 19: case 45: case 46: case 64: case 65: case 66: case 67: case 69: case 70: case 72: case 74: case 75: case 77: case 80: case 89: case 90: case 91: case 92: case 94: case 105: case 137: return true;
    default: return false;
    }
}
}
