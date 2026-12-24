#pragma once
#include <algorithm>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace GL::Json {
inline bool String(const char* js, const char* key, std::string& out) {
    out.clear(); if (!js) return false;
    const std::string pat = std::string("\"") + key + "\"";
    for (const char* p = strstr(js, pat.c_str()); p; p = strstr(p + 1, pat.c_str())) {
        const char* q = p + pat.size(); while (*q == ' ') ++q; if (*q != ':') continue; ++q; while (*q == ' ') ++q; if (*q != '"') return false; ++q;
        while (*q && *q != '"') { if (*q == '\\' && q[1]) ++q; out += *q++; } return !out.empty();
    }
    return false;
}
inline bool Member(const std::string& js, const char* key, size_t& a, size_t& b) {
    const size_t n = js.size(); int depth = 0; size_t i = 0; const size_t kl = strlen(key);
    auto skipStr = [&](size_t k) { for (++k; k < n; ++k) { if (js[k] == '\\') ++k; else if (js[k] == '"') return k + 1; } return n; };
    while (i < n) {
        const char c = js[i];
        if (c == '"') {
            const size_t e = skipStr(i); size_t k = e; while (k < n && js[k] == ' ') ++k;
            const bool isKey = k < n && js[k] == ':';
            if (isKey && depth == 1 && e - i - 2 == kl && !js.compare(i + 1, kl, key)) {
                ++k; while (k < n && js[k] == ' ') ++k; a = k; int d = 0;
                while (k < n) {
                    if (js[k] == '"') { k = skipStr(k); if (!d) break; continue; }
                    if (js[k] == '{' || js[k] == '[') ++d; else if (js[k] == '}' || js[k] == ']') { if (!d) break; if (!--d) { ++k; break; } } else if (js[k] == ',' && !d) break;
                    ++k;
                }
                b = k; while (b > a && js[b - 1] == ' ') --b; return b > a;
            }
            i = isKey ? k + 1 : e; continue;
        }
        if (c == '{' || c == '[') ++depth; else if (c == '}' || c == ']') --depth; ++i;
    }
    return false;
}
inline std::string Get(const std::string& js, const char* key) { size_t a, b; return Member(js, key, a, b) ? js.substr(a, b - a) : std::string(); }
inline bool Put(std::string& js, const char* key, const std::string& value) { size_t a, b; if (!Member(js, key, a, b)) return false; js.replace(a, b - a, value); return true; }
}

namespace GL::Mission {
constexpr uint64_t kOwnWayMs = 800;
constexpr uint64_t kTwinMs = 4000;
constexpr uint64_t kKillTwinMs = 20000;
constexpr uint64_t kDetailMs = 1500;
constexpr uint64_t kLateMs = 4000;
constexpr uint64_t kHandMs = 1500;
constexpr uint64_t kStartMs = 120000;

inline bool Lifecycle(const char* n) {
    static const char* const k[] = { "ContractLoad", "ContractStart", "ContractEnd", "ContractFailed", "ContractSessionMarker", "ObjectiveCompleted", "IntroCutStart", "IntroCutEnd", "HeroSpawn_Location",
        "StartingSuit", "Level_Setup_Events", "exit_gate", "ExitTango", "SegmentClosing", "ChallengeCompleted", "" };
    for (const char* e : k) if (!strcmp(e, n)) return true; return false;
}
inline bool IsKill(const char* n) { return !strcmp(n, "Kill") || !strcmp(n, "Pacify"); }
inline bool PlayerOnly(const char* n) {
    static const char* const k[] = { "ItemPickedUp", "ItemDropped", "ItemThrown", "ItemRemovedFromInventory", "Disguise", "DisguiseBlown", "BrokenDisguiseCleared", "HoldingIllegalWeapon", "Trespassing", "Spotted", "ShotsFired",
        "ShotsHit", "Agility_Start", "OpenedMenu" };
    for (const char* e : k) if (!strcmp(e, n)) return true; return false;
}
inline std::string Key(const std::string& name, const std::string& value) {
    if (!value.empty() && value[0] == '{') {
        std::string id = Json::Get(value, "RepositoryId"); if (id.size() <= 2) id = Json::Get(Json::Get(value, "DeadBody"), "RepositoryId");
        if (id.size() > 2) { for (char& c : id) if (c >= 'A' && c <= 'Z') c = char(c + 32); return name + "|" + id + Json::Get(value, "Event"); }
    }
    return name + "|" + (value.size() > 300 ? value.substr(0, 300) : value);
}
struct Guid { uint8_t b[16]{}; bool operator==(const Guid& o) const { return !memcmp(b, o.b, 16); } };
struct Event { std::string name, value; std::vector<Guid> moved; bool heal = false, hand = false; };

class Twins {
public:
    enum class Do : uint8_t { Send, Drop, Hold };
    struct Held { std::string key; void* tag = nullptr; uint64_t due = 0; };
    struct Out { std::vector<Event> feed; std::vector<std::pair<void*, std::string>> release; };
    uint32_t twins = 0, fed = 0, late = 0, detailed = 0, plain = 0;

