#pragma once
#include <algorithm>
#include <cstdint>

namespace GL::Voice {
enum Kind : uint8_t { kThought = 1, kCry = 2, kScript = 3, kStop = 4 };
constexpr int kPicks = 12;
struct Picks { uint8_t n = 0; uint16_t v[kPicks] = {}; };
constexpr uint64_t kSameCryMs = 2500, kAnyCryMs = 700, kPairMs = 60000;
constexpr uint32_t kDriftMs = 300, kTailMs = 150;

constexpr uint64_t kById = 1ull << 63;
constexpr uint64_t LineOf(uint64_t resource, uint32_t id) { return id ? kById | id : resource & ~kById; }
constexpr bool IsCry(uint32_t id) { return (id >= 1 && id <= 24 && id != 17 && id != 18) || id == 389 || id == 390; }

struct Said { uint64_t line = 0, ms = 0; bool theirs = false; Picks picks; };
struct Mouth { Said open[6]; uint32_t cry = 0; uint64_t cryMs = 0; bool cryTheirs = false; };
enum class Do : uint8_t { Say, Drop, CatchUp, Align, Stop };
struct Answer { Do what = Do::Say; uint32_t at = 0; Picks picks; };

inline bool Take(Mouth& m, uint64_t line, bool theirs, uint64_t now, Said& out) {
    bool any = false;
    for (Said& s : m.open) {
        if (s.line != line || s.theirs != theirs) continue;
        if (now < s.ms + kPairMs && (!any || s.ms > out.ms)) { out = s; any = true; }
        s = Said{};
    }
    return any;
}
inline void Keep(Mouth& m, const Said& s) { Said* at = &m.open[0]; for (Said& o : m.open) if (o.ms < at->ms) at = &o; *at = s; }
inline bool SameCry(const Mouth& m, uint32_t id, bool theirs, uint64_t now) {
    return m.cryMs && m.cryTheirs == theirs && now < m.cryMs + (m.cry == id ? kSameCryMs : kAnyCryMs);
}
inline Answer Own(Mouth& m, Kind k, uint64_t line, uint32_t id, bool here, uint64_t now) {
    if (k == kThought) return { here ? Do::Say : Do::Drop };
    if (k == kCry) { if (SameCry(m, id, true, now)) return { Do::Drop }; m.cry = id; m.cryMs = now; m.cryTheirs = false; return {}; }
    Said s; if (Take(m, line, true, now, s)) return { Do::CatchUp, (uint32_t)(now > s.ms ? now - s.ms : 0), s.picks };
    s = Said{}; s.line = line; s.ms = now; Keep(m, s); return {};
}
inline Answer Theirs(Mouth& m, Kind k, uint64_t line, uint32_t id, const Picks& picks, bool here, uint64_t now, uint32_t age) {
    if (k == kThought) return { here ? Do::Drop : Do::Say, 0, picks };
    if (k == kStop) return { here ? Do::Drop : Do::Stop };
    if (k == kCry) { if (SameCry(m, id, false, now)) return { Do::Drop }; m.cry = id; m.cryMs = now; m.cryTheirs = true; return { Do::Say, 0, picks }; }
    const uint64_t start = now > age ? now - age : 0; Said s;
    if (Take(m, line, false, now, s)) return !here && s.ms > start + kDriftMs ? Answer{ Do::Align, (uint32_t)(now - start), {} } : Answer{ Do::Drop };
    s = Said{}; s.line = line; s.ms = start; s.theirs = true; s.picks = picks; Keep(m, s); return { Do::Say, 0, picks };
}
constexpr uint32_t Jump(uint32_t at, uint32_t length) { return length && at + kTailMs > length ? (length > kTailMs ? length - kTailMs : 0) : at; }

constexpr uint32_t kBehindMs = 400, kSettleMs = 800; constexpr uint8_t kMoves = 8;
struct Pace { uint64_t start = 0, moved = 0; uint32_t length = 0, at = 0; uint8_t moves = 0; };
constexpr bool OneRecording(const Picks& p) { int n = 0, end = 0; for (int i = 0; i < p.n && i < kPicks; ++i) { n += p.v[i] >> 12 == 1; end += p.v[i] == 0xffff; } return p.n && p.n < kPicks && (n == 1 || (p.n == 1 && end == 1)); }
inline bool MoveOn(Pace& p, uint32_t at, uint64_t now, uint32_t& to) {
    const uint32_t before = p.at; p.at = at;
    if (!at || at == before || !p.length || now < p.start || now < p.moved + kSettleMs || p.moves >= kMoves) return false;
    const uint64_t should = now - p.start; if (should <= (uint64_t)at + kBehindMs) return false;
    to = Jump(should < p.length ? (uint32_t)should : p.length, p.length); if (to <= at) return false;
    ++p.moves; p.moved = now; p.at = to; return true;
}

constexpr uint32_t Dice(uint64_t person, uint64_t line, uint32_t n) {
    uint64_t x = person ^ (line * 0x9E3779B97F4A7C15ull) ^ ((uint64_t)n << 40 | n);
    x ^= x >> 30; x *= 0xBF58476D1CE4E5B9ull; x ^= x >> 27; x *= 0x94D049BB133111EBull; x ^= x >> 31;
    return (uint32_t)(x & 0xffffff) | (uint32_t)((x & 0xffffff) == 0);
}
constexpr bool GoodStep(uint16_t v, uint32_t recordings, uint32_t containers) {
    if (v == 0xffff) return true;
    const uint32_t kind = v >> 12, n = v & 0xfff; return kind == 1 ? n < recordings : kind >= 2 && kind <= 4 && n < containers;
}
}
