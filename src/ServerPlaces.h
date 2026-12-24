#pragma once
#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <string>
#include <vector>
namespace GL::LocalGhost {
struct ServerPlaces {
    static constexpr size_t kNone = (size_t)-1; size_t auth1 = kNone, auth2 = kNone, config = kNone, https = kNone, length = kNone, offline = kNone;
    bool All() const { return auth1 != kNone && auth2 != kNone && config != kNone && https != kNone && length != kNone && offline != kNone; }
};
namespace Places {
struct Pat { std::vector<int> b; int lead = 0; };
inline Pat Parse(const char* s) {
    Pat p; std::string t; for (const char* c = s; *c; ++c) if (*c != ' ') t += *c;
    for (size_t i = 0; i < t.size();) {
        if (t[i] == '?') { if (p.b.empty()) p.lead++; else p.b.push_back(-1); i += 1; }
        else { p.b.push_back((int)strtol(t.substr(i, 2).c_str(), nullptr, 16)); i += 2; }
    }
    return p;
}
inline std::vector<size_t> Find(const uint8_t* img, size_t n, const char* pat) {
    const Pat p = Parse(pat); std::vector<size_t> r; const size_t m = p.b.size();
    for (size_t i = 0; i + m < n; ++i) {
        const void* next = std::memchr(img + i, p.b[0], n - m - i); if (!next) break; i = (size_t)((const uint8_t*)next - img);
        size_t k = 1; for (; k < m; ++k) if (p.b[k] >= 0 && img[i + k] != p.b[k]) break;
        if (k == m) { if (i >= (size_t)p.lead) r.push_back(i - p.lead); if (r.size() > 4) break; }
    }
    return r;
}
inline size_t One(const uint8_t* img, size_t n, std::initializer_list<const char*> pats) {
    std::vector<size_t> all; for (const char* p : pats) { const auto v = Find(img, n, p); all.insert(all.end(), v.begin(), v.end()); }
    return all.size() == 1 ? all[0] : ServerPlaces::kNone;
}
}
inline ServerPlaces FindServerPlaces(const uint8_t* img, size_t n) {
    using Places::One; constexpr size_t none = ServerPlaces::kNone; ServerPlaces o; const auto i32 = [&](size_t a) { int32_t v; std::memcpy(&v, img + a, 4); return v; };
    o.auth1 = One(img, n, { "75084883f90675eceb22", "90904883f90675eceb22" });
    o.auth2 = One(img, n, { "0f84c20000004584ed0f85", "9090909090904584ed0f85" });
    const size_t c = One(img, n, { "488905 ? ? ? ? 488d0d ? ? ? ? 4883c4205b48ff25 ? ? ? 01" }); if (c != none) o.config = c + 14 + i32(c + 10);
    o.https = One(img, n, { "68747470733a2f2f7b307d00", "687474703a2f2f7b307d00" });
    const size_t l = One(img, n, { "488945d741b8 ? 000080 448945b7" }); if (l != none) o.length = l + 6;
    const size_t d = One(img, n, { "baa7935217488d0d" }); if (d != none) o.offline = d + 0x22 + i32(d + 0x1A);
    return o;
}
}
