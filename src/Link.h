#pragma once
#include <algorithm>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <mutex>
#include <vector>

namespace GL {
#pragma pack(push, 1)
struct DatagramHeader {
    uint32_t Magic; uint16_t Version;
    uint8_t Hello;
    uint8_t Pad;
    uint32_t Session;
    uint32_t Peer;
    uint32_t Seq;
    uint32_t Ack;
    uint32_t AckBits;
    uint64_t TimeUs;
};
struct MessageHeader { uint8_t Type, Flags, Run, Pad; uint16_t Len; uint16_t Pad2; uint32_t Rel; uint32_t Scene; };
#pragma pack(pop)

class Link {
public:
    static constexpr size_t kMtu = 1170;
    static constexpr size_t kMaxLoose = kMtu - sizeof(DatagramHeader) - sizeof(MessageHeader);
    static constexpr size_t kMaxMessage = 512 * 1024;
    static constexpr size_t PerPacket(size_t header, size_t entry) { return (kMaxLoose - header) / entry; }
    static constexpr uint32_t kWindow = 1024;
    enum : uint8_t { kReliable = 1, kMore = 2 };

    struct In { uint8_t Type; bool Reliable; uint8_t Run; uint32_t Scene; uint32_t Seq; uint64_t TimeUs; const uint8_t* Body; size_t Len; };
    struct Count { uint32_t Tx = 0, Rx = 0, TxRel = 0, RxRel = 0; uint64_t TxBytes = 0, RxBytes = 0; };
    struct Totals {
        uint64_t BytesOut = 0, BytesIn = 0; uint32_t DatagramsOut = 0, DatagramsIn = 0, Lost = 0, Repeated = 0, Swapped = 0;
        uint32_t Resent = 0, Duplicates = 0, Dropped = 0, Foreign = 0, PeerRestarts = 0;
    };
    using Out = std::function<void(const void*, size_t)>;
    using Deliver = std::function<void(const In&)>;

    static uint32_t SceneTag(uint64_t hash) { return (uint32_t)(hash ^ (hash >> 32)); }

