#include "ImpactAudio.h"
#include "GameAddress.h"
#include "EnginePatch.h"
#include "FileLog.h"
#include "ImpactAudioLogic.h"
#include "Packet.h"
#include <Windows.h>
#include <cstring>
#include <mutex>
#include <unordered_map>
namespace GL {
namespace {
const unsigned kPlay = 0xe0d5d0_rva, kManager = 0x316b3a0_rva, kDescVt = 0x1dddef0_rva, kSetup = 0x2d5290_rva, kPick = 0x2d54c0_rva, kConfig = 0x2d5500_rva, kSwitch = 0xe82030_rva;
constexpr unsigned char kPlayBytes[15] = { 0x4c,0x89,0x4c,0x24,0x20,0x4c,0x89,0x44,0x24,0x18,0x48,0x89,0x54,0x24,0x10 };
constexpr unsigned char kSwitchBytes[16] = { 0x40,0x53,0x56,0x57,0x48,0x83,0xec,0x20,0x41,0x8b,0xf8,0x8b,0xf2,0x48,0x8b,0xd9 };
constexpr unsigned kDescSize = 0x1b0, kDescSlots = 20;
struct Ref { uint64_t entity; uint8_t* desc; };
using PlayFn = uint64_t (*)(void*, Ref*, Ref*, uint8_t*, uint8_t*); PlayFn g_Play = nullptr;
using SetupFn = void (*)(void*, void*, Ref*, uint8_t*, uint32_t); using SwitchFn = void (*)(void*, uint32_t, uint32_t);
bool g_Ready = false; void* g_Slots[kDescSlots] = {};
struct Listed { NoisyItem it; uint64_t untilMs; };
struct Heard { float pos[3]; uint64_t ms; };
std::mutex g_Mx; std::vector<Listed> g_Items; std::vector<ItemClangPayload> g_Out, g_In; Heard g_Heard[16] = {}; unsigned g_HeardAt = 0;
std::unordered_map<uint64_t, uint32_t> g_Last;
uint32_t g_Seq = 0, g_Tx = 0, g_Rx = 0; thread_local bool t_Ours = false;

uint8_t* Base() { return (uint8_t*)GetModuleHandleA(nullptr); }
struct Contact { void* body[2]; uint64_t ent[2]; ItemClangPayload p; };
bool ReadContact(Ref* self, Ref* other, const uint8_t* num, const uint8_t* rec, Contact& c) {
    __try {
        if (!self->desc || *(uint8_t**)self->desc != Base() + kDescVt) return false;
        c.body[0] = *(void* const*)(rec + 0x20); c.body[1] = *(void* const*)(rec + 0x28);
        c.ent[0] = *(const uint64_t*)(rec + 0x30); c.ent[1] = *(const uint64_t*)(rec + 0x38);
        c.p.Type = (uint8_t)*(const int*)(rec + 0x10); c.p.ClassA = (uint8_t)*(const int*)(rec + 0x14); c.p.ClassB = (uint8_t)*(const int*)(rec + 0x18);
        c.p.Class = (uint8_t)*(const int*)(num + 0x50); c.p.Speed = *(const float*)(num + 0x1c); std::memcpy(c.p.Pos, num + 0x30, 12);
        const Clang::Switch s = Clang::Pick(c.p.Class, (const uint32_t*)(self->desc + 0x158)); c.p.Group = s.group; c.p.State = s.state;
        if (other->desc && *(uint8_t**)other->desc == Base() + kDescVt) { c.p.OtherGroup = *(uint32_t*)(other->desc + 0x190); c.p.OtherState = *(uint32_t*)(other->desc + 0x194); }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
uint64_t PlayHook(void* manager, Ref* self, Ref* other, uint8_t* num, uint8_t* rec) {
    Contact c{}; const bool known = !t_Ours && ReadContact(self, other, num, rec, c);
    const uint64_t r = g_Play(manager, self, other, num, rec);
    if (!known) return r;
    const uint64_t now = GetTickCount64(); std::lock_guard<std::mutex> l(g_Mx);
    for (const Listed& i : g_Items) {
        if (now > i.untilMs) continue;
        bool hit = false;
        for (int k = 0; k < 2; ++k) hit |= (c.body[k] && c.body[k] == i.it.body) || (c.ent[k] && (c.ent[k] == i.it.geom || c.ent[k] == i.it.item));
        if (!hit) continue;
        c.p.Key = i.it.key; if (g_Out.size() < 32 && Clang::Sane(c.p)) g_Out.push_back(c.p);
        return r;
    }
    if (r & 0xff) { Heard& h = g_Heard[g_HeardAt++ % 16]; std::memcpy(h.pos, c.p.Pos, 12); h.ms = now; }
    return r;
}
struct Stand { uint8_t bytes[kDescSize]; uint32_t otherGroup, otherState; };
void StandSetup(Stand* me, void* sound, Ref*, uint8_t* num, uint32_t flags) {
    Ref none{}; ((SetupFn)(Base() + kSetup))(me, sound, &none, num, flags);
    if (me->otherGroup && me->otherState) ((SwitchFn)(Base() + kSwitch))(sound, me->otherGroup, me->otherState);
}
int PlayReceived(const ItemClangPayload& p) {
    alignas(16) Stand s{}; *(void**)s.bytes = g_Slots; std::memcpy(s.bytes + 0x158, &p.Group, 4); std::memcpy(s.bytes + 0x15c, &p.State, 4);
    s.otherGroup = p.OtherGroup; s.otherState = p.OtherState;
    alignas(16) uint8_t rec[0x180] = {}, num[0x60] = {};
    int v = p.Type == 255 ? -1 : p.Type; std::memcpy(rec + 0x10, &v, 4); v = p.ClassA; std::memcpy(rec + 0x14, &v, 4); v = p.ClassB; std::memcpy(rec + 0x18, &v, 4);
    v = p.Class; std::memcpy(num + 0x50, &v, 4); std::memcpy(num + 0x1c, &p.Speed, 4); std::memcpy(num + 0x30, p.Pos, 12); const float one = 1.f; std::memcpy(num + 0x3c, &one, 4);
    Ref self{ 0, (uint8_t*)&s }, other{}; int out = -1;
    t_Ours = true;
    __try { out = (g_Play(Base() + kManager, &self, &other, num, rec) & 0xff) ? 1 : 0; } __except (EXCEPTION_EXECUTE_HANDLER) { out = -1; }
    t_Ours = false; return out;
}
}
bool InstallImpactAudio() {
    static int done = -1; if (done >= 0) return done == 1;
    uint8_t* b = Base(); bool ok = false;
    __try {
        void** vt = (void**)(b + kDescVt);
        ok = vt[5] == b + kSetup && vt[6] == b + kPick && vt[7] == b + kConfig && std::memcmp(b + kSwitch, kSwitchBytes, sizeof kSwitchBytes) == 0;
        if (ok) std::memcpy(g_Slots, vt, sizeof g_Slots);
    } __except (EXCEPTION_EXECUTE_HANDLER) { ok = false; }
    g_Slots[5] = (void*)&StandSetup;
    ok = ok && HookPrologue(kPlay, kPlayBytes, sizeof kPlayBytes, (void*)&PlayHook, (void**)&g_Play);
    FileLog("[GL-CLANG] sound of a thrown item hitting something: %s", ok ? "ready" : "MISMATCH, OFF");
    g_Ready = ok; done = ok; return ok;
}
void ImpactAudioItems(const std::vector<NoisyItem>& now) {
    const uint64_t ms = GetTickCount64(); std::lock_guard<std::mutex> l(g_Mx);
    for (size_t i = 0; i < g_Items.size();) if (ms > g_Items[i].untilMs) { g_Items[i] = g_Items.back(); g_Items.pop_back(); } else ++i;
    for (const NoisyItem& n : now) {
        bool seen = false;
        for (Listed& i : g_Items) if (i.it.key == n.key) { i.it = n; i.untilMs = ms + 1000; seen = true; break; }
        if (!seen && g_Items.size() < 128) g_Items.push_back({ n, ms + 1000 });
    }
}
void ImpactAudioTick(const ItemSendFn& send) {
    std::vector<ItemClangPayload> out, in; { std::lock_guard<std::mutex> l(g_Mx); out.swap(g_Out); in.swap(g_In); }
    for (ItemClangPayload& p : out) {
        p.Seq = ++g_Seq; send(PacketType::ItemClang, &p, sizeof p, true);
        if (++g_Tx <= 24) FileLog("[GL-CLANG] tx item %016llx type %u class %u/%u speed %.2f switch %08X=%08X other %08X=%08X at (%.2f,%.2f,%.2f)", (unsigned long long)p.Key, p.Type, p.ClassA, p.ClassB, p.Speed, p.Group, p.State, p.OtherGroup, p.OtherState, p.Pos[0], p.Pos[1], p.Pos[2]);
    }
    if (!g_Ready) return;
    const uint64_t ms = GetTickCount64();
    for (const ItemClangPayload& p : in) {
        uint32_t& last = g_Last[p.Key]; if ((int32_t)(p.Seq - last) <= 0) continue; last = p.Seq;
        bool heard = false; { std::lock_guard<std::mutex> l(g_Mx); for (const Heard& h : g_Heard) heard |= h.ms && ms - h.ms < 250 && Clang::Near(h.pos, p.Pos); }
        const int r = heard ? 2 : PlayReceived(p);
        if (++g_Rx <= 24 || r < 0) FileLog("[GL-CLANG] rx item %016llx speed %.2f at (%.2f,%.2f,%.2f): %s", (unsigned long long)p.Key, p.Speed, p.Pos[0], p.Pos[1], p.Pos[2], r == 1 ? "played" : r == 2 ? "already heard here" : r == 0 ? "not audible from here" : "FAULT");
        if (r < 0) { g_Ready = false; FileLog("[GL-CLANG] switched off for this session"); break; }
    }
}
void ImpactAudioOnPacket(const uint8_t* body, size_t len) {
    if (len < sizeof(ItemClangPayload)) return; ItemClangPayload p; std::memcpy(&p, body, sizeof p); if (!Clang::Sane(p)) return;
    std::lock_guard<std::mutex> l(g_Mx); if (g_In.size() < 64) g_In.push_back(p);
}
void ImpactAudioClear() { std::lock_guard<std::mutex> l(g_Mx); g_Items.clear(); g_Out.clear(); g_In.clear(); std::memset(g_Heard, 0, sizeof g_Heard); }
}
