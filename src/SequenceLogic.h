#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
namespace GL::Seq {
constexpr int64_t kLongMs = 3000;
constexpr uint64_t kReportMs = 1500, kKeepMs = 20000, kFreshMs = 5000, kStepMs = 100, kMissingMs = 4000;
constexpr double kStartMs = 150, kDoneMs = 40, kFarMs = 20000, kWideMs = 8000;
struct Where { uint32_t begins = 0; int64_t at = 0, whole = 0; bool on = false; };
inline bool Long(int64_t whole) { return whole == 0 || whole >= kLongMs; }
inline bool Behind(const Where& here, const Where& there, int64_t age, double& ms) {
    const int64_t then = there.at + age;
    if (there.begins == here.begins) {
        if (there.whole && !here.whole) return false;
        ms = (double)(then - here.at); return true;
    }
    if (there.begins == here.begins + 1 && here.whole) { ms = (double)(here.whole - here.at + then); return true; }
    if (there.begins + 1 == here.begins && there.on && there.whole) { ms = (double)(then - there.whole - here.at); return true; }
    return false;
}
struct Pace {
    bool going = false;
    float Rate(double behind) {
        const double far = std::fabs(behind);
        if (far > kFarMs || far < (going ? kDoneMs : kStartMs)) { going = false; return 1.f; }
        going = true;
        const double least = far > kWideMs ? 0.5 : 0.25, most = far > kWideMs ? 1.0 : 0.25;
        return (float)(1.0 + std::clamp(behind / 2000.0, -least, most));
    }
};
}
