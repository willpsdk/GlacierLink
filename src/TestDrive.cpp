#include <WinSock2.h>
#include "ContractEvents.h"
#include "GameAddress.h"
#include "TestDrive.h"
#include "EnginePatch.h"
#include "FileLog.h"
#include "HeroTrace.h"
#include "Loadout.h"
#include "NpcPose.h"
#include "NpcSync.h"
#include "NpcVoice.h"
#include "WhoWrites.h"
#include <Functions.h>
#include <Globals.h>
#include <Glacier/ZInput.h>
#include <Glacier/ZModule.h>
#include <Glacier/ZScene.h>
#include <Glacier/ZCameraEntity.h>
#include <Glacier/ZHitman5.h>
#include <Glacier/ZSpatialEntity.h>
#include <IModSDK.h>
#include <Windows.h>
#include <mmdeviceapi.h>
#include <audiopolicy.h>
#pragma comment(lib, "ole32.lib")
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <mutex>
#include <sstream>
#include <string>
#include <vector>
namespace GL {
namespace {
const uint32_t kKbVt = 0x1f34020_rva, kMouseVt = 0x1f335c0_rva, kKbRead = 0xf8be70_rva, kMouseRead = 0xf8e090_rva; constexpr int kReadSlot = 38;
using ReadFn = void(*)(uint8_t*, char);
ReadFn o_Kb = nullptr, o_Mouse = nullptr; bool g_On = false; SOCKET g_Sock = INVALID_SOCKET;
struct KeyEv { uint64_t at; uint8_t code; bool down, mouse; };
std::mutex g_Mu; std::vector<KeyEv> g_Ev; uint64_t g_Cursor = 0; float g_Dx = 0, g_Dy = 0; uint64_t g_MoveUntil = 0; float g_MoveX = 0, g_MoveY = 0; uint32_t g_KbReads = 0, g_MouseReads = 0, g_KbOff = 0;
struct ObjData { uint32_t ofs, data, time, seq; uint64_t app; };
std::string g_Code; std::vector<KeyEv> g_Now;
long long FakeOk(void*, void*, void*, void*) { return 0; }
long long FakeData(void*, uint32_t size, ObjData* out, uint32_t* n) {
    static uint32_t seq = 0; uint32_t k = 0;
    if (size == sizeof(ObjData)) for (; k < g_Now.size() && k < *n; ++k) out[k] = { g_Now[k].code, g_Now[k].down ? 0x80u : 0u, GetTickCount(), ++seq, 0 };
    *n = k; return 0;
}
void* g_FakeVt[40]; void* g_Fake[2] = { g_FakeVt, nullptr };
std::vector<KeyEv> Due(bool mouse) {
    std::lock_guard<std::mutex> l(g_Mu); std::vector<KeyEv> r; const uint64_t ms = GetTickCount64();
    for (auto it = g_Ev.begin(); it != g_Ev.end();) if (it->mouse == mouse && it->at <= ms) { r.push_back(*it); it = g_Ev.erase(it); } else ++it;
    return r;
}
bool g_Copy = false;
void H_Kb(uint8_t* d, char flag) {
    if (!g_Copy) o_Kb(d, flag);
    ++g_KbReads; if (!d[0x98]) ++g_KbOff;
    g_Now = Due(false); if (g_Now.empty() && !g_Copy) return;
    void** dev = (void**)(d + 0x108); void* was = *dev; const uint8_t acquired = d[0x128];
    *dev = g_Fake; d[0x128] = 1; o_Kb(d, flag); *dev = was; d[0x128] = acquired;
}
void H_Mouse(uint8_t* d, char flag) {
    void** dev = (void**)(d + 0x100); void* was = *dev; if (g_Copy) *dev = nullptr;
    o_Mouse(d, flag); *dev = was; ++g_MouseReads; if (!d[0x98]) return;
    static bool wrote = false; float dx, dy; { std::lock_guard<std::mutex> l(g_Mu); dx = g_Dx; dy = g_Dy; g_Dx = g_Dy = 0; }
    if (dx != 0 || dy != 0 || wrote) { float* c = *(float**)(d + 0x60), *s = *(float**)(d + 0x68); c[0] = dx; c[1] = dy; c[2] = 0; s[0] += dx; s[1] += dy; wrote = dx != 0 || dy != 0; }
    for (const KeyEv& e : Due(true)) {
        uint8_t* cur = *(uint8_t**)(d + 0x38); int64_t* at = *(int64_t**)(d + 0x30); if (e.code >= *(int*)(d + 0x48) || cur[e.code] == (uint8_t)e.down) continue;
        at[e.code * 2 + 1] = at[e.code * 2]; at[e.code * 2] = *(int64_t*)(d + 0x90); cur[e.code] = e.down;
    }
}
using KindFn = void(*)(void*, int, char); KindFn o_Kind = nullptr;
void H_Kind(void* m, int kind, char fresh) {
    if (kind == 4) { static uint32_t k = 0; if (g_KbReads == k) { o_Kind(m, 1, 0); o_Kind(m, 0, 0); } k = g_KbReads; }
    o_Kind(m, kind, fresh);
}
bool PatchKind() {
    __try { void** slot = *(void***)Globals::InputDeviceManager + 8; DWORD old; if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false;
        o_Kind = (KindFn)*slot; InterlockedExchangePointer(slot, (void*)&H_Kind); VirtualProtect(slot, 8, old, &old); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool Patch(uint32_t vt, uint32_t expect, void* hook, ReadFn& orig) {
    uint8_t* base = (uint8_t*)GetModuleHandleA(nullptr); void** slot = (void**)(base + vt) + kReadSlot; DWORD old;
    __try { if (*slot != base + expect) return false; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false;
    orig = (ReadFn)*slot; InterlockedExchangePointer(slot, hook); VirtualProtect(slot, 8, old, &old); return true;
}
int KeyCode(const std::string& k) {
    static const struct { const char* n; uint8_t c; } t[] = { {"esc",1},{"1",2},{"2",3},{"3",4},{"4",5},{"5",6},{"6",7},{"7",8},{"8",9},{"9",10},{"0",11},{"back",14},{"tab",15},{"q",16},{"w",17},{"e",18},{"r",19},{"t",20},{"y",21},{"u",22},
        {"i",23},{"o",24},{"p",25},{"enter",28},{"ctrl",29},{"a",30},{"s",31},{"d",32},{"f",33},{"g",34},{"h",35},{"j",36},{"k",37},{"l",38},{"shift",42},{"z",44},{"x",45},{"c",46},{"v",47},{"b",48},{"n",49},{"m",50},{"alt",56},{"space",57},
        {"f1",59},{"f2",60},{"f3",61},{"f4",62},{"f5",63},{"f6",64},{"f7",65},{"f8",66},{"f9",67},{"f10",68},{"up",200},{"left",203},{"right",205},{"down",208},{"home",199},{"end",207},{"pgup",201},{"pgdn",209},{"del",211} };
    for (const auto& e : t) if (k == e.n) return e.c; return -1;
}
bool Hero(SMatrix& m) {
    __try { auto h = SDK()->GetLocalPlayer(); if (!h) return false; auto* sp = h.m_entityRef.QueryInterface<ZSpatialEntity>(); if (!sp) return false; m = sp->GetObjectToWorldMatrix(); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool MoveHero(const float p[3], const float* yaw) {
    __try {
        auto h = SDK()->GetLocalPlayer(); if (!h) return false; auto* sp = h.m_entityRef.QueryInterface<ZSpatialEntity>(); if (!sp) return false;
        SMatrix m = sp->GetObjectToWorldMatrix(); m.Trans.x = p[0]; m.Trans.y = p[1]; m.Trans.z = p[2];
        if (yaw) { const float c = cosf(*yaw), s = sinf(*yaw); m.YAxis = float4(c, s, 0, 0); m.XAxis = float4(s, -c, 0, 0); m.ZAxis = float4(0, 0, 1, 0); }
        sp->SetObjectToWorldMatrixFromEditor(m); return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool Camera(float& yaw, float& pitch, float* at = nullptr) {
    __try {
        auto* c = Functions::GetCurrentCamera->Call(); if (!c) return false; const SMatrix m = c->GetObjectToWorldMatrix();
        yaw = atan2f(-m.ZAxis.y, -m.ZAxis.x); pitch = asinf(std::clamp(-m.ZAxis.z, -1.f, 1.f)); if (at) { at[0] = m.Trans.x; at[1] = m.Trans.y; at[2] = m.Trans.z; } return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
float Wrap(float a) { while (a > 3.14159265f) a -= 6.2831853f; while (a < -3.14159265f) a += 6.2831853f; return a; }
struct Goal { bool look = false, walk = false, run = false; uint64_t aim = 0; float below = 0; float yaw = 0, pitch = 0, x = 0, y = 0, stop = 0.5f; uint64_t until = 0; std::string end = "none"; } g_Goal;
float g_PerCount = -0.0022f, g_PerCountY = -0.0022f; bool g_W = false, g_Shift = false;
void Press(uint8_t code, bool down, bool mouse = false, uint64_t at = 0) { std::lock_guard<std::mutex> l(g_Mu); g_Ev.push_back({ at ? at : GetTickCount64(), code, down, mouse }); }
void Walk(bool on) { if (on != g_W) { Press(17, on); g_W = on; } if (!on && g_Shift) { Press(42, false); g_Shift = false; } }
void Steer() {
    const uint64_t ms = GetTickCount64(); { std::lock_guard<std::mutex> l(g_Mu); if (ms < g_MoveUntil) { g_Dx += g_MoveX; g_Dy += g_MoveY; } }
    if (!g_Goal.look && !g_Goal.walk) return;
    if (ms > g_Goal.until) { g_Goal.end = "timeout"; Walk(false); g_Goal.look = g_Goal.walk = false; return; }
    float yaw, pitch, eye[3]; SMatrix h; if (!Camera(yaw, pitch, eye) || !Hero(h)) return;
    if (g_Goal.aim) {
        static std::vector<NpcInfo> l; NpcSyncList(l); static float b[40][3]; const NpcInfo* who = nullptr; for (const NpcInfo& n : l) if (n.key == g_Goal.aim) who = &n;
        if (!who || !NpcPoseRead(who->actor, b, 40)) { g_Goal.end = "nobody"; g_Goal.look = false; g_Goal.aim = 0; return; }
        int top = 0; for (int i = 1; i < 40; ++i) if (b[i][2] > b[top][2]) top = i;
        const float dx = b[top][0] - eye[0], dy = b[top][1] - eye[1], dz = b[top][2] - g_Goal.below - eye[2]; g_Goal.yaw = atan2f(dy, dx); g_Goal.pitch = atan2f(dz, sqrtf(dx * dx + dy * dy));
    }
    if (g_Goal.walk) {
        const float dx = g_Goal.x - h.Trans.x, dy = g_Goal.y - h.Trans.y, d = sqrtf(dx * dx + dy * dy);
        if (d < g_Goal.stop) { g_Goal.end = "arrived"; Walk(false); g_Goal.look = g_Goal.walk = false; return; }
        g_Goal.yaw = atan2f(dy, dx);
    }
    static uint64_t last = 0; static float lastErr = 0, sent = 0; if (ms - last < 15) return; last = ms;
    const float err = Wrap(g_Goal.yaw - yaw), errP = g_Goal.look && !g_Goal.walk ? g_Goal.pitch - pitch : -0.15f - pitch;
    if (fabsf(sent) > 20 && fabsf(err - lastErr) > 0.005f && fabsf(err) > fabsf(lastErr) + 0.01f && fabsf(err) < 2.8f) { static int bad = 0; if (++bad > 10) { bad = 0; g_PerCount = -g_PerCount; FileLog("[GL-TEST] the camera turns the other way: sign changed"); } }
    lastErr = err; sent = std::clamp(err / g_PerCount * 0.12f, -120.f, 120.f);
    { std::lock_guard<std::mutex> l(g_Mu); g_Dx += sent; g_Dy += std::clamp(errP / g_PerCountY * 0.08f, -40.f, 40.f); }
    if (g_Goal.walk) { Walk(fabsf(err) < 1.0f); if (g_W && g_Goal.run != g_Shift) { Press(42, g_Goal.run); g_Shift = g_Goal.run; } }
    else if (!g_Goal.aim && fabsf(err) < 0.03f && fabsf(errP) < 0.05f) { g_Goal.end = "looking"; g_Goal.look = false; }
}
#pragma pack(push, 1)
struct Row { double t; uint64_t key; float pos[3], yaw; uint8_t state; int8_t mode; uint8_t shown, tension; float bone[10][3]; };
#pragma pack(pop)
uint64_t g_Who = 0; int g_WhoN = 0;
FILE* g_Track = nullptr; uint32_t g_TrackEvery = 33, g_Rows = 0; float g_TrackR = 60; uint64_t g_TrackLast = 0; std::vector<uint64_t> g_Named;
double WallMs() { FILETIME f; GetSystemTimePreciseAsFileTime(&f); return (double)(((uint64_t)f.dwHighDateTime << 32 | f.dwLowDateTime) / 10) / 1000.0; }
float Yaw(const float* m) { return atan2f(m[5], m[4]); }
void Record(const TestState& s) {
    const uint64_t ms = GetTickCount64(); if (!g_Track || ms - g_TrackLast < g_TrackEvery) return; g_TrackLast = ms;
    const double t = WallMs(); SMatrix h; const bool hero = Hero(h); static std::vector<NpcInfo> list; NpcSyncList(list);
    auto put = [&](const Row& r) { fwrite(&r, sizeof r, 1, g_Track); ++g_Rows; };
    if (hero) { Row r{}; r.t = t; r.key = 1; r.pos[0] = h.Trans.x; r.pos[1] = h.Trans.y; r.pos[2] = h.Trans.z; r.yaw = atan2f(h.YAxis.y, h.YAxis.x); put(r); }
    if (s.havePeer) { Row r{}; r.t = t; r.key = 2; std::memcpy(r.pos, s.peer, 12); put(r); }
    for (const NpcInfo& n : list) {
        auto near_ = [&](float x, float y) { const float a = n.m[12] - x, b = n.m[13] - y; return a * a + b * b < g_TrackR * g_TrackR; };
        if (!(hero && near_(h.Trans.x, h.Trans.y)) && !(s.havePeer && near_(s.peer[0], s.peer[1]))) continue;
        Row r{}; r.t = t; r.key = n.key; std::memcpy(r.pos, n.m + 12, 12); r.yaw = Yaw(n.m); r.state = n.state; r.mode = n.mode; r.shown = (uint8_t)(n.shown | (NpcPoseDrawn(n.actor) ? 2 : 0)); r.tension = (uint8_t)n.tension;
        if (!NpcPoseRead(n.actor, r.bone, 10)) std::memset(r.bone, 0, sizeof r.bone);
        put(r);
        if (std::find(g_Named.begin(), g_Named.end(), n.key) == g_Named.end()) { g_Named.push_back(n.key); FileLog("[GL-TEST] track name %016llx '%s'", (unsigned long long)n.key, n.name); }
    }
}
std::string State(const TestState& s, int count, float radius, const std::string& find) {
    std::ostringstream o; o.setf(std::ios::fixed); o.precision(2); SMatrix h; float cy = 0, cp = 0; const bool hero = Hero(h), cam = Camera(cy, cp);
    o << "scene=" << s.scene << " gate=" << (s.gate ? s.gate : "playing") << " coop=" << s.coop << " linked=" << s.linked << " run=" << s.run << " goal=" << (g_Goal.walk ? "walking" : g_Goal.look ? "turning" : g_Goal.end) << " kb=" << g_KbReads << " kbOff=" << g_KbOff
      << " mouse=" << g_MouseReads << " room=\"" << s.room << "\"\n";
    if (hero) o << "hero " << h.Trans.x << " " << h.Trans.y << " " << h.Trans.z << " yaw " << atan2f(h.YAxis.y, h.YAxis.x) * 57.29578f; if (cam) o << " | cam yaw " << cy * 57.29578f << " pitch " << cp * 57.29578f;
    if (s.havePeer) o << " | other player " << s.peer[0] << " " << s.peer[1] << " " << s.peer[2]; o << "\n";
    if (!hero || count <= 0) return o.str();
    std::vector<NpcInfo> l; NpcSyncList(l); auto dist = [&](const NpcInfo& n) { const float a = n.m[12] - h.Trans.x, b = n.m[13] - h.Trans.y, c = n.m[14] - h.Trans.z; return sqrtf(a * a + b * b + c * c); };
    std::sort(l.begin(), l.end(), [&](const NpcInfo& a, const NpcInfo& b) { return dist(a) < dist(b); }); int n = 0;
    o << l.size() << " NPCs known\n";
    for (const NpcInfo& i : l) {
        if (dist(i) > radius || n >= count) break; char k[24]; sprintf_s(k, "%016llx", (unsigned long long)i.key);
        if (!find.empty() && !std::strstr(i.name, find.c_str()) && find != k) continue; ++n;
        o << k << " " << dist(i) << "m (" << i.m[12] << " " << i.m[13] << " " << i.m[14] << ") yaw " << Yaw(i.m) * 57.29578f << " state " << (int)i.state << " ai " << (int)i.mode << (i.shown ? " shown" : "") << (i.guard ? " guard" : "") << " tension " << i.tension << " '" << i.name << "'\n";
    }
    return o.str();
}
void Signal(ZEntityRef e, uint32_t pin) { e.SignalInputPin(pin, ZObjectRef()); }
int PinSeh(const ZEntityRef* root, uint64_t id, uint32_t pin) {
    __try {
        auto* f = root->GetBlueprintFactory(); const int i = f ? f->GetSubEntityIndex(id) : -1; if (i < 0) return 0; ZEntityType** e = f->GetSubEntity(root->m_pObj, i); if (!e) return 0;
        Signal(ZEntityRef(e), pin); return 1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
std::string Pin(uint64_t id, const std::string& name) {
    uint32_t pin = 0xffffffffu; for (const char ch : name) { pin ^= (uint8_t)ch; for (int k = 0; k < 8; ++k) pin = (pin >> 1) ^ (0xedb88320u & (0u - (pin & 1))); } pin = ~pin;
    auto* ctx = Globals::Hitman5Module ? Globals::Hitman5Module->m_pEntitySceneContext : nullptr; if (!ctx) return "no level"; int hit = 0, bad = 0;
    for (const auto& b : ctx->m_aLoadedBricks) if (b.m_EntityRef) { const int r = PinSeh(&b.m_EntityRef, id, pin); if (r > 0) ++hit; else if (r < 0) ++bad; }
    return hit ? "ok" : bad ? "FAULT" : "not in this level";
}
std::string Do(const std::string& cmd, const TestState& s) {
    std::istringstream in(cmd); std::string c; in >> c; const uint64_t ms = GetTickCount64();
    if (c == "aim") { std::string k; int t = 4000; float below = 0.08f; in >> k >> t >> below; g_Goal = {}; g_Goal.look = true; g_Goal.aim = strtoull(k.c_str(), nullptr, 16); g_Goal.below = below; g_Goal.until = ms + t; return g_Goal.aim ? "ok" : "aim <name-key> [ms] [m below the top of the head]"; }
    if (c == "mdown") c = "down m"; if (c == "mup") c = "up m";
    if (c == "key" || c == "down" || c == "up" || c == "mb" || c == "down m" || c == "up m") {
        std::string k; int hold = 80; in >> k >> hold; const bool mb = c == "mb" || c.size() > 4 || c == "up m"; c = c.substr(0, c.find(' ')); const int code = mb ? (k == "left" ? 0 : k == "right" ? 1 : k == "middle" ? 2 : -1) : KeyCode(k); if (code < 0) return "unknown key " + k;
        g_Cursor = std::max(g_Cursor, ms);
        if (c != "up") Press((uint8_t)code, true, mb, g_Cursor);
        if (c == "key" || c == "mb") { g_Cursor += std::max(hold, 20); Press((uint8_t)code, false, mb, g_Cursor); g_Cursor += 60; } else if (c == "up") Press((uint8_t)code, false, mb, g_Cursor);
        return "ok";
    }
    if (c == "wait") { int n = 0; in >> n; g_Cursor = std::max(g_Cursor, ms) + n; return "ok"; }
    if (c == "mouse") { float x = 0, y = 0; int t = 100; in >> x >> y >> t; std::lock_guard<std::mutex> l(g_Mu); g_MoveUntil = ms + t; const float f = std::max(1.f, t / 2.2f); g_MoveX = x / f; g_MoveY = y / f; return "ok"; }
    if (c == "state") { int n = 0; float r = 40; std::string f; in >> n >> r; std::getline(in, f); f.erase(0, f.find_first_not_of(' ') == std::string::npos ? f.size() : f.find_first_not_of(' ')); return State(s, n, r, f); }
    if (c == "tp") { float p[3], y; if (!(in >> p[0] >> p[1] >> p[2])) return "tp x y z [yaw]"; const bool hy = (bool)(in >> y); y *= 0.01745329f; return MoveHero(p, hy ? &y : nullptr) ? "ok" : "failed"; }
    if (c == "look") { float y = 0, p = -8; in >> y >> p; g_Goal = {}; g_Goal.look = true; g_Goal.yaw = y * 0.01745329f; g_Goal.pitch = p * 0.01745329f; g_Goal.until = ms + 6000; return "ok"; }
    if (c == "lookat") {
        float x, y, z; SMatrix h; if (!(in >> x >> y >> z) || !Hero(h)) return "failed"; const float dx = x - h.Trans.x, dy = y - h.Trans.y;
        g_Goal = {}; g_Goal.look = true; g_Goal.yaw = atan2f(dy, dx); g_Goal.pitch = atan2f(z - h.Trans.z - 1.6f, sqrtf(dx * dx + dy * dy)); g_Goal.until = ms + 6000; return "ok";
    }
    if (c == "goto") { float x, y, st = 0.6f; int run = 0, t = 15000; if (!(in >> x >> y)) return "goto x y [stop] [run] [ms]"; in >> st >> run >> t; g_Goal = {}; g_Goal.walk = true; g_Goal.x = x; g_Goal.y = y; g_Goal.stop = st; g_Goal.run = run != 0; g_Goal.until = ms + t; return "ok"; }
    if (c == "track") {
        std::string w; int hz = 30; float r = 60; in >> w >> hz >> r; if (g_Track) { fclose(g_Track); g_Track = nullptr; FileLog("[GL-TEST] recording closed: %u rows", g_Rows); }
        if (w != "start") return "stopped, " + std::to_string(g_Rows) + " rows";
        char p[MAX_PATH]; GetModuleFileNameA(nullptr, p, MAX_PATH); std::string f(p); f = f.substr(0, f.find_last_of("\\/")) + "\\mods\\GlacierLink_track_" + std::to_string(GetCurrentProcessId()) + ".bin";
        if (fopen_s(&g_Track, f.c_str(), "wb") || !g_Track) return "cannot write " + f; setvbuf(g_Track, nullptr, _IOFBF, 1 << 20); g_Rows = 0; g_Named.clear(); g_TrackEvery = 1000 / std::clamp(hz, 1, 200); g_TrackR = r; FileLog("[GL-TEST] recording to %s", f.c_str()); return f;
    }
    if (c == "voice") { std::string k; in >> k; return NpcVoiceShow(k.empty() ? 0 : strtoull(k.c_str(), nullptr, 16)); }
    if (c == "pose") { std::string k; in >> k; const uint64_t key = k.empty() ? 0 : strtoull(k.c_str(), nullptr, 16); return NpcPoseTell(key) + NpcSyncTell(key); }
    if (c == "who") { std::string k; in >> k; g_Who = k.empty() ? 1 : strtoull(k.c_str(), nullptr, 16); return g_Who == 1 ? "waiting for somebody who stands in the wrong place" : "ok"; }
    if (c == "give") { std::string id; in >> id; return id.size() == 36 ? GiveItem(id) : "give <repository id>"; }
    if (c == "event") { std::string n, v; in >> n; std::getline(in, v); v.erase(0, v.find_first_not_of(' ') == std::string::npos ? v.size() : v.find_first_not_of(' ')); return n.empty() ? "event <name> [value as JSON]" : Events().Report(n, v); }
    if (c == "pin") { std::string k, n; in >> k >> n; return n.empty() ? "pin <entity id> <input>" : Pin(strtoull(k.c_str(), nullptr, 16), n); }
    if (c == "code") { std::string k; in >> k; std::lock_guard<std::mutex> l(g_Mu); g_Code = k; return k.size() == 6 ? "ok" : "code ABCDEF"; }
    if (c == "stop") { { std::lock_guard<std::mutex> l(g_Mu); g_Ev.clear(); g_MoveUntil = 0; g_Dx = g_Dy = 0; } g_Cursor = 0; g_Goal = {}; g_W = true; g_Shift = true; Walk(false); return "ok"; }
    return "unknown command " + c;
}
}
DWORD WINAPI Mute(void*) {
    CoInitializeEx(nullptr, COINIT_MULTITHREADED); bool said = false;
    for (int i = 0; i < 600; ++i, Sleep(i < 200 ? 50 : 1000)) {
        IMMDeviceEnumerator* all = nullptr; IMMDevice* dev = nullptr; IAudioSessionManager* man = nullptr; ISimpleAudioVolume* vol = nullptr;
        if (SUCCEEDED(CoCreateInstance(__uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL, IID_PPV_ARGS(&all))) && SUCCEEDED(all->GetDefaultAudioEndpoint(eRender, eConsole, &dev)) &&
            SUCCEEDED(dev->Activate(__uuidof(IAudioSessionManager), CLSCTX_ALL, nullptr, (void**)&man)) && SUCCEEDED(man->GetSimpleAudioVolume(nullptr, FALSE, &vol)) && SUCCEEDED(vol->SetMute(TRUE, nullptr)) && !said) { said = true; FileLog("[GL-TEST] sound of this copy is off"); }
        if (vol) vol->Release(); if (man) man->Release(); if (dev) dev->Release(); if (all) all->Release();
    }
    CoUninitialize(); return 0;
}
bool TestDriveOn() { return g_On; }
std::string TestDriveCode() { std::lock_guard<std::mutex> l(g_Mu); std::string c; c.swap(g_Code); return c; }
namespace {
using OwnerFn = void(*)(uint8_t*, uint64_t*); OwnerFn o_Owner = nullptr; const uint32_t kOwner = 0x6f9620_rva; std::atomic<int> g_Drops{ 0 };
uint64_t OwnerNow(const uint8_t* item) { __try { return *(const uint64_t*)(item + 0x338); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
uint32_t KindOf(const uint8_t* item) { __try { return *(const uint32_t*)(*(uint8_t* const*)(item - 0x20 + 0x98) + 8); } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; } }
void H_Owner(uint8_t* item, uint64_t* ref) {
    if (ref && !*ref && OwnerNow(item) && g_Drops++ < 60) {
        void* fr[26]; const USHORT n = RtlCaptureStackBackTrace(1, 26, fr, nullptr); const uint64_t base = (uint64_t)GetModuleHandleA(nullptr); char s[400]; size_t k = 0; s[0] = 0;
        for (USHORT i = 0; i < n && k + 12 < sizeof s; ++i) if ((uint64_t)fr[i] > base && (uint64_t)fr[i] < base + 0x2000000) k += snprintf(s + k, sizeof s - k, " %llX", (unsigned long long)((uint64_t)fr[i] - base));
        FileLog("[GL-TEST] item %p kind %08x has no owner any more, called from%s", item, KindOf(item), s);
    }
    o_Owner(item, ref);
}
}
bool TestDriveInstall(int instance) {
    g_Copy = GetEnvironmentVariableA("GLACIERLINK_TEST_COPY", nullptr, 0) != 0; if (g_Copy) CloseHandle(CreateThread(nullptr, 0, &Mute, nullptr, 0, nullptr));
    for (void*& f : g_FakeVt) f = (void*)&FakeOk; g_FakeVt[10] = (void*)&FakeData;
    const bool k = Patch(kKbVt, kKbRead, (void*)&H_Kb, o_Kb), m = Patch(kMouseVt, kMouseRead, (void*)&H_Mouse, o_Mouse);
    WSADATA w; WSAStartup(MAKEWORD(2, 2), &w); g_Sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP); sockaddr_in a{}; a.sin_family = AF_INET; a.sin_port = htons((u_short)(27960 + instance)); a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    const bool b = g_Sock != INVALID_SOCKET && !bind(g_Sock, (sockaddr*)&a, sizeof a); u_long nb = 1; if (b) ioctlsocket(g_Sock, FIONBIO, &nb);
    g_On = b; FileLog("[GL-TEST] test drive on 127.0.0.1:%d: port %s, keyboard %s, mouse %s", 27960 + instance, b ? "open" : "FAILED", k ? "ready" : "MISMATCH", m ? "ready" : "MISMATCH"); return g_On;
}
void TestDriveTick(const TestState& s) {
    if (!g_On) return;
    static bool drops = false; if (g_Copy && !drops) {
        drops = true; static const unsigned char w[] = { 0x4c,0x8b,0xdc,0x55,0x56,0x41,0x56,0x48,0x83,0xec,0x40,0x48,0x8b,0x81,0x38,0x03,0x00,0x00 };
        FileLog("[GL-TEST] every dropped item is traced: %s", HookPrologue(kOwner, w, sizeof w, (void*)&H_Owner, (void**)&o_Owner) ? "ready" : "FAILED");
    }
    static bool kinds = false; if (g_Copy && !kinds) { kinds = true; FileLog("[GL-TEST] test copy: input from tools/drive.py only, also in the background: %s", PatchKind() ? "ready" : "FAILED"); }
    char buf[2048]; sockaddr_in from; int fl = sizeof from;
    for (int i = 0; i < 16; ++i) {
        const int n = recvfrom(g_Sock, buf, sizeof buf - 1, 0, (sockaddr*)&from, &fl); if (n <= 0) break; buf[n] = 0;
        std::istringstream all(buf); std::string one, reply; while (std::getline(all, one, ';')) { const size_t p = one.find_first_not_of(" \r\n"); if (p == std::string::npos) continue; one.erase(0, p); reply += Do(one, s) + "\n"; if (one.rfind("state", 0)) FileLog("[GL-TEST] %s", one.c_str()); }
        if (reply.size() > 60000) reply.resize(60000); sendto(g_Sock, reply.data(), (int)reply.size(), 0, (sockaddr*)&from, fl); fl = sizeof from;
    }
    if (const void* at = nullptr; g_Who) if (const uint64_t k = NpcSyncWrong(g_Who == 1 ? 0 : g_Who, at)) { char b[80]; const float* f = (const float*)at; snprintf(b, sizeof b, "place of %016llx (%.2f %.2f %.2f)", (unsigned long long)k, f[0], f[1], f[2]); if (WhoWrites(at, 300, b)) { FileLog("[GL-WHO] %s", NpcSyncTell(k).c_str()); if (g_Who != 1 || ++g_WhoN >= 6) { g_Who = 0; g_WhoN = 0; } } }
    Steer(); Record(s);
}
}
