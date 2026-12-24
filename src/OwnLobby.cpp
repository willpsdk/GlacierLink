#include "OwnLobby.h"
#include "FileLog.h"
#include "GameAddress.h"
#include "LobbySteps.h"
#include "LocalSteamShim.h"
#include <winsock2.h>
#include <Windows.h>
#include <Glacier/ZString.h>
#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <new>
#include <string>
#include <vector>

namespace GL::LocalGhost { std::string OptPublic(const char* c, const char* e, const char* d); }

namespace GL::OwnLobby {
namespace {
namespace Port = GL::LocalGhost::Port;
using namespace GL::LobbySteps;

constexpr uint32_t kPlainTable = 0x1f413d8, kIdleTable = 0x1f41498, kConnectedTable = 0x1f44590, kLocalTable = 0x1f42520, kCreateTable = 0x1f42720, kJoinTable = 0x1f425b0, kTunnelMain = 0x1f44268, kTunnelPlugin = 0x1f442d8;
constexpr uint32_t kLocalMake = 0x1012060, kStateMemory = 0x1545530;
constexpr uint32_t kMemberTell = 0xda7a0, kMemberDestroy = 0xa5eff0, kMemory = 0x39050, kFire = 0x4f0d0, kListen = 0x6ad90, kUnlisten = 0x5fa40;
constexpr uint32_t kComponent = 0x31a1410;
constexpr int kSlots = 17;
constexpr uint16_t kTunnelPort = 30000;


struct Member { uint64_t id; ZString idText, name, status, address; int32_t state; uint8_t ready, mark; };
static_assert(sizeof(ZString) == 0x10 && sizeof(Member) == 0x50 && offsetof(Member, name) == 0x18 && offsetof(Member, address) == 0x38 && offsetof(Member, state) == 0x48 && offsetof(Member, mark) == 0x4d);
struct Listener { void* fn; uint64_t a, b; void* object; };

bool g_On = false;
uint8_t* g_Base = nullptr;
MakeFn g_LocalMake;
void* g_CreateSteps[kSlots + 1];
void* g_JoinSteps[kSlots + 1];
void* g_ConnectingSteps[kSlots + 1];
void (*g_MemberTell)(void*, Member*);
void (*g_MemberDestroy)(Member*);
void* (*g_Memory)();
void (*g_Fire)(void*);
void (*g_Listen)(void*, Listener*);
void (*g_Unlisten)(void*, Listener*);
void** g_Component = nullptr;

struct { uint8_t* state = nullptr; uint64_t lobby = 0; bool pending = false, ready = false; } g_Create;
struct { uint8_t* state = nullptr; uint64_t lobby = 0; bool joined = false; } g_Join;
struct { uint8_t* state = nullptr; uint32_t seen = 0; bool told = false; } g_Conn;

uint8_t* Context(uint8_t* state) { return *(uint8_t**)(state + 0x20); }
ZString& Text(uint8_t* at) { return *reinterpret_cast<ZString*>(at); }
ZString Made(const std::string& s) { return ZString::AllocateFromCStr(s.c_str(), (uint32_t)s.size()); }
uint64_t LobbyOf(uint8_t* ctx) { const ZString& t = Text(ctx + 0x58); return t.size() ? _strtoui64(t.c_str(), nullptr, 10) : 0; }
int Request(uint8_t* ctx) { return *(int*)(ctx + 0x50); }
struct Tunnel { void** main; void** plugin; void* peer; void* tcp; uint8_t rest[0x100]; };
Tunnel g_Tunnel = {};
void* g_MainTable[11];
void* g_PluginTable[18];
bool g_Swapped = false;

uint32_t OwnIp() { return *(const uint32_t*)((const uint8_t*)&g_Tunnel + 0x24); }
std::string AddressText() {
    const uint32_t ip = OwnIp(); char b[40];
    snprintf(b, sizeof b, "%u.%u.%u.%u|%u", ip & 255, ip >> 8 & 255, ip >> 16 & 255, ip >> 24, kTunnelPort);
    return b;
}
void TellVersion(uint64_t lobby, bool owner) {
    static const std::string version = GameVersion((HMODULE)g_Base);
    if (version.empty()) { FileLog("[GL-OWN] the version of the game could not be read"); return; }
    const std::string key = "gamever_" + std::to_string(Port::Me());
    if (owner) Port::SetData(lobby, key.c_str(), version.c_str()); else Port::SetMemberData(lobby, key.c_str(), version.c_str());
    FileLog("[GL-OWN] the lobby knows this game's version, %s", version.c_str());
}
struct Partner { uint64_t id = 0; uint32_t ip = 0; uint16_t port = 0; };
Partner Other() {
    Partner p; p.id = Port::Partner(); if (!p.id) return p;
    const std::string text = Port::MemberData(Port::Current(), p.id, "address");
    unsigned a, b, c, d, port;
    if (sscanf_s(text.c_str(), "%u.%u.%u.%u|%u", &a, &b, &c, &d, &port) != 5 || a > 255 || b > 255 || c > 255 || d > 255 || port > 65535) return Partner{};
    p.ip = a | b << 8 | c << 16 | d << 24; p.port = (uint16_t)port; return p;
}

void* TunnelGone(void* self, unsigned) { return self; }
int TunnelSend(Tunnel*, const char* data, int length, const uint8_t* to) {
    const uint32_t ip = *(const uint32_t*)(to + 4); const uint16_t port = ntohs(*(const uint16_t*)(to + 2));
    const Partner p = Other();
    if (p.id && p.ip == ip && p.port == port) { Port::Send(p.id, data, (uint32_t)length); return length; }
    return (ip & 255) == 127 ? -1 : length;
}
int TunnelReceive(Tunnel*, char* into, uint8_t* from, bool) {
    const Partner p = Other(); if (!p.id || !Port::Waiting()) return 0;
    uint64_t sender = 0; const uint32_t n = Port::Read(into, 1200, &sender); if (!n || sender != p.id) return 0;
    memset(from, 0, 0x14);
    *(uint16_t*)from = 2; *(uint16_t*)(from + 2) = htons(p.port); *(uint32_t*)(from + 4) = p.ip;
    *(uint16_t*)(from + 0x10) = p.port; *(uint16_t*)(from + 0x12) = 0xffff;
    return (int)n;
}
bool TunnelSame(const Tunnel* self, const uint8_t* other) {
    const uint8_t* own = (const uint8_t*)self;
    return *(const uint16_t*)(other + 2) == *(const uint16_t*)(own + 0x22) && *(const uint16_t*)(own + 0x20) == 2 && *(const uint32_t*)(other + 4) == *(const uint32_t*)(own + 0x24);
}
void TunnelKeep(Tunnel* self, void* value) { *(void**)((uint8_t*)self + 0x88) = value; }
void TunnelNothing(void*) {}
uint64_t TunnelId(void*) { return Port::Me(); }
const char* TunnelName(void*) { static std::string name; name = Port::Name(Port::Me()); return name.c_str(); }

void SwapTunnel() {
    if (g_Swapped) return;
    uint8_t* component = (uint8_t*)*g_Component; if (!component) return;
    void* old = *(void**)(component + 0x30); void* peer = *(void**)(component + 8);
    if (!peer || *(component + 0x11) != 0 || old == &g_Tunnel) return;
    uint8_t* own = (uint8_t*)&g_Tunnel;
    alignas(16) uint64_t guid[2] = {};
    ((uint64_t* (*)(void*, uint64_t*))(*(void***)peer)[50])(peer, guid);
    *(uint16_t*)(own + 0x20) = 2; *(uint16_t*)(own + 0x22) = htons(kTunnelPort); *(uint32_t*)(own + 0x24) = (uint32_t)guid[0];
    *(uint16_t*)(own + 0x30) = kTunnelPort; *(uint16_t*)(own + 0x32) = 0xffff;
    if (old) ((void* (*)(void*, unsigned))(*(void***)old)[0])(old, 0);
    *(void**)(component + 0x30) = &g_Tunnel;
    g_Swapped = true;
    FileLog("[GL-OWN] the game's network tunnel is now the mod's own one");
}

Member* Find(uint8_t* ctx, uint64_t id) {
    for (uint8_t* node = *(uint8_t**)(ctx + 0xb0); node != ctx + 0xb0; node = *(uint8_t**)node) {
        Member* m = (Member*)(node + 0x10); if (m->id == id && !m->idText.size()) return m;
    }
    return nullptr;
}
Member* Add(uint8_t* ctx, uint64_t id) {
    void* heap = *(void**)((uint8_t*)g_Memory() + 0x10); uint16_t tag = 0;
    uint8_t* node = (uint8_t*)((void* (*)(void*, size_t, uint16_t*, uint32_t))(*(void***)heap)[7])(heap, 0x10 + sizeof(Member), &tag, 0);
    if (!node) return nullptr;
    Member* m = new (node + 0x10) Member{}; m->id = id; m->state = 2;
    CRITICAL_SECTION* guard = (CRITICAL_SECTION*)(ctx + 0x20); EnterCriticalSection(guard);
    uint8_t* last = *(uint8_t**)(ctx + 0xb8);
    *(uint8_t**)node = ctx + 0xb0; *(uint8_t**)(node + 8) = last; *(uint8_t**)last = node; *(uint8_t**)(ctx + 0xb8) = node; ++*(int*)(ctx + 0xa8);
    g_MemberTell(ctx + 0xf0, m);
    LeaveCriticalSection(guard);
    return m;
}
void Remove(uint8_t* ctx, bool all) {
    for (uint8_t* node = *(uint8_t**)(ctx + 0xb0); node != ctx + 0xb0;) {
        uint8_t* next = *(uint8_t**)node; Member* m = (Member*)(node + 0x10);
        if (all || m->mark) {
            g_MemberTell(ctx + 0x110, m);
            next = *(uint8_t**)node; uint8_t* before = *(uint8_t**)(node + 8);
            *(uint8_t**)before = next; *(uint8_t**)(next + 8) = before;
            g_MemberDestroy(m);
            void* heap = *(void**)((uint8_t*)g_Memory() + 0x10);
            ((void (*)(void*, void*))(*(void***)heap)[9])(heap, node);
            --*(int*)(ctx + 0xa8);
        }
        node = next;
    }
}
void Set(ZString& field, const std::string& value) {
    if (!value.empty() && (field.size() != value.size() || memcmp(field.c_str(), value.data(), value.size()))) field = Made(value);
}
void Refresh(uint8_t* state) {
    uint8_t* ctx = Context(state); const uint64_t lobby = LobbyOf(ctx); if (!lobby) return;
    *(int*)(ctx + 8) = 1;
    for (uint8_t* node = *(uint8_t**)(ctx + 0xb0); node != ctx + 0xb0; node = *(uint8_t**)node) ((Member*)(node + 0x10))->mark = 1;
    const uint64_t me = Port::Me(); const std::vector<uint64_t> members = Port::Members(lobby);
    for (const uint64_t id : members) {
        if (id == me) { *(uint64_t*)(ctx + 0xc0) = id; Text(ctx + 0xc8) = ZString(); }
        Member* m = Find(ctx, id);
        if (!m) m = Add(ctx, id);
        if (!m) continue;
        m->mark = 0;
        Set(m->name, Port::Name(id));
        Set(m->address, Port::MemberData(lobby, id, "address"));
    }
    Remove(ctx, false);
    g_Fire(ctx + 0x130);
}

void OnSetData(uint8_t* state, const ZString* key, const ZString* value) { Port::SetData(LobbyOf(Context(state)), key->c_str(), value->c_str()); }
void OnGetData(uint8_t* state, const ZString* key, ZString* out) { *out = Made(Port::Data(LobbyOf(Context(state)), key->c_str())); }
void OnSetMemberData(uint8_t* state, const ZString* key, uint64_t user, const ZString* value) {
    const uint64_t lobby = LobbyOf(Context(state));
    if (Port::Owner(lobby) == user) Port::SetData(lobby, key->c_str(), value->c_str()); else Port::SetMemberData(lobby, key->c_str(), value->c_str());
}
void OnGetMemberData(uint8_t* state, const ZString* key, uint64_t user, ZString* out) {
    const uint64_t lobby = LobbyOf(Context(state));
    *out = Made(Port::Owner(lobby) == user ? Port::Data(lobby, key->c_str()) : Port::MemberData(lobby, user, key->c_str()));
}
void Listen(uint8_t* state, void (*with)(void*, Listener*)) {
    uint8_t* ctx = Context(state);
    const struct { uint32_t event; void* fn; } all[] = { { 0x150, (void*)&OnSetData }, { 0x170, (void*)&OnGetData }, { 0x190, (void*)&OnSetMemberData }, { 0x1b0, (void*)&OnGetMemberData } };
    for (const auto& one : all) { Listener l{ one.fn, 0, 0, state }; with(ctx + one.event, &l); }
}

void CreateEnter(uint8_t* state) {
    uint8_t* ctx = Context(state);
    Port::Create(*(int*)(ctx + 0xe8));
    g_Create = { state, Port::Current(), true, false };
    FileLog("[GL-OWN] a lobby is being created");
}
void CreateExit(uint8_t* state) {
    const uint64_t lobby = g_Create.lobby ? g_Create.lobby : LobbyOf(Context(state));
    if (lobby) Port::Leave(lobby);
    g_Create = {};
    FileLog("[GL-OWN] the created lobby is left");
}
void CreateDone(uint8_t* ctx) {
    const uint64_t lobby = Port::Current(); if (!lobby) return;
    Text(ctx + 0x58) = Made(std::to_string(lobby));
    Text(ctx + 0x98) = Made(Port::Data(lobby, "name"));
    const std::string address = AddressText();
    Port::SetMemberData(lobby, "address", address.c_str());
    Port::SetData(lobby, "HostAddress", address.c_str());
    TellVersion(lobby, true);
    Port::SetLimit(lobby, *(int*)(ctx + 0xe8));
    g_Create.pending = false; g_Create.ready = true;
    FileLog("[GL-OWN] the lobby is open");
}
uint64_t* CreateNext(uint8_t* state, uint64_t* out) {
    uint8_t* ctx = Context(state); const int request = Request(ctx);
    if (request == 1) return ToIdle(state, out);
    if (request == 4) return ToJoin(state, out);
    if (HasChild(state)) return Stay(out);
    if (g_Create.pending) { if (g_Swapped) CreateDone(ctx); return Stay(out); }
    if (g_Create.ready && Text(ctx + 0x58).size()) return ToConnecting(state, out);
    return Stay(out);
}

void JoinEnter(uint8_t* state) {
    const uint64_t lobby = LobbyOf(Context(state));
    g_Join = { state, lobby, false };
    if (Port::Ours(lobby)) Port::Join(lobby);
    FileLog("[GL-OWN] joining a lobby%s", Port::Ours(lobby) ? "" : ": the number the game got is none of the mod's lobbies");
}
void JoinExit(uint8_t* state) {
    const uint64_t lobby = g_Join.lobby ? g_Join.lobby : LobbyOf(Context(state));
    if (lobby) Port::Leave(lobby);
    g_Join = {};
    FileLog("[GL-OWN] the joined lobby is left");
}
uint64_t* JoinNext(uint8_t* state, uint64_t* out) {
    uint8_t* ctx = Context(state); const int request = Request(ctx);
    if (request == 1) return ToIdle(state, out);
    if (request == 2) return ToCreate(state, out);
    if (HasChild(state)) return Stay(out);
    if (!g_Join.joined && g_Join.lobby && g_Swapped && Port::Current() == g_Join.lobby) {
        const std::string address = AddressText();
        Port::SetMemberData(g_Join.lobby, "address", address.c_str());
        TellVersion(g_Join.lobby, false);
        g_Join.joined = true;
        FileLog("[GL-OWN] the lobby is joined");
    }
    return g_Join.joined ? ToConnecting(state, out) : Stay(out);
}

void ConnectEnter(uint8_t* state) {
    g_Conn = { state, Port::Revision(), false };
    Listen(state, g_Listen);
    Refresh(state);
}
void ConnectExit(uint8_t* state) {
    Listen(state, g_Unlisten);
    Remove(Context(state), true);
    g_Conn = {};
}

uint64_t* ConnectNext(uint8_t* state, uint64_t* out) {
    if (HasChild(state)) return Stay(out);
    uint8_t* ctx = Context(state); const uint64_t lobby = LobbyOf(ctx);
    if (Request(ctx) == 4 && (Port::Members(lobby).size() < 2 || *(int*)(ctx + 0xa8) < 2 || Port::Data(lobby, "HostAddress").empty())) {
        if (!g_Conn.told) { g_Conn.told = true; FileLog("[GL-OWN] waiting for the host's address"); }
        return Stay(out);
    }
    FileLog("[GL-OWN] the lobby is ready, %d in it", *(int*)(ctx + 0xa8));
    return ToConnected(state, out);
}
uint64_t* IdleNext(uint8_t* state, uint64_t* out) {
    switch (Request(Context(state))) {
    case 2: return ToCreate(state, out);
    case 3: return Beside(state, out, g_LocalMake, kLocalId);
    case 4: return ToJoin(state, out);
    }
    return Stay(out);
}
int CreateId() { return (int)kCreateId; }
int JoinId() { return (int)kJoinId; }
int ConnectingId() { return (int)kConnectingId; }

bool Put(void** slot, void* value) {
    DWORD old; if (!VirtualProtect(slot, 8, PAGE_READWRITE, &old)) return false;
    InterlockedExchangePointer(slot, value); VirtualProtect(slot, 8, old, &old); return true;
}
bool IsState(void** table, uint32_t id) {
    const uint8_t* code = (const uint8_t*)table[14]; return code && code[0] == 0xb8 && !memcmp(code + 1, &id, 4);
}
bool Locate() {
    bool all = true;
    const auto at = [&](uint32_t place) -> uint8_t* { const uint32_t rva = GL::Address::Place(place); if (!rva) { all = false; FileLog("[GL-OWN] place 0x%x was not found in this build", place); } return g_Base + rva; };
    const uint8_t* local = at(kLocalMake); g_LocalMake = (MakeFn)local;
    g_MemberTell = (void (*)(void*, Member*))at(kMemberTell); g_MemberDestroy = (void (*)(Member*))at(kMemberDestroy);
    g_Memory = (void* (*)())at(kMemory); g_Fire = (void (*)(void*))at(kFire);
    g_Listen = (void (*)(void*, Listener*))at(kListen); g_Unlisten = (void (*)(void*, Listener*))at(kUnlisten);
    g_Component = (void**)at(kComponent);
    void** create = (void**)at(kCreateTable); void** join = (void**)at(kJoinTable); void** base = (void**)at(kPlainTable);
    void** localTable = (void**)at(kLocalTable); g_Kit.idle = (void**)at(kIdleTable); g_Kit.connected = (void**)at(kConnectedTable);
    void** main = (void**)at(kTunnelMain); void** plugin = (void**)at(kTunnelPlugin);
    if (!all) return false;
    if (!IsState(base, kPlainId) || !IsState(g_Kit.idle, kIdleId) || !IsState(localTable, kLocalId) || !IsState(g_Kit.connected, kConnectedId) || !IsState(create, kCreateId) || !IsState(join, kJoinId)) { FileLog("[GL-OWN] the lobby steps look different in this build"); return false; }
    g_Kit.memory = MemoryOf(local);
    if (!g_Kit.memory) { FileLog("[GL-OWN] the memory for the lobby steps was not found"); return false; }
    const uint32_t memory = GL::Address::Place(kStateMemory);
    if (memory && g_Base + memory != (const uint8_t*)g_Kit.memory) { FileLog("[GL-OWN] the memory for the lobby steps is not clear"); return false; }
    const auto steps = [&](void** own, void** name, void* enter, void* exit, void* next, void* id) {
        own[0] = base[-1]; memcpy(own + 1, base, kSlots * sizeof(void*)); own[1 + 5] = enter; own[1 + 6] = exit; own[1 + 10] = next; own[1 + 14] = id; own[1 + 16] = name[16];
    };
    steps(g_CreateSteps, create, (void*)&CreateEnter, (void*)&CreateExit, (void*)&CreateNext, (void*)&CreateId);
    steps(g_JoinSteps, join, (void*)&JoinEnter, (void*)&JoinExit, (void*)&JoinNext, (void*)&JoinId);
    g_Kit.create = g_CreateSteps + 1; g_Kit.join = g_JoinSteps + 1; g_Kit.connecting = g_ConnectingSteps + 1;
    steps(g_ConnectingSteps, base, (void*)&ConnectEnter, (void*)&ConnectExit, (void*)&ConnectNext, (void*)&ConnectingId);
    g_MainTable[0] = main[-1];
    void* own[10] = { (void*)&TunnelGone, (void*)&TunnelSend, (void*)&TunnelReceive, (void*)&TunnelSame, (void*)&TunnelKeep, (void*)&TunnelNothing, (void*)&TunnelNothing, (void*)&TunnelNothing, (void*)&TunnelId, (void*)&TunnelName };
    memcpy(g_MainTable + 1, own, sizeof own);
    g_PluginTable[0] = plugin[-1]; memcpy(g_PluginTable + 1, plugin, 17 * sizeof(void*)); g_PluginTable[1] = (void*)&TunnelGone;
    g_Tunnel.main = g_MainTable + 1; g_Tunnel.plugin = g_PluginTable + 1;
    const bool put = Put(g_Kit.idle + 10, (void*)&IdleNext);
    if (!put) FileLog("[GL-OWN] the lobby steps could not be replaced");
    return put;
}
}

bool On() { return g_On; }

void Install() {
    if (g_On || !GL::LocalGhost::LocalSteamId()) return;
    if (GetModuleHandleA("steam_api64.dll") && GL::LocalGhost::OptPublic("-glownlobby", "GLACIERLINK_OWNLOBBY", "0") == "0") return;
    g_Base = (uint8_t*)GetModuleHandleW(nullptr);
    if (!Locate()) { FileLog("[GL-OWN] joining a lobby is not available in this build"); return; }
    const std::string name = NameIn(GetCommandLineW()); if (!name.empty()) Port::SetOwnName(name);
    g_On = true;
    FileLog("[GL-OWN] lobbies and their network run through the mod, without Steam");
}

void Frame() {
    if (!g_On) return;
    Port::Tick();
    SwapTunnel();
    if (g_Conn.state && Port::Revision() != g_Conn.seen) { g_Conn.seen = Port::Revision(); Refresh(g_Conn.state); }
}
}
