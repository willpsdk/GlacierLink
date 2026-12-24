#pragma once
#include <cstdint>
namespace GL::Scene {
constexpr uint64_t kSceneMs = 20000, kTalkMs = 90000;
struct Uses {
    uint64_t mine = 0, theirs = 0; bool leaving = false;
    bool Theirs(uint64_t ms, uint64_t reach, bool applying) const {
        if (leaving) return false;
        if (applying) return true;
        return theirs && theirs > mine && ms - theirs < reach;
    }
};
enum class Track { Other, Camera, Body, Sound, Property };
inline bool Skip(Track t, bool onHero) { return t == Track::Camera || (onHero && t != Track::Other); }
}