    Do OnOwn(const std::string& name, const std::string& value, bool byPeer, uint64_t now, std::string& detail, void* tag, bool hand = false) {
        detail.clear(); const std::string key = Key(name, value); const bool kill = IsKill(name.c_str());
        for (size_t i = 0; i < m_Fed.size(); ++i) if (m_Fed[i].key == key && !(hand && m_Fed[i].hand) && now - m_Fed[i].at < (kill ? kKillTwinMs : kLateMs)) { m_Fed.erase(m_Fed.begin() + i); ++late; return Do::Drop; }
        for (size_t i = 0; i < m_Wait.size(); ++i) if (!m_Wait[i].ev.heal && !m_Wait[i].alone && m_Wait[i].key == key && !(hand && m_Wait[i].ev.hand)) {
            if (kill && byPeer) { detail = m_Wait[i].ev.value; ++detailed; }
            m_Wait.erase(m_Wait.begin() + i); ++twins; return Do::Send;
        }
        if (kill && byPeer) { m_Held.push_back({ key, tag, now + kDetailMs }); return Do::Hold; }
        if (!PlayerOnly(name.c_str())) { m_Own.push_back({ key, now, hand }); if (m_Own.size() > 128) m_Own.erase(m_Own.begin()); }
        return Do::Send;
    }
    void OnRemote(Event ev, uint64_t now, Out& out) {
        Wait w; w.key = Key(ev.name, ev.value); w.ev = std::move(ev); w.at = now; const bool kill = IsKill(w.ev.name.c_str());
        if (w.ev.heal) { w.due = m_HealDue > now ? m_HealDue + 200 : now; m_HealDue = w.due; m_Wait.push_back(std::move(w)); return; }
        if (kill) for (size_t i = 0; i < m_Held.size(); ++i) if (m_Held[i].key == w.key) { out.release.push_back({ m_Held[i].tag, w.ev.value }); m_Held.erase(m_Held.begin() + i); ++twins; ++detailed; return; }
        w.alone = PlayerOnly(w.ev.name.c_str());
        if (!w.alone) for (size_t i = 0; i < m_Own.size(); ++i) if (m_Own[i].key == w.key && !(w.ev.hand && m_Own[i].hand) && now - m_Own[i].at < (kill ? kKillTwinMs : kTwinMs)) { m_Own.erase(m_Own.begin() + i); ++twins; return; }
        if (kill && w.ev.moved.empty()) { w.details = true; w.due = now + kKillTwinMs; if (m_Wait.size() < 256) m_Wait.push_back(std::move(w)); return; }
        w.due = w.alone ? now : now + kOwnWayMs; if (m_Wait.size() < 256) m_Wait.push_back(std::move(w));
    }
    void Tick(uint64_t now, bool running, Out& out) {
        for (size_t i = 0; i < m_Held.size();) { if (now >= m_Held[i].due) { out.release.push_back({ m_Held[i].tag, std::string() }); ++plain; m_Held.erase(m_Held.begin() + i); } else ++i; }
        for (size_t i = 0; i < m_Fed.size();) { if (now - m_Fed[i].at >= kKillTwinMs) m_Fed.erase(m_Fed.begin() + i); else ++i; }
        for (size_t i = 0; i < m_Wait.size();) {
            Wait& w = m_Wait[i];
            if (w.details) { if (now >= w.due) m_Wait.erase(m_Wait.begin() + i); else ++i; continue; }
            if (!running && now - w.at > kStartMs) { m_Wait.erase(m_Wait.begin() + i); continue; }
            if (running && now >= w.due) { if (!w.ev.heal) m_Fed.push_back({ w.key, now, w.ev.hand }); out.feed.push_back(std::move(w.ev)); m_Wait.erase(m_Wait.begin() + i); ++fed; return; }
            ++i;
        }
    }
    void ReleaseAll(Out& out) { for (const Held& h : m_Held) { out.release.push_back({ h.tag, std::string() }); ++plain; } m_Held.clear(); }
    void Clear() { m_Own.clear(); m_Wait.clear(); m_Fed.clear(); m_Held.clear(); m_HealDue = 0; twins = fed = late = detailed = plain = 0; }
    size_t Waiting() const { return m_Wait.size(); }
    size_t Holding() const { return m_Held.size(); }
private:
    struct Seen { std::string key; uint64_t at; bool hand = false; };
    struct Wait { std::string key; Event ev; uint64_t at = 0, due = 0; bool alone = false, details = false; };
    std::vector<Seen> m_Own, m_Fed; std::vector<Wait> m_Wait; std::vector<Held> m_Held; uint64_t m_HealDue = 0;
};

inline std::string WithDetails(const std::string& own, std::string theirs) { const std::string id = Json::Get(own, "ActorId"); if (!id.empty()) Json::Put(theirs, "ActorId", id); return theirs; }
}