    void Open(uint32_t session, uint32_t magic, uint16_t version) {
        std::lock_guard l(m_Mx);
        m_Magic = magic; m_Version = version; m_Session = session ? session : 1; m_Peer = 0; m_DgSeq = 0;
        m_Retired.clear(); m_Loose.clear(); ResetStream(); m_RttUs = 60000; m_Total = {};
        for (Count& c : m_Count) c = {};
    }
    bool Send(uint8_t type, uint8_t run, uint32_t scene, const void* body, size_t len, bool reliable, int priority = 1) {
        if (len > (reliable ? kMaxMessage : kMaxLoose)) return false;
        std::lock_guard l(m_Mx);
        if (!m_Session) return false;
        Count& c = m_Count[type]; ++c.Tx; c.TxBytes += len; c.TxRel += reliable;
        if (!reliable) { m_Loose.push_back({ priority, Pack(type, 0, run, scene, 0, body, len) }); return true; }
        const uint8_t* p = (const uint8_t*)body;
        do {
            const size_t n = std::min(len, (size_t)kMaxLoose); len -= n;
            m_Out.push_back({ ++m_NextRel, 0, 0, false, Pack(type, (uint8_t)(kReliable | (len ? kMore : 0)), run, scene, m_NextRel, p, n) }); p += n;
        } while (len);
        return true;
    }
    void Flush(uint64_t now, const Out& out, size_t budget = 0) {
        std::lock_guard l(m_Mx);
        if (!m_Session) return;
        std::vector<uint8_t> dg; size_t spent = 0; bool hello = false; int sent = 0;
        auto begin = [&] { dg.resize(sizeof(DatagramHeader)); hello = false; };
        auto finish = [&] {
            if (dg.size() <= sizeof(DatagramHeader) && sent) return;
            const DatagramHeader h{ m_Magic, m_Version, (uint8_t)hello, 0, m_Session, m_Peer, ++m_DgSeq, m_RxNext - 1, AckBits(), now };
            std::memcpy(dg.data(), &h, sizeof h); out(dg.data(), dg.size()); spent += dg.size(); ++sent; ++m_Total.DatagramsOut; m_Total.BytesOut += dg.size();
            begin();
        };
        auto add = [&](const std::vector<uint8_t>& m) {
            if (dg.size() + m.size() > kMtu) finish();
            dg.insert(dg.end(), m.begin(), m.end()); if (m[0] == 1) hello = true;
        };
        begin();
        if (m_Peer) {
            const uint64_t wait = std::clamp<uint64_t>(m_RttUs * 2 + 40000, 80000, 600000); uint32_t flying = 0;
            for (Pending& m : m_Out) {
                if (++flying > kWindow || (budget && spent + dg.size() > budget)) break;
                if (m.Got || (m.Tries && now - m.SentUs < (wait << std::min<uint32_t>(m.Tries - 1, 3)))) continue;
                if (m.Tries++) ++m_Total.Resent; else m.FirstUs = now;
                m.SentUs = now; add(m.Bytes);
            }
        }
        std::stable_sort(m_Loose.begin(), m_Loose.end(), [](const Loose& a, const Loose& b) { return a.Priority < b.Priority; });
        for (const Loose& m : m_Loose) { if (budget && spent + dg.size() + m.Bytes.size() > budget) { ++m_Total.Dropped; continue; } add(m.Bytes); }
        m_Loose.clear();
        if (dg.size() > sizeof(DatagramHeader) || m_AckOwed) finish();
        m_AckOwed = false;
    }
    bool Receive(const uint8_t* d, size_t n, uint64_t now, const Deliver& deliver) {
        DatagramHeader h; if (n < sizeof h) return false;
        std::memcpy(&h, d, sizeof h); if (h.Magic != m_Magic || h.Version != m_Version || !h.Session) return false;
        std::vector<Message> ready;
        {
            std::lock_guard l(m_Mx);
            if (!m_Session || std::find(m_Retired.begin(), m_Retired.end(), h.Session) != m_Retired.end()) { ++m_Total.Foreign; return true; }
            if (h.Session != m_Peer) {
                if (m_Peer) { m_Retired.push_back(m_Peer); ResetStream(); ++m_Total.PeerRestarts; m_PeerRestarted = true; }
                m_Peer = h.Session; m_AckOwed = true;
            }
            if (!CountDatagram(h.Seq)) { ++m_Total.Repeated; m_AckOwed = true; return true; }
            ++m_Total.DatagramsIn; m_Total.BytesIn += n; m_LastRxUs = now;
            const bool ours = h.Peer == m_Session;
            if (ours) Confirm(h.Ack, h.AckBits, now);
            for (size_t at = sizeof h; at + sizeof(MessageHeader) <= n;) {
                MessageHeader m; std::memcpy(&m, d + at, sizeof m); at += sizeof m; if (at + m.Len > n) break;
                const uint8_t* b = d + at; at += m.Len;
                if (!(m.Flags & kReliable)) { ready.push_back({ m, h.Seq, h.TimeUs, std::vector<uint8_t>(b, b + m.Len) }); continue; }
                if (!ours) continue;
                m_AckOwed = true;
                if (m.Rel < m_RxNext || m_Early.count(m.Rel)) { ++m_Total.Duplicates; continue; }
                if (m.Rel >= m_RxNext + kWindow) continue;
                m_Early[m.Rel] = { m, h.Seq, h.TimeUs, std::vector<uint8_t>(b, b + m.Len) };
                for (auto it = m_Early.find(m_RxNext); it != m_Early.end(); it = m_Early.find(m_RxNext)) {
                    Message x = std::move(it->second); m_Early.erase(it); ++m_RxNext;
                    if (m_Parts.size() + x.Body.size() <= kMaxMessage) m_Parts.insert(m_Parts.end(), x.Body.begin(), x.Body.end());
                    if (x.H.Flags & kMore) continue;
                    x.Body.swap(m_Parts); m_Parts.clear(); ready.push_back(std::move(x));
                }
            }
            for (const Message& m : ready) { Count& c = m_Count[m.H.Type]; ++c.Rx; c.RxBytes += m.Body.size(); c.RxRel += m.H.Flags & kReliable; }
        }
        for (const Message& m : ready) deliver({ m.H.Type, (m.H.Flags & kReliable) != 0, m.H.Run, m.H.Scene, m.Seq, m.TimeUs, m.Body.data(), m.Body.size() });
        return true;
    }
    void SetRtt(uint64_t us) { std::lock_guard l(m_Mx); m_RttUs = std::min<uint64_t>(us, 2000000); }
    bool TakePeerRestarted() { std::lock_guard l(m_Mx); const bool r = m_PeerRestarted; m_PeerRestarted = false; return r; }
    bool PeerKnown() const { return m_Peer != 0; }
    size_t Waiting() const { std::lock_guard l(m_Mx); return m_Out.size(); }
    uint64_t OldestWaitUs(uint64_t now) const { std::lock_guard l(m_Mx); for (const Pending& m : m_Out) if (!m.Got && m.Tries) return now - m.FirstUs; return 0; }
    Totals Total() const { std::lock_guard l(m_Mx); return m_Total; }
    Count Of(uint8_t type) const { std::lock_guard l(m_Mx); return m_Count[type]; }

private:
    struct Pending {
        uint32_t Rel; uint64_t SentUs; uint32_t Tries; bool Got; std::vector<uint8_t> Bytes; uint64_t FirstUs = 0;
    };
    struct Loose { int Priority; std::vector<uint8_t> Bytes; };
    struct Message { MessageHeader H; uint32_t Seq; uint64_t TimeUs; std::vector<uint8_t> Body; };

