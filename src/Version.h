#pragma once
#include <cstdlib>
#include <string>
#define GL_LAUNCHER "2.15"
namespace GL::Version {
inline constexpr char kBeacon[] = "GL2 " GL_LAUNCHER;
inline bool Valid(const std::string& v) {
    if (v.empty() || v.size() > 20 || v.find_first_not_of("0123456789.") != std::string::npos || v.front() == '.' || v.back() == '.' || v.find("..") != std::string::npos) return false;
    size_t digits = 0; for (char c : v) if (digits = c == '.' ? 0 : digits + 1; digits > 6) return false;
    return true;
}
inline int Compare(const std::string& a, const std::string& b) {
    const char *x = a.c_str(), *y = b.c_str();
    while (*x || *y) {
        char *p = const_cast<char*>(x), *q = const_cast<char*>(y);
        const long m = *x ? strtol(x, &p, 10) : 0, n = *y ? strtol(y, &q, 10) : 0; if (m != n) return m < n ? -1 : 1;
        x = *p == '.' ? p + 1 : p; y = *q == '.' ? q + 1 : q;
    }
    return 0;
}
inline bool Read(const char* data, size_t size, std::string& version) {
    const std::string s(data, size); if (s == "GL1") { version.clear(); return true; }
    if (s.rfind("GL2 ", 0) || !Valid(s.substr(4))) return false; version = s.substr(4); return true;
}
inline std::string Problem(const std::string& other, const std::string& own = GL_LAUNCHER) {
    if (other.empty()) return "The other player has an older Glacier Link. They need version " + own + ".";
    const int c = Compare(other, own); if (!c) return "";
    return c < 0 ? "The other player has Glacier Link " + other + ". They need version " + own + "." : "You have Glacier Link " + own + ". You need version " + other + ".";
}
}
