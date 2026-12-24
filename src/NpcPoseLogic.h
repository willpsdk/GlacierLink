#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <deque>
#include <vector>
namespace GL::Pose {
struct V { float x, y, z; };
struct Q { float x, y, z, w; };
struct Bone { Q q; V p; };
inline V operator+(V a, V b) { return { a.x + b.x, a.y + b.y, a.z + b.z }; }
inline V operator-(V a, V b) { return { a.x - b.x, a.y - b.y, a.z - b.z }; }
inline V operator*(V a, float k) { return { a.x * k, a.y * k, a.z * k }; }
inline float Len(V a) { return std::sqrt(a.x * a.x + a.y * a.y + a.z * a.z); }
inline V Cross(V a, V b) { return { a.y * b.z - a.z * b.y, a.z * b.x - a.x * b.z, a.x * b.y - a.y * b.x }; }
inline Q Conj(Q q) { return { -q.x, -q.y, -q.z, q.w }; }
inline float Dot(Q a, Q b) { return a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w; }
inline Q Norm(Q q) { const float l = std::sqrt(Dot(q, q)); return l > 1e-6f ? Q{ q.x / l, q.y / l, q.z / l, q.w / l } : Q{ 0, 0, 0, 1 }; }
inline Q Mul(Q a, Q b) {
    return { a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
             a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z };
}
inline V Rot(Q q, V v) { const V u{ q.x, q.y, q.z }; const V t = Cross(u, v) * 2.f; return v + t * q.w + Cross(u, t); }
inline Bone Under(const Bone& parent, const Bone& local) { return { Mul(parent.q, local.q), parent.p + Rot(parent.q, local.p) }; }
inline Bone Relative(const Bone& parent, const Bone& world) { const Q i = Conj(parent.q); return { Mul(i, world.q), Rot(i, world.p - parent.p) }; }
inline Q Nlerp(Q a, Q b, float t) {
    const float s = Dot(a, b) < 0 ? -1.f : 1.f;
    return Norm({ a.x + (b.x * s - a.x) * t, a.y + (b.y * s - a.y) * t, a.z + (b.z * s - a.z) * t, a.w + (b.w * s - a.w) * t });
}
inline Bone Blend(const Bone& a, const Bone& b, float t) { return { Nlerp(a.q, b.q, t), a.p + (b.p - a.p) * t }; }
inline Q FromAxes(const float m[9]) {
    const float tr = m[0] + m[4] + m[8]; Q q;
    if (tr > 0) { const float s = std::sqrt(tr + 1.f) * 2; q = { (m[5] - m[7]) / s, (m[6] - m[2]) / s, (m[1] - m[3]) / s, s / 4 }; }
    else if (m[0] > m[4] && m[0] > m[8]) { const float s = std::sqrt(1 + m[0] - m[4] - m[8]) * 2; q = { s / 4, (m[1] + m[3]) / s, (m[2] + m[6]) / s, (m[5] - m[7]) / s }; }
    else if (m[4] > m[8]) { const float s = std::sqrt(1 + m[4] - m[0] - m[8]) * 2; q = { (m[1] + m[3]) / s, s / 4, (m[5] + m[7]) / s, (m[6] - m[2]) / s }; }
    else { const float s = std::sqrt(1 + m[8] - m[0] - m[4]) * 2; q = { (m[2] + m[6]) / s, (m[5] + m[7]) / s, s / 4, (m[1] - m[3]) / s }; }
    return Norm(q);
}
inline bool Sane(const Bone& b, float reach) {
    const float l = Dot(b.q, b.q);
    return l > 0.9f && l < 1.1f && std::fabs(b.p.x) < reach && std::fabs(b.p.y) < reach && std::fabs(b.p.z) < reach;
}
inline Bone World(const Bone& entity, const Bone* local, const int32_t* parent, int i) {
    Bone b = local[i];
    for (int guard = 0, p = parent[i]; p >= 0 && guard < 512; p = parent[p], ++guard) b = Under(local[p], b);
    return Under(entity, b);
}

struct Frame { double ms = 0; Bone entity{}; std::vector<Bone> b; };
inline uint32_t SkeletonHash(const int32_t* parent, int n) {
    uint32_t h = 2166136261u; for (int i = 0; i < n; ++i) { h ^= (uint32_t)parent[i]; h *= 16777619u; }
    return h ^ (uint32_t)n;
}
inline std::vector<float> Reach(const std::vector<Bone>& bind, const std::vector<int32_t>& parent) {
    const int n = (int)bind.size(); std::vector<V> at((size_t)n); std::vector<float> r((size_t)n, 0.04f); const Bone one{ { 0, 0, 0, 1 }, { 0, 0, 0 } };
    for (int i = 0; i < n; ++i) at[i] = World(one, bind.data(), parent.data(), i).p;
    for (int i = 0; i < n; ++i) for (int p = parent[i], guard = 0; p >= 0 && guard < 512; p = parent[p], ++guard) r[p] = std::max(r[p], Len(at[i] - at[p]) + 0.04f);
    return r;
}
constexpr float kQuarter = 1.189207115f, kReachLeast = 0.04f, kOffLeast = 0.0001f;
inline uint8_t ReachStep(float reach) { float r = kReachLeast; int k = 0; while (r < reach && k < 40) { r *= kQuarter; ++k; } return (uint8_t)k; }
inline uint8_t OffStep(float off) { float o = kOffLeast * kQuarter; int k = 0; while (o <= off && k < 48) { o *= kQuarter; ++k; } return (uint8_t)k; }
inline float OffOf(uint8_t step) { float o = kOffLeast; for (int i = 0; i < step && i < 48; ++i) o *= kQuarter; return o; }
inline int TurnBits(uint8_t reachStep, uint8_t offStep) { const int q = 39 + reachStep - offStep, b = 1 + (q > 0 ? q >> 2 : 0); return b < 3 ? 3 : b > 16 ? 16 : b; }
struct Shape { std::vector<int32_t> parent; std::vector<Bone> bind; std::vector<float> reach; std::vector<uint8_t> step; uint32_t hash = 0; };
inline void Describe(Shape& s) {
    const int n = (int)s.parent.size(); s.reach = Reach(s.bind, s.parent); s.step.resize((size_t)n); s.hash = SkeletonHash(s.parent.data(), n);
    for (int i = 0; i < n; ++i) { s.step[i] = ReachStep(s.reach[i]); s.hash ^= s.step[i]; s.hash *= 16777619u; }
}
struct BitsOut {
    std::vector<uint8_t>& o; uint64_t acc = 0; int n = 0;
    void Put(uint32_t v, int bits) { acc |= (uint64_t)(v & (uint32_t)((1ull << bits) - 1)) << n; n += bits; while (n >= 8) { o.push_back((uint8_t)acc); acc >>= 8; n -= 8; } }
    void End() { if (n) o.push_back((uint8_t)acc); acc = 0; n = 0; }
};
struct BitsIn {
    const uint8_t* d; size_t len, at = 0; uint64_t acc = 0; int n = 0; bool ok = true;
    uint32_t Get(int bits) { while (n < bits) { if (at >= len) { ok = false; return 0; } acc |= (uint64_t)d[at++] << n; n += 8; } const uint32_t v = (uint32_t)(acc & ((1ull << bits) - 1)); acc >>= bits; n -= bits; return v; }
    int Signed(int bits) { const uint32_t v = Get(bits); return v >> (bits - 1) & 1 ? (int)v - (int)(1u << bits) : (int)v; }
    bool End() const { return ok && at == len && n < 8 && !acc; }
};
constexpr float kTurnRange[4] = { 0.70710678f, 0.35355339f, 0.17677670f, 0.04419417f }; constexpr int kTurnLess[4] = { 0, 1, 2, 4 };
inline Q PutTurn(BitsOut& o, Q q, int bits) {
    q = Norm(q); if (q.w < 0) q = { -q.x, -q.y, -q.z, -q.w }; const float v[4] = { q.x, q.y, q.z, q.w }, m = std::max({ std::fabs(q.x), std::fabs(q.y), std::fabs(q.z) }); int k = 3; while (k && !(m <= kTurnRange[k])) --k;
    int big = 3; if (!k) for (int i = 0; i < 4; ++i) if (std::fabs(v[i]) > std::fabs(v[big])) big = i;
    const int b = std::max(2, bits - kTurnLess[k]), most = (1 << (b - 1)) - 1; const float s = v[big] < 0 ? -1.f : 1.f, step = kTurnRange[k] / (float)most; float r[4] = {}, sum = 0; o.Put((uint32_t)k, 2); if (!k) o.Put((uint32_t)big, 2);
    for (int i = 0; i < 4; ++i) if (i != big) { const float f = v[i] * s / kTurnRange[k] * most; const int w = !(f > -most) ? -most : f > most ? most : (int)std::lround(f); o.Put((uint32_t)w, b); r[i] = w * step; sum += r[i] * r[i]; }
    r[big] = std::sqrt(sum < 1 ? 1 - sum : 0.f); return { r[0], r[1], r[2], r[3] };
}
inline Q TakeTurn(BitsIn& i, int bits) {
    const int k = (int)i.Get(2), big = k ? 3 : (int)i.Get(2), b = std::max(2, bits - kTurnLess[k]); const float step = kTurnRange[k] / (float)((1 << (b - 1)) - 1); float v[4] = {}, sum = 0;
    for (int j = 0; j < 4; ++j) if (j != big) { v[j] = i.Signed(b) * step; sum += v[j] * v[j]; }
    v[big] = std::sqrt(sum < 1 ? 1 - sum : 0.f); return { v[0], v[1], v[2], v[3] };
}
constexpr int kNearBits[4] = { 4, 6, 9, 13 }, kFarBits[4] = { 7, 11, 14, 0 };
inline V PutPlace(BitsOut& o, V from, V to, float step, const int (&bits)[4]) {
    const V d = to - from; const float f[3] = { d.x / step, d.y / step, d.z / step }; int w[3] = {}, k = 0; bool far = false; for (int i = 0; i < 3; ++i) { if (!(std::fabs(f[i]) < 1e6f)) far = true; else w[i] = (int)std::lround(f[i]); }
    if (!far) for (; k < 4; ++k) { if (!bits[k]) { k = 4; break; } const int most = (1 << (bits[k] - 1)) - 1; if (std::abs(w[0]) <= most && std::abs(w[1]) <= most && std::abs(w[2]) <= most) break; }
    if (far || k == 4) { o.Put(7, 3); const float p[3] = { to.x, to.y, to.z }; for (float x : p) { uint32_t u; std::memcpy(&u, &x, 4); o.Put(u, 32); } return to; }
    o.Put((uint32_t)k, 2); if (k == 3) o.Put(0, 1); for (int x : w) o.Put((uint32_t)x, bits[k]);
    return from + V{ w[0] * step, w[1] * step, w[2] * step };
}
inline V TakePlace(BitsIn& i, V from, float step, const int (&bits)[4]) {
    const int k = (int)i.Get(2); if (k == 3 && i.Get(1)) { float p[3]; for (float& x : p) { const uint32_t u = i.Get(32); std::memcpy(&x, &u, 4); } return { p[0], p[1], p[2] }; }
    if (!bits[k]) { i.ok = false; return from; } float p[3]; for (float& x : p) x = i.Signed(bits[k]) * step; return from + V{ p[0], p[1], p[2] };
}
inline void PutMask(const std::vector<uint8_t>& m, std::vector<uint8_t>& out) {
    const size_t at = out.size(); out.resize(at + (m.size() + 7) / 8, 0);
    for (size_t i = 0; i < m.size(); ++i) if (m[i]) { out[at + i / 8] |= 1 << (i & 7); out.push_back(m[i]); }
}
inline bool TakeMask(const uint8_t* d, size_t len, size_t& at, std::vector<uint8_t>& m) {
    const size_t top = at; at += (m.size() + 7) / 8; if (at > len) return false;
    for (size_t i = 0; i < m.size(); ++i) { m[i] = 0; if (d[top + i / 8] & (1 << (i & 7))) { if (at >= len) return false; m[i] = d[at++]; } }
    return true;
}
inline void Pack(const Frame& f, const Shape& s, float off, std::vector<uint8_t>& out, const Frame* from = nullptr) {
    const size_t n = f.b.size(); const uint8_t os = OffStep(off); const float step = OffOf(os); std::vector<uint8_t> turn((n + 7) / 8, 0), move((n + 7) / 8, 0), rest; rest.reserve(n * 2); BitsOut o{ rest };
    const Bone none{ { 0, 0, 0, 1 }, { 0, 0, 0 } }; const Bone& e = from ? from->entity : none; const int whole = TurnBits(ReachStep(1.f), os); Bone at;
    at.p = PutPlace(o, e.p, f.entity.p, step, kFarBits); at.q = Norm(Mul(e.q, PutTurn(o, Mul(Conj(e.q), f.entity.q), whole)));
    for (size_t i = 0; i < n; ++i) {
        const Bone& b = f.b[i]; const Bone& r = from ? from->b[i] : s.bind[i]; const int bits = TurnBits(s.step[i], os);
        if (s.parent[i] < 0) { const Bone x = Under(at, from ? Relative(e, r) : r); PutPlace(o, x.p, b.p, step, kFarBits); PutTurn(o, Mul(Conj(x.q), b.q), bits); continue; }
        const float d = Dot(b.q, r.q), l = Dot(b.q, b.q) * Dot(r.q, r.q), w = 4 * (1 - d * d / l) * s.reach[i] * s.reach[i];
        if (!(w <= off * off)) { turn[i / 8] |= 1 << (i & 7); PutTurn(o, Mul(Conj(r.q), b.q), bits); }
        if (!(Len(b.p - r.p) <= off)) { move[i / 8] |= 1 << (i & 7); PutPlace(o, r.p, b.p, step, kNearBits); }
    }
    o.End(); out.assign(1, os); PutMask(turn, out); PutMask(move, out); out.insert(out.end(), rest.begin(), rest.end());
}
inline bool Unpack(const uint8_t* d, size_t len, const Shape& s, Frame& f, const Frame* from = nullptr) {
    const size_t n = s.bind.size(); size_t at = 1; if (len < 2 || d[0] > 48 || (from && from->b.size() != n)) return false; const uint8_t os = d[0]; const float step = OffOf(os);
    std::vector<uint8_t> turn((n + 7) / 8), move((n + 7) / 8); if (!TakeMask(d, len, at, turn) || !TakeMask(d, len, at, move)) return false;
    BitsIn i{ d + at, len - at }; const Bone none{ { 0, 0, 0, 1 }, { 0, 0, 0 } }; const Bone& e = from ? from->entity : none; const int whole = TurnBits(ReachStep(1.f), os);
    f.entity.p = TakePlace(i, e.p, step, kFarBits); f.entity.q = Norm(Mul(e.q, TakeTurn(i, whole))); if (!i.ok || !Sane(f.entity, 1e5f)) return false;
    f.b = from ? from->b : s.bind;
    for (size_t k = 0; k < n; ++k) {
        Bone& b = f.b[k]; const int bits = TurnBits(s.step[k], os); const bool root = s.parent[k] < 0;
        if (root) { const Bone x = Under(f.entity, from ? Relative(e, b) : b); b.p = TakePlace(i, x.p, step, kFarBits); b.q = Norm(Mul(x.q, TakeTurn(i, bits))); if (!i.ok || !Sane(b, 1e5f)) return false; continue; }
        if (turn[k / 8] & (1 << (k & 7))) b.q = Norm(Mul(b.q, TakeTurn(i, bits)));
        if (move[k / 8] & (1 << (k & 7))) { b.p = TakePlace(i, b.p, step, kNearBits); if (!Sane(b, 1e4f)) return false; }
        if (!i.ok) return false;
    }
    return i.End();
}
struct KeyPose { uint16_t id = 0; double ms = 0; Frame f; };
struct Keys {
    KeyPose use, next; double marked = -1e9;
    const Frame* From() const { return use.id ? &use.f : nullptr; }
    void Clear() { *this = Keys{}; }
    void Got(uint16_t id) { if (id && next.id == id) { use = std::move(next); next = {}; } }
    void Lost(uint16_t id) { if (id && use.id == id) use = {}; if (id && next.id == id) next = {}; }
    bool Due(double t, uint32_t gapMs) {
        if (next.id && t - next.ms > std::max(1000.0, 4.0 * gapMs)) next = {};
        return !next.id && t - marked >= std::max(500.0, 2.0 * gapMs);
    }
    void Mark(uint16_t id, double t, Frame&& asRead) { marked = t; next.id = id; next.ms = t; next.f = std::move(asRead); }
};
struct Known {
    std::deque<KeyPose> k;
    const Frame* Find(uint16_t id) const { for (const KeyPose& p : k) if (p.id == id) return &p.f; return nullptr; }
    void Add(uint16_t id, double t, const Frame& f) { for (KeyPose& p : k) if (p.id == id) { p.ms = t; p.f = f; return; } KeyPose n; n.id = id; n.ms = t; n.f = f; k.push_back(std::move(n)); while (k.size() > 4) k.pop_front(); }
};
inline float Worst(const Frame& a, const Frame& b, const std::vector<int32_t>& parent) {
    if (a.b.size() != b.b.size() || a.b.size() != parent.size()) return 1e9f;
    const Bone one{ { 0, 0, 0, 1 }, { 0, 0, 0 } }; float w = 0;
    for (int i = 0; i < (int)parent.size(); ++i) { const float d = Len(World(one, a.b.data(), parent.data(), i).p - World(one, b.b.data(), parent.data(), i).p); if (!(d <= w)) w = std::isfinite(d) ? d : 1e9f; }
    return w;
}

constexpr uint32_t kStaleMs = 300;
constexpr double kTicks = 16;
struct Unwrap { int64_t full = 0; bool have = false; double Ms(uint32_t raw) { full = have ? full + (int32_t)(raw - (uint32_t)(uint64_t)full) : (int64_t)raw; have = true; return (double)full / kTicks; } };
inline uint32_t Stamp(double ms) { return (uint32_t)(uint64_t)(int64_t)std::llround(ms * kTicks); }
struct FrameClock {
    double at = 0, wall = 0; int64_t game = 0; bool have = false;
    double Tick(double now, int64_t ticks) {
        const double step = (double)(ticks - game) * 1000.0 / 1048576.0, real = now - wall; const bool fits = have && step > 0 && std::fabs(step - real) < 30; wall = now; game = ticks; have = true;
        if (!fits || std::fabs(at + step - now) > 25) return at = now;
        at += step; return at += (now - at) * 0.04;
    }
};
struct Clock {
    static constexpr int kWindows = 6; static constexpr double kWindowMs = 2000;
    double lead = 0, late = 0, low[kWindows] = {}, turn = 0; int n = 0; bool have = false;
    void Hear(double now, double ms) {
        const double l = now - ms;
        if (!have || std::fabs(l - lead) > 3000) { *this = Clock{}; have = true; turn = now; for (double& x : low) x = l; }
        if (now - turn > kWindowMs) { turn = now; n = (n + 1) % kWindows; low[n] = l; }
        low[n] = std::min(low[n], l); lead = *std::min_element(low, low + kWindows);
        const double over = std::min(350.0, std::max(0.0, l - lead - 10.0)); late += (over - late) * (over > late ? 0.1 : 0.004);
    }
};
inline double DelayFor(uint32_t gapMs) { return 2.0 * gapMs + 44; }
struct Mix { const Frame* f[4] = {}; float w[4] = {}; int n = 0; };
inline Bone Weigh(const Mix& m, const Bone* const (&b)[4]) {
    if (m.n == 1) return *b[0]; Bone o{ { 0, 0, 0, 0 }, { 0, 0, 0 } }; const Q& lead = b[m.n == 4 ? 1 : 0]->q;
    for (int i = 0; i < m.n; ++i) { if (!b[i]) continue; const float w = m.w[i], q = Dot(lead, b[i]->q) < 0 ? -w : w; o.q.x += b[i]->q.x * q; o.q.y += b[i]->q.y * q; o.q.z += b[i]->q.z * q; o.q.w += b[i]->q.w * q; o.p = o.p + b[i]->p * w; }
    o.q = Norm(o.q); return o;
}
inline Bone Place(const Mix& m) { const Bone* b[4] = {}; for (int i = 0; i < m.n; ++i) b[i] = m.f[i] ? &m.f[i]->entity : nullptr; return Weigh(m, b); }
inline Bone Limb(const Mix& m, size_t k) { const Bone* b[4] = {}; for (int i = 0; i < m.n; ++i) b[i] = m.f[i] ? &m.f[i]->b[k] : nullptr; return Weigh(m, b); }
struct Player {
    std::deque<Frame> f; double delay = DelayFor(33), play = 0, to = 0, stepped = 0; bool on = false;
    void Step(double now, const Clock& c, uint32_t gapMs, bool drawn = true) {
        const double want = DelayFor(gapMs) + c.late, dt = stepped ? std::max(0.0, now - stepped) : 0, far = std::fabs(want - delay), most = drawn && stepped ? dt * (far < 300 ? 0.12 : far > 1000 ? 0.35 : 0.12 + (far - 300) / 700 * 0.23) : 1e9;
        delay += want > delay + most ? most : want < delay - most ? -most : want - delay; stepped = now; to = now - c.lead - delay;
        if (f.empty()) { on = false; return; }
        if (!on) { play = to; on = c.have && to >= f.front().ms; return; }
        const double was = play, off = to - (was + dt); if (!drawn || std::fabs(off) > 400) play = to; else play = was + dt + std::min(dt * 0.15, std::max(-dt * 0.15, off));
        if (play > f.back().ms) play = drawn && was <= f.back().ms + 1 ? std::max(was, f.back().ms) : f.back().ms;
    }
    void Add(Frame&& n, uint32_t gapMs = 33) {
        if (!f.empty() && n.ms - f.back().ms > std::max(1200u, 4 * gapMs)) { f.clear(); on = false; }
        if (f.empty() || n.ms > f.back().ms + 0.5) { f.push_back(std::move(n)); while (f.size() > 24) f.pop_front(); return; }
        if (n.ms <= f.front().ms) return; auto i = f.begin(); while (i->ms < n.ms) ++i; if (i->ms - n.ms > 0.5 && n.ms - (i - 1)->ms > 0.5) f.insert(i, std::move(n));
    }
    bool Ready() const { return on && !f.empty(); }
    bool Stale(uint32_t gapMs = 33) const { return f.empty() || to > f.back().ms + std::max<double>(kStaleMs, 1.5 * gapMs); }
    bool Pick(Mix& m) const {
        m = {}; if (f.empty()) return false; m.n = 1; m.w[0] = 1; m.f[0] = play <= f.front().ms ? &f.front() : &f.back(); if (play <= f.front().ms || play >= f.back().ms) return true;
        size_t i = 1; while (f[i].ms <= play) ++i; const Frame &a = f[i - 1], &b = f[i]; const double h = b.ms - a.ms, t = (play - a.ms) / h;
        const auto near = [](const Frame& x, const Frame& y) { return Len(y.entity.p - x.entity.p) <= std::max(0.6, (y.ms - x.ms) * 0.009); };
        const Frame* p = i > 1 && a.ms - f[i - 2].ms <= 3 * h && near(f[i - 2], a) ? &f[i - 2] : nullptr; const Frame* n = i + 1 < f.size() && f[i + 1].ms - b.ms <= 3 * h && near(b, f[i + 1]) ? &f[i + 1] : nullptr;
        if ((!p && !n) || !near(a, b)) { m.n = 2; m.f[0] = &a; m.f[1] = &b; m.w[0] = (float)(1 - t); m.w[1] = (float)t; return true; }
        const double d0 = p ? a.ms - p->ms : 0, d1 = n ? n->ms - b.ms : 0, al = p ? h * h / (d0 * (d0 + h)) : 0, be = p ? d0 / (d0 + h) : 1, ga = n ? h * h / (d1 * (d1 + h)) : 0, de = n ? d1 / (d1 + h) : 1;
        const double t2 = t * t, t3 = t2 * t, h00 = 2 * t3 - 3 * t2 + 1, h10 = t3 - 2 * t2 + t, h01 = 3 * t2 - 2 * t3, h11 = t3 - t2;
        m.n = 4; m.f[0] = p; m.f[1] = &a; m.f[2] = &b; m.f[3] = n; m.w[0] = (float)(-h10 * al); m.w[1] = (float)(h00 + h10 * (al - be) - h11 * de); m.w[2] = (float)(h01 + h10 * be + h11 * (de - ga)); m.w[3] = (float)(h11 * ga);
        return true;
    }
};
struct Pace {
    double pace = 0, quiet = 0, walked = 0, stuck = 0;
    void Add(float metres, double ms) {
        if (!(ms > 0.5) || ms > 400 || !(metres < 3.f)) { quiet = 0; return; } const double v = metres / ms * 1000;
        if (pace < 0.5) quiet = 0; else { walked += ms; if (v < pace * 0.3) quiet += ms; else { if (quiet < 250) stuck += quiet; quiet = 0; } }
        pace += (v - pace) * std::min(1.0, ms / 300);
    }
    void Into(Pace& all) { all.walked += walked; all.stuck += stuck; walked = stuck = 0; }
    double Share() const { return walked > 0 ? 100 * stuck / walked : 0; }
};
struct Slide {
    V from{ 0, 0, 0 }; double at = 0, ms = 0;
    void Begin(V off, double now) { from = off; at = now; ms = std::min(2500.0, std::max(200.0, Len(off) / 1.2 * 1000.0)); }
    void Hurry(double now) { if (ms > 0 && at + ms - now > 250) { from = Now(now); at = now; ms = 250; } }
    V Now(double now) const { const double t = ms > 0 ? (now - at) / ms : 1; if (t >= 1) return { 0, 0, 0 }; if (t <= 0) return from; return from * (float)(1 - t * t * (3 - 2 * t)); }
};
constexpr float kSlideMost = 8.f;
inline bool Jumped(float metres, double dtMs) { return metres > std::max(0.15, dtMs * 0.009) && metres < kSlideMost; }
struct Traffic {
    static constexpr double kMost = 400e3, kLeast = 80e3, kStart = 300e3;
    double budget = kStart, purse = 0, best = 0, over = 0, stretch = 1; int calm = 0;
    void Ping(double ms) {
        if (!(ms > 0) || ms > 5000) return; best = best > 0 ? std::min(best + 0.5, ms) : ms; over += (ms - best - over) * 0.4;
        if (over > 80) { if (++calm >= 2) { budget = std::max(kLeast, budget * (over > 200 ? 0.6 : 0.8)); calm = 0; } } else { calm = 0; if (over < 40) budget = std::min(kMost, budget + 8e3); }
    }
    void Frame(double dtMs, double wanted) {
        purse = std::min(purse + budget * dtMs / 1000, budget * 0.05); const double s = std::max(1.0, wanted / (budget * 0.95)); stretch += (s - stretch) * std::min(1.0, dtMs / 300);
    }
};
enum Why : uint8_t { kNone = 0, kNear = 1 , kFall = 2, kTouched = 3 };
constexpr int kReasons = 4;
enum Flag : uint8_t { kGunInHand = 1, kCarried = 2 , kRemember = 4  };
inline bool Mirror(uint8_t here, uint8_t there) { return there > here; }
inline bool ClipLeads(const V& root, const Bone& entity, const Bone& clip) {
    if (Len(entity.p - clip.p) < 0.02f) return false;
    return Len(Under(clip, { { 0, 0, 0, 1 }, root }).p - clip.p) < Len(Under(entity, { { 0, 0, 0, 1 }, root }).p - clip.p);
}
inline void Axes(const Bone& b, float m[16]) {
    const V r[4] = { Rot(b.q, { 1, 0, 0 }), Rot(b.q, { 0, 1, 0 }), Rot(b.q, { 0, 0, 1 }), b.p };
    for (int i = 0; i < 4; ++i) { m[i * 4] = r[i].x; m[i * 4 + 1] = r[i].y; m[i * 4 + 2] = r[i].z; m[i * 4 + 3] = i == 3 ? 1.f : 0.f; }
}
inline float Ramp(float w, bool on, float dtMs, bool fall, float upMs = 150.f) { w += on ? dtMs / upMs : -dtMs / (fall ? 600.f : 250.f); return w < 0 ? 0 : w > 1 ? 1 : w; }
}