    static std::vector<uint8_t> Pack(uint8_t type, uint8_t flags, uint8_t run, uint32_t scene, uint32_t rel, const void* body, size_t len) {
        std::vector<uint8_t> v(sizeof(MessageHeader) + len); const MessageHeader h{ type, flags, run, 0, (uint16_t)len, 0, rel, scene };
        std::memcpy(v.data(), &h, sizeof h); if (len) std::memcpy(v.data() + sizeof h, body, len); return v;
    }
    void ResetStream() {
        m_Out.clear(); m_NextRel = 0; m_RxNext = 1; m_Early.clear(); m_Parts.clear(); m_DgTop = 0; m_DgSeen = 0; m_AckOwed = false;
        for (Count& c : m_Count) c.TxRel = c.RxRel = 0;
    }
    uint32_t AckBits() const {
        uint32_t b = 0; for (auto it = m_Early.begin(); it != m_Early.end() && it->first < m_RxNext + 33; ++it) if (it->first > m_RxNext) b |= 1u << (it->first - m_RxNext - 1);
        return b;
    }
    void Confirm(uint32_t ack, uint32_t bits, uint64_t) {
        while (!m_Out.empty() && m_Out.front().Rel <= ack) m_Out.pop_front();
        if (bits) for (Pending& m : m_Out) { const uint32_t n = m.Rel - ack - 2; if (m.Rel >= ack + 2 && n < 32 && (bits >> n & 1)) m.Got = true; else if (m.Rel > ack + 33) break; }
    }
    bool CountDatagram(uint32_t seq) {
        if (!m_DgTop) { m_DgTop = seq; m_DgSeen = 1; return true; }
        if (seq > m_DgTop) {
            const uint32_t step = seq - m_DgTop; m_Total.Lost += step - 1; m_DgSeen = step >= 64 ? 1 : (m_DgSeen << step) | 1; m_DgTop = seq; return true;
        }
        const uint32_t back = m_DgTop - seq; if (back >= 64 || (m_DgSeen >> back & 1)) return false;
        m_DgSeen |= 1ull << back; ++m_Total.Swapped; if (m_Total.Lost) --m_Total.Lost; return true;
    }

    mutable std::mutex m_Mx;
    uint32_t m_Magic = 0, m_Session = 0, m_Peer = 0, m_DgSeq = 0, m_NextRel = 0, m_RxNext = 1, m_DgTop = 0; uint16_t m_Version = 0; uint64_t m_DgSeen = 0, m_RttUs = 60000, m_LastRxUs = 0;
    bool m_AckOwed = false, m_PeerRestarted = false;
    std::deque<Pending> m_Out; std::vector<Loose> m_Loose; std::map<uint32_t, Message> m_Early; std::vector<uint8_t> m_Parts; std::vector<uint32_t> m_Retired;
    Totals m_Total; Count m_Count[256];
};
}
