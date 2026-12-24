#pragma once
#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "MissionSyncLogic.h"

namespace GL::Score {
constexpr int kRows = 7;
constexpr uint64_t kClaimMs = 20000, kTheirsMs = 10000, kSendMs = 250, kAgainMs = 5000;
constexpr int64_t kTieMs = 10;
enum Row { kUnnoticed, kPacified, kKilled, kHidden, kDisguises, kRuined, kDeaths };
struct Numbers {
    uint16_t n[kRows]{}; uint8_t done = 0;
    bool operator==(const Numbers& o) const { return done == o.done && !memcmp(n, o.n, sizeof n); }
};

inline uint32_t Hash(const std::string& s) {
    uint32_t h = 2166136261u;
    for (char c : s) { if (c == '"') continue; if (c >= 'A' && c <= 'Z') c = char(c + 32); h = (h ^ (uint8_t)c) * 16777619u; }
    return h;
}
inline uint32_t Who(const std::string& value) {
    std::string id = Json::Get(value, "RepositoryId"); if (id.size() <= 2) id = Json::Get(Json::Get(value, "DeadBody"), "RepositoryId");
    return id.size() > 2 ? Hash(id) : 0;
}

class Sheet {
public:
    void NotMine(const std::string& name, const std::string& value, uint64_t now) { if (m_NotMine.size() > 256) m_NotMine.clear(); m_NotMine[Mission::Key(name, value)] = now; }
    void TheirBody(const std::string& actor, uint64_t now) { if (!actor.empty()) m_Bodies[Hash(actor)] = now; }
    void TheirCrowd() { ++m_TheirCrowd; }
    void TheirNoticed(uint32_t who) { m_ThereNoticed.insert(who); }
    void Link(uint32_t ping, bool host) { m_Ping = ping; m_Host = host; }
    void Claimed(const std::string& name, const std::string& value, uint64_t now) {
        const uint32_t who = Who(value); if (!who || !Mission::IsKill(name.c_str())) return;
        auto& mine = name == "Kill" ? m_Kills : m_Pacified; m_Claims[Mission::Key(name, value)] = now;
        const auto i = mine.find(who); if (i != mine.end() && now - i->second.at < kClaimMs && !First((int64_t)(now - i->second.at))) mine.erase(i);
    }
    void On(const std::string& name, const std::string& value, const std::string& session, uint64_t now) {
        if (name == "ContractStart") { const uint32_t ping = m_Ping; const bool host = m_Host; *this = Sheet(); Link(ping, host); m_Session = session; const std::string d = Json::Get(value, "Disguise"); if (d.size() > 2) m_Disguises.insert(Hash(d)); return; }
        if (name == "ContractEnd") { m_Done = 1; return; }
        if (m_Done) return;
        const auto other = m_NotMine.find(Mission::Key(name, value));
        if (other != m_NotMine.end()) { const bool theirs = now - other->second < kTheirsMs; m_NotMine.erase(other); if (theirs) return; }
        if (Mission::IsKill(name.c_str())) {
            const uint32_t who = Who(value); if (!who) return;
            const auto c = m_Claims.find(Mission::Key(name, value)); if (c != m_Claims.end() && now - c->second < kClaimMs && !First(-(int64_t)(now - c->second))) return;
            (name == "Kill" ? m_Kills : m_Pacified).emplace(who, Did{ now, Json::Get(value, "IsTarget") == "true" });
        } else if (name == "Unnoticed_Kill") m_Unnoticed.insert(Who(value));
        else if (name == "NoticedKill") { const uint32_t who = Who(value); if (who && m_Noticed.insert(who).second) m_Tell.push_back(who); }
        else if (name == "BodyHidden") { const auto b = m_Bodies.find(Hash(Json::Get(value, "ActorName"))); if (b == m_Bodies.end() || now - b->second >= kTheirsMs) m_Hidden.insert(Who(value)); }
        else if (name == "CrowdNPC_Died") ++m_Crowd;
        else if (name == "Disguise") m_Disguises.insert(Hash(value));
        else if (name == "DisguiseBlown") m_Ruined.insert(Hash(value));
        else if (name == "BrokenDisguiseCleared") m_Ruined.erase(Hash(value));
        else if (name == "Ghost_PlayerDied") ++m_Deaths;
    }
    Numbers Mine() const {
        size_t n[kRows]{};
        for (const auto& [who, k] : m_Kills) { n[kKilled] += !k.target; n[kUnnoticed] += m_Unnoticed.count(who) && !m_Noticed.count(who) && !m_ThereNoticed.count(who); }
        for (const auto& [who, k] : m_Pacified) n[kPacified] += !m_Kills.count(who);
        if (m_Crowd > m_TheirCrowd) n[kKilled] += m_Crowd - m_TheirCrowd;
        n[kHidden] = m_Hidden.size(); n[kDisguises] = m_Disguises.size(); n[kRuined] = m_Ruined.size(); n[kDeaths] = m_Deaths;
        Numbers r; for (int i = 0; i < kRows; ++i) r.n[i] = (uint16_t)(n[i] < 65535 ? n[i] : 65535); r.done = m_Done; return r;
    }
    std::vector<uint32_t> Tell(size_t most) { const size_t n = m_Tell.size() < most ? m_Tell.size() : most; std::vector<uint32_t> r(m_Tell.begin(), m_Tell.begin() + n); m_Tell.erase(m_Tell.begin(), m_Tell.begin() + n); return r; }
    bool Telling() const { return !m_Tell.empty(); }
    const std::string& Session() const { return m_Session; }
private:
    struct Did { uint64_t at; bool target; };
    bool First(int64_t late) const { const int64_t d = late - m_Ping / 2; return d >= -kTieMs && d <= kTieMs ? m_Host : d > 0; }
    uint32_t m_Ping = 0; bool m_Host = false;
    std::string m_Session; uint8_t m_Done = 0; size_t m_Crowd = 0, m_TheirCrowd = 0, m_Deaths = 0;
    std::unordered_map<uint32_t, Did> m_Kills, m_Pacified; std::unordered_map<uint32_t, uint64_t> m_Bodies; std::unordered_map<std::string, uint64_t> m_NotMine, m_Claims;
    std::unordered_set<uint32_t> m_Unnoticed, m_Noticed, m_ThereNoticed, m_Hidden, m_Disguises, m_Ruined; std::vector<uint32_t> m_Tell;
};

inline std::string Line(const std::string& session, const Numbers& mine, const Numbers& theirs) {
    if (session.empty() || session.size() > 80 || session.find_first_not_of("0123456789abcdefABCDEF-") != std::string::npos) return {};
    std::string s = session; for (const Numbers* p : { &mine, &theirs }) { s += ' ' + std::to_string(p->done); for (uint16_t v : p->n) s += ' ' + std::to_string(v); } return s;
}
}
