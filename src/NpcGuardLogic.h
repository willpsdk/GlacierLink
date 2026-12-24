#pragma once
#include <cstdint>
namespace GL::Guard {
constexpr uint64_t kFreshMs = 1500;
constexpr int kHostile = 6;
inline bool Fresh(uint64_t at, uint64_t now) { return at && now >= at && now - at < kFreshMs; }
inline int ShownTension(int tension) { return tension < kHostile ? tension : 5; }
inline bool SendTension(int tension, bool peerOwns) { return !peerOwns || tension >= kHostile; }
inline bool DropOrder(int cls, bool peerHostile) { return cls == 2 || (peerHostile && (cls == 1 || (cls >= 9 && cls <= 13))); }
constexpr uint64_t kAlertMs = 6500;
inline bool Alerted(uint64_t at, uint64_t now) { return at && now >= at && now - at < kAlertMs; }
inline bool OwnFight(int situation) { return situation == 1 || situation == 2 || situation == 4 || (situation >= 7 && situation <= 9) || (situation >= 11 && situation <= 18) || (situation >= 21 && situation <= 23); }
constexpr uint64_t kLeaveMs = 4000;
constexpr uint64_t kLeaveBusyMs = 600;
inline bool Leaves(int situation, uint64_t& since, uint64_t now, bool busyThere = false) { if (!OwnFight(situation)) { since = 0; return false; } if (!since) since = now; if (now - since < (busyThere ? kLeaveBusyMs : kLeaveMs)) return false; since = 0; return true; }
inline bool Reaction(int cls) { return cls == 1 || cls == 3 || cls == 4 || cls == 6; }
}