namespace GL::Story {
enum class Mode : uint8_t { All = 0, None = 1, Any = 2, NotAll = 3, Equal = 4, One = 5 };
enum class Op : uint8_t { Leaf, Stored, Not, Pass, List };
enum class Who : uint8_t { World, Hero, Own };
struct Expr { Op op = Op::Leaf; Mode mode = Mode::All; bool ifEmpty = false, outside = false; Who who = Who::World; uint32_t key = 0; int32_t ref = -1; std::vector<Expr> kids; };
enum class Lead : uint8_t { Equal, Mine, Theirs };

template <class F> bool Combine(Mode m, bool ifEmpty, size_t n, F&& at) {
    if (!n) return ifEmpty;
    switch (m) {
    case Mode::All: for (size_t i = 0; i < n; ++i) if (!at(i)) return false; return true;
    case Mode::None: for (size_t i = 0; i < n; ++i) if (at(i)) return false; return true;
    case Mode::Any: for (size_t i = 0; i < n; ++i) if (at(i)) return true; return false;
    case Mode::NotAll: for (size_t i = 0; i < n; ++i) if (!at(i)) return true; return false;
    case Mode::Equal: { const bool f = at(0); for (size_t i = 1; i < n; ++i) if (at(i) != f) return false; return true; }
    case Mode::One: { bool one = false; for (size_t i = 0; i < n; ++i) if (at(i)) { if (one) return false; one = true; } return one; }
    }
    return ifEmpty;
}
inline int KidPolarity(Mode m, int pol) { return m == Mode::All || m == Mode::Any ? pol : m == Mode::None || m == Mode::NotAll ? -pol : 0; }

template <class Own, class Peer> bool Eval(const Expr& e, bool progress, Own&& own, Peer&& peer, int pol = 1) {
    switch (e.op) {
    case Op::Stored: return own(e.ref);
    case Op::Leaf: { const bool o = own(e.ref); if (o || e.who == Who::Own) return o; return (e.who == Who::Hero || (progress && pol > 0)) && peer(e.key); }
    case Op::Not: return !e.kids.empty() && !Eval(e.kids[0], progress, own, peer, -pol);
    case Op::Pass: return !e.kids.empty() && Eval(e.kids[0], progress, own, peer, pol);
    case Op::List: { const int kp = KidPolarity(e.mode, pol); return Combine(e.mode, e.ifEmpty, e.kids.size(), [&](size_t i) { return Eval(e.kids[i], progress, own, peer, kp); }); }
    }
    return false;
}
template <class Own> bool Alone(const Expr& e, Own&& own) { return Eval(e, false, own, [](uint32_t) { return false; }); }

inline bool Undecided(const Expr& e, int pol = 1) {
    if (e.op == Op::Leaf) return e.outside && e.who != Who::Own && pol <= 0;
    const int kp = e.op == Op::Not ? -pol : e.op == Op::List ? KidPolarity(e.mode, pol) : pol;
    for (const Expr& k : e.kids) if (Undecided(k, kp)) return true; return false;
}
template <class Own, class Peer> bool Here(const Expr& e, bool progress, bool undecided, Own&& own, Peer&& peer) { return progress && undecided ? Alone(e, own) : Eval(e, progress, own, peer); }
inline bool HasOutside(const Expr& e) { if (e.op == Op::Leaf || e.op == Op::Stored) return e.outside; if (e.outside) return true; for (const Expr& k : e.kids) if (HasOutside(k)) return true; return false; }
inline bool HasSetting(const Expr& e) { if (e.op == Op::Leaf) return e.who == Who::Own; for (const Expr& k : e.kids) if (HasSetting(k)) return true; return false; }
constexpr uint64_t kHoldMs = 2000;
constexpr uint64_t kOneMs = 10000;

struct Verdict {
    bool ends = false;
    bool quick = false;
    uint64_t since = 0, oneSince = 0;
    bool mine = false;
    bool Step(bool own, bool theirs, Lead lead, uint64_t now, bool& again) {
        again = false;
        if (!own) since = 0; else if (!since) since = now ? now : 1;
        mine = own && (!ends || quick || now - since >= kHoldMs); if (own && !mine) again = true;
        if (!ends || quick) { oneSince = 0; return mine || theirs; }
        if (mine && theirs) return true;
        if (lead != Lead::Equal) { oneSince = 0; return lead == Lead::Mine ? mine : theirs; }
        if (!mine && !theirs) { oneSince = 0; return false; }
        if (!oneSince) oneSince = now ? now : 1;
        if (now - oneSince >= kOneMs) return true; again = true; return false;
    }
};

inline Lead Compare(int mine, int theirs) { return mine > theirs ? Lead::Mine : mine < theirs ? Lead::Theirs : Lead::Equal; }

struct Node {
    int line = -1, stage = -1, cond = -1;
    bool ends = false, direct = false; uint32_t key = 0; Expr plan;
    Verdict v; bool undecided = false, judged = false, did = false, pending = false;
};
struct Line { uint32_t key = 0; int rank = 0, peerRank = 0, current = -1; bool ended = false; std::vector<std::pair<int, uint32_t>> leaves; std::vector<int> nodes; std::vector<uint32_t> told; };

class Table {
public:
    std::vector<Node> nodes; std::vector<Line> lines; bool linked = false;
    void Clear() { nodes.clear(); lines.clear(); m_Value.clear(); m_Users.clear(); m_Keys.clear(); m_Peer.clear(); linked = false; }
    size_t Conditions() const { return m_Value.size(); }
    template <class Stored> void Finish(size_t conditions, uint64_t now, Stored&& stored) {
        m_Value.assign(conditions, 2); m_Users.assign(conditions, {}); m_Keys.clear(); std::vector<int> nodeOf(conditions, -1);
        for (size_t i = 0; i < nodes.size(); ++i) if (nodes[i].cond >= 0) nodeOf[nodes[i].cond] = (int)i;
        for (size_t i = 0; i < nodes.size(); ++i) {
            Node& n = nodes[i]; Line& l = lines[n.line]; l.nodes.push_back((int)i); n.undecided = Undecided(n.plan); n.judged = n.direct && (n.ends || n.undecided); n.v.ends = n.ends;
            if (n.judged) { m_Keys.emplace(n.key, (int)i); if (stored((int)i)) { n.v.since = now > kHoldMs ? now - kHoldMs : 1; n.v.oneSince = now > kOneMs ? now - kOneMs : 1; n.v.mine = true; } }
            if (!n.ends && n.undecided) { Read(n.plan, (int)i, false, l); continue; }
            Read(n.plan, (int)i, !n.ends, l, 1, true);
        }
        for (Node& n : nodes) Negated(n.plan, nodeOf);
        for (Line& l : lines) { std::sort(l.leaves.begin(), l.leaves.end()); l.leaves.erase(std::unique(l.leaves.begin(), l.leaves.end()), l.leaves.end()); }
    }
    template <class Own> bool Result(int i, Own&& own, uint64_t now) {
        Node& n = nodes[i]; const Line& l = lines[n.line]; auto peer = [&](uint32_t k) { return m_Peer.count(k) != 0; };
        if (n.direct && !n.did && n.stage >= 0 && n.stage == l.current) n.did = Alone(n.plan, own);
        const bool v = Here(n.plan, !n.ends, n.undecided, own, peer); n.pending = false; if (!n.judged) return v;
        return n.v.Step(v, peer(n.key), linked ? Compare(l.rank, l.peerRank) : Lead::Mine, now, n.pending);
    }
    void Stage(int line, int current, bool ended, std::vector<int>& again) {
        Line& l = lines[line]; l.ended = ended; if (current == l.current) return;
        if (l.current >= 0 && l.current + 1 > l.rank) { bool any = false, all = true; for (int i : l.nodes) if (nodes[i].direct && nodes[i].stage == l.current) { any = true; all = all && nodes[i].did; } if (any && all) { l.rank = l.current + 1; Judge(l, again); } }
        l.current = current;
    }
    template <class Own> std::vector<uint32_t> Poll(Own&& own, std::vector<int>& again) {
        for (size_t c = 0; c < m_Value.size(); ++c) { const uint8_t v = own((int)c) ? 1 : 0; if (v != m_Value[c]) { m_Value[c] = v; again.insert(again.end(), m_Users[c].begin(), m_Users[c].end()); } }
        for (size_t i = 0; i < nodes.size(); ++i) { Node& n = nodes[i]; if (n.pending) again.push_back((int)i); if (n.direct && !n.did && n.stage >= 0 && n.stage == lines[n.line].current) n.did = Alone(n.plan, own); }
        std::vector<uint32_t> all;
        for (Line& l : lines) {
            if (!l.ended) {
                l.told.clear(); for (const auto& [c, k] : l.leaves) if (m_Value[c] == 1) l.told.push_back(k);
                for (int i : l.nodes) if (nodes[i].judged && nodes[i].v.mine && (!nodes[i].ends || nodes[i].v.quick)) l.told.push_back(nodes[i].key);
            }
            all.insert(all.end(), l.told.begin(), l.told.end()); for (int i : l.nodes) if (nodes[i].judged && nodes[i].ends && !nodes[i].v.quick && nodes[i].v.mine) all.push_back(nodes[i].key);
        }
        std::sort(all.begin(), all.end()); all.erase(std::unique(all.begin(), all.end()), all.end()); return all;
    }
    void Peer(bool full, const uint32_t* on, size_t nOn, const uint32_t* off, size_t nOff, std::vector<int>& again) {
        if (full) { std::unordered_set<uint32_t> now(on, on + nOn); for (uint32_t k : m_Peer) if (!now.count(k)) Touch(k, again); for (uint32_t k : now) if (!m_Peer.count(k)) Touch(k, again); m_Peer.swap(now); return; }
        for (size_t i = 0; i < nOn; ++i) if (m_Peer.insert(on[i]).second) Touch(on[i], again); for (size_t i = 0; i < nOff; ++i) if (m_Peer.erase(off[i])) Touch(off[i], again);
    }
    void PeerRank(uint32_t line, int rank, std::vector<int>& again) { for (Line& l : lines) if (l.key == line && l.peerRank != rank) { l.peerRank = rank; Judge(l, again); } }
    void All(std::vector<int>& again) const { for (size_t i = 0; i < nodes.size(); ++i) again.push_back((int)i); }
    uint32_t Print() const { uint32_t h = 0; for (const Line& l : lines) for (const auto& e : l.leaves) h += e.second * 2654435761u; for (const Node& n : nodes) if (n.judged) h += n.key * 40503u; return h; }
    size_t PeerTrue() const { return m_Peer.size(); }
    bool PeerHas(uint32_t key) const { return m_Peer.count(key) != 0; }
    void TakeOver(const Table& old) {
        linked = old.linked; m_Peer = old.m_Peer;
        for (Line& l : lines) for (const Line& o : old.lines) if (o.key == l.key) { l.rank = o.rank; l.peerRank = o.peerRank; l.current = o.current; l.ended = o.ended; l.told = o.told; break; }
        std::unordered_map<uint32_t, const Node*> was; for (const Node& o : old.nodes) was[o.key] = &o; for (Node& n : nodes) { const auto o = was.find(n.key); if (o != was.end()) { const bool e = n.v.ends, q = n.v.quick; n.v = o->second->v; n.v.ends = e; n.v.quick = q; n.did = o->second->did; n.pending = true; } }
    }
private:
    std::vector<uint8_t> m_Value; std::vector<std::vector<int>> m_Users; std::unordered_multimap<uint32_t, int> m_Keys; std::unordered_set<uint32_t> m_Peer;
    void Touch(uint32_t key, std::vector<int>& again) const { const auto r = m_Keys.equal_range(key); for (auto i = r.first; i != r.second; ++i) again.push_back(i->second); }
    void Judge(const Line& l, std::vector<int>& again) const { for (int i : l.nodes) if (nodes[i].judged && nodes[i].ends) again.push_back(i); }
    void Read(const Expr& e, int node, bool progress, Line& l, int pol = 1, bool share = false) {
        if (e.op == Op::Leaf || e.op == Op::Stored) {
            if (e.ref >= 0) { auto& u = m_Users[e.ref]; if (u.empty() || u.back() != node) u.push_back(node); }
            if (share && e.op == Op::Leaf && (e.who == Who::Hero || (e.who == Who::World && progress && pol > 0))) { l.leaves.push_back({ e.ref, e.key }); m_Keys.emplace(e.key, node); } return;
        }
        const int kp = e.op == Op::Not ? -pol : e.op == Op::List ? KidPolarity(e.mode, pol) : pol; for (const Expr& k : e.kids) Read(k, node, progress, l, kp, share);
    }
    void Negated(const Expr& e, const std::vector<int>& nodeOf, int pol = 1) {
        if (e.op == Op::Stored) { if (pol < 0 && e.ref >= 0 && nodeOf[e.ref] >= 0) nodes[nodeOf[e.ref]].v.quick = true; return; }
        const int kp = e.op == Op::Not ? -pol : e.op == Op::List ? KidPolarity(e.mode, pol) : pol; for (const Expr& k : e.kids) Negated(k, nodeOf, kp);
    }
};

struct Tracked {
    uint32_t version = 0, key = 0; bool known = false;
    bool OnLocal(uint32_t k) { if (known && k == key) return false; const bool first = !known; known = true; key = k; if (first && !k) return false; ++version; return true; }
    bool OnRemote(uint32_t v, uint32_t k, bool fromHost) { if (v < version || (v == version && (k == key || !fromHost))) return false; version = v; known = true; if (k == key) return false; key = k; return true; }
};
}
