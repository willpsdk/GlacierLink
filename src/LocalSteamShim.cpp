#include "GameWire.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <Windows.h>
#include <cstdio>
#include <cstring>
#include <cstdlib>
#include <string>
#include <vector>
#include <map>
#include <deque>
#include <set>
#include <mutex>
#include <atomic>
#include <algorithm>
#include "LocalSteamShim.h"
#include "SecondGame.h"
#include "RestartKeep.h"
#include "FileLog.h"
#include "SaveFolder.h"
#include "GhostTrace.h"
#include "MapSelectData.inc"

namespace GL::LocalGhost {
static constexpr uint64_t kIndividualPrefix = 0x0110000100000000ull;
static constexpr uint32_t kLocalAccountBase = 0x47000000u;
static constexpr uint64_t kLobbyPrefix = 0x0184000000000000ull;
static constexpr uint32_t kLobbyAccountBase = 0x47100000u;
static constexpr int kMaxInstances = 8;

static int g_Instance = 0;
static bool g_ShimOn = true, g_AutoJoin = true;
static uint16_t g_PortBase = 27920;
static char g_Status[256] = "LocalGhost: not installed";

static std::string Opt(const char* cmdKey, const char* envKey, const char* def) {
    const char* cl = GetCommandLineA();
    if (cl) {
        std::string s(cl), k = std::string(" ") + cmdKey + " ";
        size_t p = s.find(k);
        if (p != std::string::npos) {
            p += k.size(); size_t e = s.find(' ', p);
            return s.substr(p, e == std::string::npos ? std::string::npos : e - p);
        }
        k = std::string(" ") + cmdKey + "=";
        p = s.find(k);
        if (p != std::string::npos) {
            p += k.size(); size_t e = s.find(' ', p);
            return s.substr(p, e == std::string::npos ? std::string::npos : e - p);
        }
    }
    char buf[256]; DWORD n = GetEnvironmentVariableA(envKey, buf, sizeof(buf));
    if (n > 0 && n < sizeof(buf)) return buf;
    return def;
}
std::string OptPublic(const char* c, const char* e, const char* d) { return Opt(c, e, d); }

static uint64_t FakeId(int n) { return kIndividualPrefix | (uint64_t)(kLocalAccountBase + (uint32_t)n); }
static int LocalIndexOf(uint64_t id) {
    if ((id >> 32) != (kIndividualPrefix >> 32)) return 0;
    uint32_t a = (uint32_t)id;
    if (a <= kLocalAccountBase || a > kLocalAccountBase + kMaxInstances) return 0;
    return (int)(a - kLocalAccountBase);
}
static uint32_t g_LobbySeq = 0;
static uint64_t LobbyIdFor(int owner) { g_LobbySeq = (g_LobbySeq + 1) & 0xFFFF; if (!g_LobbySeq) g_LobbySeq = 1;
    return kLobbyPrefix | (uint64_t)(kLobbyAccountBase | (g_LobbySeq << 4) | ((uint32_t)owner & 0xF)); }
static int LobbyOwnerIndex(uint64_t lobby) {
    if ((lobby >> 32) != (kLobbyPrefix >> 32)) return 0;
    uint32_t a = (uint32_t)lobby;
    if ((a & 0xFFF00000u) != (kLobbyAccountBase & 0xFFF00000u)) return 0;
    int o = (int)(a & 0xF); return (o >= 1 && o <= kMaxInstances) ? o : 0;
}

int InstanceIndex() { return g_Instance; }
uint64_t LocalSteamId() { return g_ShimOn ? FakeId(g_Instance) : 0; }
const char* StatusLine() { return g_Status; }

static void ResolveInstance() {
    int n = atoi(Opt("-glinstance", "GLACIERLINK_INSTANCE", "0").c_str());
    if (n >= 1 && n <= kMaxInstances) {
        char name[64]; sprintf_s(name, "Local\\GlacierLink_Instance_%d", n);
        CreateMutexA(nullptr, FALSE, name);
        g_Instance = n; return;
    }
    for (int i = 1; i <= kMaxInstances; ++i) {
        char name[64]; sprintf_s(name, "Local\\GlacierLink_Instance_%d", i);
        HANDLE h = CreateMutexA(nullptr, FALSE, name);
        if (h && GetLastError() != ERROR_ALREADY_EXISTS) { g_Instance = i; return; }
        if (h) CloseHandle(h);
    }
    g_Instance = 1;
}

#pragma pack(push, 8)
struct P2PSessionState_t { uint8_t active, connecting, error, relay; int32_t bytesQueued, packetsQueued; uint32_t ip; uint16_t port; };
struct LobbyCreated_t { int32_t result; uint64_t lobby; };
struct LobbyEnter_t { uint64_t lobby; uint32_t perms; bool locked; uint32_t response; };
struct LobbyDataUpdate_t { uint64_t lobby; uint64_t member; uint8_t success; };
struct LobbyChatUpdate_t { uint64_t lobby; uint64_t changed; uint64_t maker; uint32_t state; };
struct LobbyChatMsg_t { uint64_t lobby; uint64_t user; uint8_t type; uint32_t chatId; };
struct LobbyMatchList_t { uint32_t count; };
struct GameLobbyJoinRequested_t { uint64_t lobby; uint64_t friendId; };
struct P2PSessionRequest_t { uint64_t remote; };
#pragma pack(pop)
enum { CB_SteamServersDisconnected = 103, CB_GameLobbyJoinRequested = 333, CB_RichPresenceJoinRequested = 337, CB_LobbyEnter = 504, CB_LobbyDataUpdate = 505, CB_LobbyChatUpdate = 506,
       CB_LobbyChatMsg = 507, CB_LobbyMatchList = 510, CB_LobbyCreated = 513, CB_P2PSessionRequest = 1202 };

static std::recursive_mutex g_M;

struct Pkt { uint64_t from; std::vector<uint8_t> data; };
static std::map<int, std::deque<Pkt>> g_P2P;
static std::set<uint64_t> g_KnownPeers;
struct Lobby {
    uint64_t id = 0, owner = 0; std::vector<uint64_t> members;
    std::map<std::string, std::string> data; std::map<uint64_t, std::map<std::string, std::string>> mdata;
    int limit = 2; bool joinable = true;
};
static Lobby g_Lobby; static bool g_InLobby = false;
static uint32_t g_Revision = 0;
static bool g_GameLeft = false;
static uint64_t g_PendingJoinCall = 0;
struct Chat { uint64_t user; std::vector<uint8_t> data; };
static std::map<int, Chat> g_Chat; static int g_ChatNext = 1;
static std::map<int, std::set<void*>> g_Callbacks;
struct Deferred { int id; std::vector<uint8_t> data; uint64_t call; };
static std::vector<Deferred> g_Deferred;
struct CallRes { int id; std::vector<uint8_t> data; bool done; };
static std::map<uint64_t, CallRes> g_Calls; static uint64_t g_CallNext = 1;
static uint64_t g_AnnouncedLobby = 0, g_AutoJoinedLobby = 0; static ULONGLONG g_LastAnnounce = 0;
static bool g_MMSeeking = false; static ULONGLONG g_LastSceneLoadMs = 0;
static bool g_HsActive = false, g_HsAcked = false;
static ULONGLONG g_HsLastSendMs = 0, g_HsBeginMs = 0;
static StartSceneInfo g_HsInfo{};
static bool g_ForcePending = false;
static StartSceneInfo g_ForceInfo{};
static ULONGLONG g_PeerLoadStartedMs = 0;
static std::string g_LobbyLoadBlob;
static bool g_MissionLoadDone = false;
static void SetSeeking(bool v, const char* why) {
    if (g_MMSeeking == v) return;
    g_MMSeeking = v;
    FileLog("[GL-16C] matchmaking seeking=%d (%s)", (int)v, why ? why : "");
}
static void DropStaleJoinRequests(const char* why) {
    size_t n = 0;
    for (auto it = g_Deferred.begin(); it != g_Deferred.end(); ) {
        if (it->id == CB_GameLobbyJoinRequested) { it = g_Deferred.erase(it); ++n; }
        else ++it;
    }
    if (n) FileLog("[GL-16C] dropped %zu queued GameLobbyJoinRequested (%s)", n, why ? why : "");
}
static bool SeekingForAutoJoin() {
    return g_MMSeeking && (GetTickCount64() - g_LastSceneLoadMs > 2000);
}

template <class T> static std::vector<uint8_t> Bytes(const T& t) { return std::vector<uint8_t>((const uint8_t*)&t, (const uint8_t*)&t + sizeof(T)); }
static std::map<std::string, std::string> g_GameVerSeen; static std::string g_MyGameVer;
static void NoteGameVer(const std::string& k, const std::string& v) {
    if (k.compare(0, 8, "gamever_") || v.empty()) return; auto& o = g_GameVerSeen[k];
    if (o != v) { FileLog("[GL-12D-SHIM] gamever remembered %s=%s", k.c_str(), v.c_str()); o = v; } }
static ULONGLONG g_QWinUntil = 0;
#define QLOG(...) do { if (GetTickCount64() < g_QWinUntil) FileLog(__VA_ARGS__); } while (0)
static bool SelfListed() { const uint64_t me = FakeId(g_Instance); return std::find(g_Lobby.members.begin(), g_Lobby.members.end(), me) != g_Lobby.members.end(); }
static void LogLobbySnap(int id) {
    std::string m, d, md;
    for (auto x : g_Lobby.members) { char t[24]; snprintf(t, sizeof t, "%llx,", (unsigned long long)x); m += t; }
    for (auto& [k, v] : g_Lobby.data) { d += k; d += '='; d += v.substr(0, 40); d += ';'; }
    for (auto x : g_Lobby.members) { auto it = g_Lobby.mdata.find(x); char t[40]; snprintf(t, sizeof t, "[%llx:", (unsigned long long)x); md += t;
        if (it == g_Lobby.mdata.end()) md += "NO-MDATA"; else for (auto& [k, v] : it->second) { md += k; md += '='; md += v.substr(0, 24); md += ';'; } md += ']'; }
    FileLog("[LocalGhost] SNAP cb=%d inLobby=%d lobby=%llu owner=%llx members={%s} data={%s} mdata=%s deferred=%d", id, (int)g_InLobby,
        (unsigned long long)g_Lobby.id, (unsigned long long)g_Lobby.owner, m.c_str(), d.substr(0, 900).c_str(), md.substr(0, 900).c_str(), (int)(g_Deferred.size()));
}
void LocalGhostSnap(const char* why) {
    std::unique_lock<std::recursive_mutex> l(g_M, std::try_to_lock);
    if (!l.owns_lock()) { FileLog("[GL-12D] lobby snapshot (%s) skipped: shim busy", why); return; }
    FileLog("[GL-12D] lobby snapshot (%s): instance=%d inLobby=%d knownPeers=%zu p2pQueued=%zu pendingJoin=%llx", why, g_Instance, (int)g_InLobby, g_KnownPeers.size(),
            g_P2P.count(0) ? g_P2P[0].size() : (size_t)0, (unsigned long long)g_PendingJoinCall);
    LogLobbySnap(0);
}
template <class T> static void Post(int id, const T& t) { if (id >= 504 && id <= 506) LogLobbySnap(id); g_Deferred.push_back({id, Bytes(t), 0}); }
struct SteamAPICallCompleted_t { uint64_t hAsyncCall; int32_t iCallback; uint32_t cubParam; };
static void PostCallCompleted(uint64_t h) {
    auto it = g_Calls.find(h); if (it == g_Calls.end()) return;
    Post(703, SteamAPICallCompleted_t{h, it->second.id, (uint32_t)it->second.data.size()});
    FileLog("[LocalGhost] call %llx (cb %d) completed -> 703", (unsigned long long)h, it->second.id);
}
template <class T> static uint64_t NewCall(int id, const T& t, bool done) {
    uint64_t h = 0xF1A0000000000000ull | g_CallNext++;
    g_Calls[h] = {id, Bytes(t), done}; if (done) PostCallCompleted(h); return h;
}

enum : uint8_t { M_P2P = 1, M_JOIN = 2, M_STATE = 3, M_SETMD = 4, M_CHAT = 5, M_CHATB = 6, M_LEAVE = 7, M_ANNOUNCE = 9, M_LOADING = 10, M_LOAD_ACK = 11, M_LOAD_STARTED = 12 };
static constexpr uint32_t kMagic = 0x314E534C;
#pragma pack(push, 1)
struct Hdr { uint32_t magic; uint8_t type; uint8_t pad[3]; uint64_t from; int32_t channel; };
#pragma pack(pop)

static bool online=false, onlineOwner=false;
static std::atomic<bool> eosActive{false};
bool EosActive(){return eosActive.load();}
static int remoteSlot(){return g_Instance==1?2:1;}
static std::deque<GameWire::Message> outgoing;
static unsigned gamePacketsTx=0,gamePacketsRx=0,gameIdsSwapped=0;
static void LogGamePacket(const char* way,unsigned count,const uint8_t* p,size_t n,int channel){
    if(count>8&&count%500)return;
    char hex[49]{};
    for(size_t i=0;i<n&&i<24;i++)sprintf_s(hex+i*2,3,"%02x",p[i]);
    FileLog("[GL-EOS] game packet %s #%u len=%zu ch=%d ids swapped so far=%u head=%s",way,count,n,channel,gameIdsSwapped,hex);
}
static size_t queuedBytes=0;
static std::string g_OwnName,g_PeerName;
std::string CleanName(const std::string& s){
    std::string out;
    for(size_t i=0;i<s.size();){
        const unsigned char c=(unsigned char)s[i];
        const size_t n=c<0x80?1:(c>=0xC2&&c<0xE0)?2:(c>=0xE0&&c<0xF0)?3:(c>=0xF0&&c<0xF5)?4:0;
        bool good=n&&i+n<=s.size();
        for(size_t k=1;good&&k<n;++k)good=((unsigned char)s[i+k]&0xC0)==0x80;
        if(!good){++i;continue;}
        if(n>1||(c>=0x20&&c!=0x7F&&!strchr("<>&\"\\{}$`",c))){if(out.size()+n>64)break;out.append(s,i,n);}
        i+=n;
    }
    const size_t a=out.find_first_not_of(' ');
    return a==std::string::npos?std::string{}:out.substr(a,out.find_last_not_of(' ')-a+1);
}
std::string OwnName(){std::lock_guard<std::recursive_mutex> lock(g_M);return g_OwnName;}
void SetPeerName(const std::string& name){std::lock_guard<std::recursive_mutex> lock(g_M);g_PeerName=name;}
void EosRoute(bool active,bool owner){
    std::lock_guard<std::recursive_mutex> lock(g_M);
    online=active;eosActive.store(active);onlineOwner=owner;outgoing.clear();queuedBytes=0;
    g_AnnouncedLobby=g_AutoJoinedLobby=0;
    g_P2P.clear();g_KnownPeers.clear();
    if(!active)g_PeerName.clear();
}
bool EosTake(GameWire::Message& msg){
    std::lock_guard<std::recursive_mutex> lock(g_M);
    if(outgoing.empty())return false;
    msg=std::move(outgoing.front());outgoing.pop_front();queuedBytes-=msg.bytes.size();return true;
}
static void SendTo(int idx, uint8_t type, int channel, const void* p, size_t n, bool reliable=true) {
    if (!online || idx < 1 || idx > kMaxInstances) return;
    if(online && (idx!=remoteSlot() || n>GameWire::limit-sizeof(Hdr))) return;
    std::vector<uint8_t> b(sizeof(Hdr) + n);
    Hdr h{kMagic, type, {0, 0, 0}, FakeId(g_Instance), channel};
    memcpy(b.data(), &h, sizeof(h)); if (n) memcpy(b.data() + sizeof(h), p, n);
    if(online){
        if(type==M_P2P)LogGamePacket("tx",++gamePacketsTx,(const uint8_t*)p,n,channel);
        if(queuedBytes+b.size()>4194304 || outgoing.size()>=4096){
            FileLog("[GL-EOS] game transmit queue full");return;
        }
        queuedBytes+=b.size(); outgoing.push_back({std::move(b),reliable});return;
    }

}
struct W { std::vector<uint8_t> b;
    void u32(uint32_t v) { b.insert(b.end(), (uint8_t*)&v, (uint8_t*)&v + 4); }
    void u64(uint64_t v) { b.insert(b.end(), (uint8_t*)&v, (uint8_t*)&v + 8); }
    void str(const std::string& s) { u32((uint32_t)s.size()); b.insert(b.end(), s.begin(), s.end()); } };
struct R { const uint8_t* p; size_t n, o = 0; bool ok = true;
    bool need(size_t k) { if (o + k > n) ok = false; return ok; }
    uint32_t u32() { uint32_t v = 0; if (need(4)) { memcpy(&v, p + o, 4); o += 4; } return v; }
    uint64_t u64() { uint64_t v = 0; if (need(8)) { memcpy(&v, p + o, 8); o += 8; } return v; }
    std::string str() { uint32_t l = u32(); if (l > 65536 || !need(l)) return {}; std::string s((const char*)p + o, l); o += l; return s; } };

static std::vector<uint8_t> SerializeLobby() {
    W w; w.u64(g_Lobby.id); w.u64(g_Lobby.owner); w.u32((uint32_t)g_Lobby.limit);
    w.u32((uint32_t)g_Lobby.members.size()); for (auto m : g_Lobby.members) w.u64(m);
    w.u32((uint32_t)g_Lobby.data.size()); for (auto& [k, v] : g_Lobby.data) { w.str(k); w.str(v); }
    uint32_t cnt = 0; for (auto& [m, kv] : g_Lobby.mdata) cnt += (uint32_t)kv.size();
    w.u32(cnt); for (auto& [m, kv] : g_Lobby.mdata) for (auto& [k, v] : kv) { w.u64(m); w.str(k); w.str(v); }
    return w.b;
}
static void BroadcastState() {
    auto s = SerializeLobby();
    for (auto m : g_Lobby.members) { int i = LocalIndexOf(m); if (i && i != g_Instance) SendTo(i, M_STATE, 0, s.data(), s.size()); }
}
static uint64_t g_Dup505 = 0;
static void LobbyChanged(uint64_t member) {
    ++g_Revision;
    LobbyDataUpdate_t u{g_Lobby.id, member ? member : g_Lobby.id, 1};
    for (auto& d : g_Deferred) if (d.id == CB_LobbyDataUpdate && d.data.size() >= 16 &&
        !memcmp(d.data.data(), &u.lobby, 8) && !memcmp(d.data.data() + 8, &u.member, 8)) { ++g_Dup505; return; }
    Post(CB_LobbyDataUpdate, u);
}

static std::vector<uint8_t> EncodeStart(const StartSceneInfo& i) {
    W w; w.u64(g_InLobby ? g_Lobby.id : 0); w.b.push_back(i.startGame ? 1 : 0);
    auto add = [&](const std::string& s) { w.b.insert(w.b.end(), s.begin(), s.end()); w.b.push_back(0); };
    add(i.scene); add(i.type); add(i.code);
    uint8_t n = (uint8_t)std::min<size_t>(i.bricks.size(), 32); w.b.push_back(n);
    for (uint8_t k = 0; k < n; ++k) add(i.bricks[k]);
    add(i.contractId); add(i.locationId);
    return w.b;
}
static bool DecodeStart(const uint8_t* p, size_t n, StartSceneInfo& o, uint64_t* lobbyOut) {
    R r{p, n}; uint64_t lob = r.u64(); if (!r.ok) return false;
    if (!r.need(1)) return false; o.startGame = r.p[r.o] != 0; r.o += 1;
    auto rd = [&](std::string& s) {
        size_t i = r.o; while (i < n && p[i]) ++i; if (i >= n) { r.ok = false; return; }
        s.assign((const char*)p + r.o, i - r.o); r.o = i + 1;
    };
    rd(o.scene); rd(o.type); rd(o.code); if (!r.ok || !r.need(1)) return false;
    uint8_t nb = p[r.o++]; o.bricks.clear();
    for (uint8_t k = 0; k < nb; ++k) { std::string b; rd(b); if (!r.ok) return false; o.bricks.push_back(std::move(b)); }
    if (r.ok && r.o < n) { rd(o.contractId); if (r.ok && r.o < n) rd(o.locationId); }
    else { o.contractId.clear(); o.locationId.clear(); r.ok = true; }
    if (lobbyOut) *lobbyOut = lob; return r.ok;
}
static std::string BlobToHex(const std::vector<uint8_t>& b) {
    static const char* h = "0123456789abcdef";
    std::string s; s.resize(b.size() * 2);
    for (size_t i = 0; i < b.size(); ++i) { s[i*2] = h[b[i] >> 4]; s[i*2+1] = h[b[i] & 0xf]; }
    return s;
}
static bool HexToBlob(const std::string& s, std::vector<uint8_t>& out) {
    if (s.size() % 2) return false; out.resize(s.size() / 2);
    auto nibble = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    };
    for (size_t i = 0; i < out.size(); ++i) {
        int a = nibble(s[i*2]), b = nibble(s[i*2+1]); if (a < 0 || b < 0) return false;
        out[i] = (uint8_t)((a << 4) | b);
    }
    return true;
}
static void PublishLobbyLoadBackup(const std::vector<uint8_t>& raw) {
    if (!g_InLobby) return;
    std::string hex = BlobToHex(raw);
    g_LobbyLoadBlob = hex;
    if (g_Lobby.owner == FakeId(g_Instance)) {
        g_Lobby.data["gl_loading"] = hex;
        LobbyChanged(0); BroadcastState();
        FileLog("[GL-16F] lobby-data gl_loading published (%zu bytes hex) as owner backup channel", hex.size());
    } else {
        g_Lobby.mdata[FakeId(g_Instance)]["gl_loading"] = hex;
        W w; w.str("gl_loading"); w.str(hex);
        SendTo(LocalIndexOf(g_Lobby.owner), M_SETMD, 0, w.b.data(), w.b.size());
        FileLog("[GL-16F] lobby-member gl_loading pushed to owner (%zu bytes hex)", hex.size());
    }
}
static void ClearLobbyLoadBlob() {
    g_LobbyLoadBlob.clear();
    if (g_InLobby) {
        g_Lobby.data.erase("gl_loading");
        auto it = g_Lobby.mdata.find(FakeId(g_Instance));
        if (it != g_Lobby.mdata.end()) it->second.erase("gl_loading");
    }
}
static void LatchForceFromInfo(StartSceneInfo info, const char* via) {
    if (g_MissionLoadDone) {
        FileLog("[GL-16F] ignore force via %s (mission load already done this session)", via);
        return;
    }
    if (g_HsActive) {
        g_HsAcked = true;
        FileLog("[GL-16F] ignore force via %s (we are the READY-HOLD starter)", via);
        return;
    }
    if (g_ForcePending) {
        FileLog("[GL-16F] ignore duplicate force via %s (already queued)", via);
        return;
    }
    g_ForceInfo = std::move(info);
    if (g_ForceInfo.type.empty()) g_ForceInfo.type = "vsrace";
    g_ForcePending = true;
    FileLog("[GL-16F] force-start latched via %s scene='%s' type='%s' bricks=%u contract='%s' (inLobby=%d owner=%d)",
        via, g_ForceInfo.scene.c_str(), g_ForceInfo.type.c_str(), (unsigned)g_ForceInfo.bricks.size(),
        g_ForceInfo.contractId.c_str(), (int)g_InLobby, (int)(g_InLobby && g_Lobby.owner == FakeId(g_Instance)));
}
static void PollLobbyLoadBackup() {
    if (g_ForcePending || g_MissionLoadDone || g_HsActive || !g_InLobby) return;
    std::string hex;
    auto it = g_Lobby.data.find("gl_loading");
    if (it != g_Lobby.data.end() && !it->second.empty()) hex = it->second;
    if (hex.empty()) {
        for (auto& [uid, kv] : g_Lobby.mdata) {
            auto j = kv.find("gl_loading");
            if (j != kv.end() && !j->second.empty()) { hex = j->second; break; }
        }
    }
    if (hex.empty() || hex == g_LobbyLoadBlob) return;
    if (g_HsActive && hex == g_LobbyLoadBlob) return;
    std::vector<uint8_t> raw;
    if (!HexToBlob(hex, raw)) { FileLog("[GL-16F] lobby gl_loading hex decode failed"); return; }
    StartSceneInfo info{}; uint64_t lob = 0;
    if (!DecodeStart(raw.data(), raw.size(), info, &lob)) { FileLog("[GL-16F] lobby gl_loading payload decode failed"); return; }
    g_LobbyLoadBlob = hex;
    W ack; ack.u64(lob ? lob : g_Lobby.id);
    for (int i = 1; i <= kMaxInstances; ++i) if (i != g_Instance) SendTo(i, M_LOAD_ACK, 0, ack.b.data(), ack.b.size());
    LatchForceFromInfo(std::move(info), "lobby-data");
}
static void SendLoadingNow() {
    auto b = EncodeStart(g_HsInfo);
    for (int i = 1; i <= kMaxInstances; ++i) if (i != g_Instance) SendTo(i, M_LOADING, 0, b.data(), b.size());
    PublishLobbyLoadBackup(b);
    g_HsLastSendMs = GetTickCount64();
    FileLog("[GL-16F] M_LOADING sent scene='%s' type='%s' bricks=%u contract='%s' startGame=%d (UDP+lobby, awaiting ACK)",
        g_HsInfo.scene.c_str(), g_HsInfo.type.c_str(), (unsigned)g_HsInfo.bricks.size(),
        g_HsInfo.contractId.c_str(), (int)g_HsInfo.startGame);
}

static void HandleDatagram(const uint8_t* d, size_t n) {
    if (n < sizeof(Hdr)) return;
    Hdr h; memcpy(&h, d, sizeof(h)); if (h.magic != kMagic) return;
    const uint8_t* p = d + sizeof(Hdr); size_t pn = n - sizeof(Hdr);
    const auto sender=h.from;
    if(!LocalIndexOf(sender))return;
    auto translateUser=[&](uint64_t u){
        if(!online)return u;
        if(!LocalIndexOf(u))return uint64_t(0);
        return FakeId(u==sender?remoteSlot():g_Instance);
    };
    auto translateKey=[&](std::string k){
        if(online && k.rfind("gamever_",0)==0){
            for(int slot=1;slot<=kMaxInstances;++slot)
                if(k=="gamever_"+std::to_string(FakeId(slot)))return "gamever_"+std::to_string(translateUser(FakeId(slot)));
        }
        return k;
    };
    auto translateLobby=[&](uint64_t l){
        if(!online||!LobbyOwnerIndex(l))return l;
        return uint64_t((l & ~15ull) | (LobbyOwnerIndex(l)==LocalIndexOf(sender)?remoteSlot():g_Instance));
    };
    h.from=translateUser(sender);
    int fromIdx = LocalIndexOf(h.from); if (!fromIdx || fromIdx == g_Instance) return;
    if(online && ((onlineOwner && (h.type==M_STATE || h.type==M_ANNOUNCE)) ||
        (!onlineOwner && (h.type==M_JOIN || h.type==M_SETMD))))return;
    switch (h.type) {
    case M_P2P:
        if (!g_KnownPeers.count(h.from)) { g_KnownPeers.insert(h.from); Post(CB_P2PSessionRequest, P2PSessionRequest_t{h.from}); }
        {
            std::vector<uint8_t> body(p, p + pn);
            for(size_t i=0;online&&i+8<=body.size();++i){
                uint64_t id;memcpy(&id,body.data()+i,8);
                if(!LocalIndexOf(id))continue;
                const uint64_t mine=translateUser(id);memcpy(body.data()+i,&mine,8);++gameIdsSwapped;i+=7;
            }
            if(online)LogGamePacket("rx",++gamePacketsRx,body.data(),body.size(),h.channel);
            g_P2P[h.channel].push_back({h.from, std::move(body)});
        }
        if (g_P2P[h.channel].size() > 4096) g_P2P[h.channel].pop_front();
        break;
    case M_JOIN: {
        R r{p, pn}; uint64_t lobby = translateLobby(r.u64());
        if (!g_InLobby || lobby != g_Lobby.id || g_Lobby.owner != FakeId(g_Instance)) return;
        bool isNew = std::find(g_Lobby.members.begin(), g_Lobby.members.end(), h.from) == g_Lobby.members.end();
        if (isNew) {
            if ((int)g_Lobby.members.size() >= g_Lobby.limit) return;
            g_Lobby.members.push_back(h.from); ++g_Revision;
            Post(CB_LobbyChatUpdate, LobbyChatUpdate_t{g_Lobby.id, h.from, h.from, 1u });
            FileLog("[LocalGhost] instance %d joined our lobby %llx", fromIdx, (unsigned long long)g_Lobby.id);
        }
        BroadcastState(); break; }
    case M_STATE: {
        R r{p, pn}; Lobby L; L.id = translateLobby(r.u64()); L.owner = translateUser(r.u64()); L.limit = (int)r.u32();
        uint32_t nm = r.u32(); for (uint32_t i = 0; i < nm && r.ok && i < 64; ++i) L.members.push_back(translateUser(r.u64()));
        uint32_t nd = r.u32(); for (uint32_t i = 0; i < nd && r.ok && i < 4096; ++i) { auto k = translateKey(r.str()); L.data[k] = r.str(); }
        uint32_t nmd = r.u32(); for (uint32_t i = 0; i < nmd && r.ok && i < 4096; ++i) { auto m = translateUser(r.u64()); auto k = translateKey(r.str()); L.mdata[m][k] = r.str(); }
        if (!r.ok || LobbyOwnerIndex(L.id) != fromIdx) return;
        if(online && (L.owner!=h.from || nm!=2 || L.members.size()!=2 ||
            std::count(L.members.begin(),L.members.end(),h.from)!=1 ||
            std::count(L.members.begin(),L.members.end(),FakeId(g_Instance))!=1))return;
        bool wasIn = g_InLobby && g_Lobby.id == L.id;
        if (!wasIn && !g_PendingJoinCall) return;
        if (wasIn) {
            for (auto m : L.members) if (std::find(g_Lobby.members.begin(), g_Lobby.members.end(), m) == g_Lobby.members.end())
                Post(CB_LobbyChatUpdate, LobbyChatUpdate_t{L.id, m, m, 1u});
            for (auto m : g_Lobby.members) if (std::find(L.members.begin(), L.members.end(), m) == L.members.end())
                Post(CB_LobbyChatUpdate, LobbyChatUpdate_t{L.id, m, m, 2u });
        }
        if (wasIn) for (auto& [mem, kv] : g_Lobby.mdata) {
            if (std::find(L.members.begin(), L.members.end(), mem) == L.members.end()) continue;
            for (auto& [k, v] : kv) if (!L.mdata[mem].count(k)) { L.mdata[mem][k] = v; FileLog("[GL-12D-SHIM] M_STATE merge: kept %llx %s (missing from incoming snapshot)", (unsigned long long)mem, k.c_str()); } }
        for (auto& [mem, kv] : L.mdata) for (auto& [k, v] : kv) NoteGameVer(k, v);
        g_Lobby = L; g_InLobby = true;
        if (g_PendingJoinCall) {
            g_GameLeft = false; LobbyEnter_t e{L.id, 0, false, 1u };
            auto& c = g_Calls[g_PendingJoinCall]; c.data = Bytes(e); c.done = true; PostCallCompleted(g_PendingJoinCall);
            g_Deferred.push_back({CB_LobbyEnter, Bytes(e), 0});
            g_PendingJoinCall = 0;
            FileLog("[LocalGhost] entered lobby %llx owned by instance %d", (unsigned long long)L.id, fromIdx);
        }
        LobbyChanged(0); break; }
    case M_SETMD: {
        if (!g_InLobby || g_Lobby.owner != FakeId(g_Instance)) return;
        R r{p, pn}; auto k = translateKey(r.str()); auto v = r.str(); if (!r.ok) return;
        g_Lobby.mdata[h.from][k] = v; NoteGameVer(k, v); LobbyChanged(h.from); BroadcastState(); break; }
    case M_CHAT: case M_CHATB: {
        if (!g_InLobby) return;
        uint64_t user = h.from; std::vector<uint8_t> msg(p, p + pn);
        if (h.type == M_CHATB) { if (pn < 8) return; memcpy(&user, p, 8); user=translateUser(user); msg.erase(msg.begin(), msg.begin() + 8); }
        else if (g_Lobby.owner == FakeId(g_Instance)) {
            std::vector<uint8_t> b(8 + msg.size()); memcpy(b.data(), &user, 8); memcpy(b.data() + 8, msg.data(), msg.size());
            for (auto m : g_Lobby.members) { int i = LocalIndexOf(m); if (i && i != g_Instance && i != fromIdx) SendTo(i, M_CHATB, 0, b.data(), b.size()); }
        }
        int id = g_ChatNext++; g_Chat[id] = {user, msg}; if (g_Chat.size() > 256) g_Chat.erase(g_Chat.begin());
        Post(CB_LobbyChatMsg, LobbyChatMsg_t{g_Lobby.id, user, 1 , (uint32_t)id}); break; }
    case M_LEAVE: {
        if (!g_InLobby) return;
        if (h.from == g_Lobby.owner) { g_GameLeft = false;
            Post(CB_LobbyChatUpdate, LobbyChatUpdate_t{g_Lobby.id, h.from, h.from, 2u}); g_InLobby = false; g_Lobby = {};
            g_AnnouncedLobby = g_AutoJoinedLobby = 0; ++g_Revision; SetSeeking(false, "owner left"); DropStaleJoinRequests("owner left"); return; }
        auto it = std::find(g_Lobby.members.begin(), g_Lobby.members.end(), h.from);
        if (it != g_Lobby.members.end()) { g_Lobby.members.erase(it); g_Lobby.mdata.erase(h.from); ++g_Revision;
            Post(CB_LobbyChatUpdate, LobbyChatUpdate_t{g_Lobby.id, h.from, h.from, 2u});
            if (g_Lobby.owner == FakeId(g_Instance)) BroadcastState(); }
        break; }
    case M_ANNOUNCE: {
        R r{p, pn}; uint64_t lobby = translateLobby(r.u64()); if (!r.ok || LobbyOwnerIndex(lobby) != fromIdx) return;
        g_AnnouncedLobby = lobby;
        if (!online && g_AutoJoin && g_Instance >= 2 && !g_InLobby && !g_PendingJoinCall && g_AutoJoinedLobby != lobby) {
            if (!SeekingForAutoJoin()) {
                FileLog("[GL-16C] auto-join SKIPPED lobby %llx from inst %d (seeking=%d sceneAge=%llu ms) - local player has not started matchmaking",
                    (unsigned long long)lobby, fromIdx, (int)g_MMSeeking, (unsigned long long)(GetTickCount64() - g_LastSceneLoadMs));
            } else {
                g_AutoJoinedLobby = lobby;
                Post(CB_GameLobbyJoinRequested, GameLobbyJoinRequested_t{lobby, h.from});
                FileLog("[LocalGhost] auto-join: GameLobbyJoinRequested_t for lobby %llx from instance %d (seeking)", (unsigned long long)lobby, fromIdx);
            }
        }
        break; }
    case M_LOADING: {
        StartSceneInfo info{}; uint64_t lob = 0;
        if (!DecodeStart(d + sizeof(Hdr), n - sizeof(Hdr), info, &lob)) {
            FileLog("[GL-16F] M_LOADING from inst %d: decode FAILED (n=%zu)", fromIdx, n);
            break;
        }
        W ack; ack.u64(lob ? lob : (g_InLobby ? g_Lobby.id : 0));
        SendTo(fromIdx, M_LOAD_ACK, 0, ack.b.data(), ack.b.size());
        FileLog("[GL-16F] M_LOADING from inst %d ACK'd (done=%d hs=%d pending=%d)", fromIdx,
            (int)g_MissionLoadDone, (int)g_HsActive, (int)g_ForcePending);
        LatchForceFromInfo(std::move(info), "udp-M_LOADING");
        break; }
    case M_LOAD_ACK: {
        R r{d + sizeof(Hdr), n - sizeof(Hdr)};
        uint64_t lob = r.u64();
        if (g_HsActive) {
            g_HsAcked = true;
            FileLog("[GL-16F] M_LOAD_ACK from inst %d lobby=%llu (elapsed=%llu ms)",
                fromIdx, (unsigned long long)lob, (unsigned long long)(GetTickCount64() - g_HsBeginMs));
        } else {
            FileLog("[GL-16F] M_LOAD_ACK from inst %d (ignored, no active handshake)", fromIdx);
        }
        break; }
    case M_LOAD_STARTED: {
        g_PeerLoadStartedMs = GetTickCount64();
        if (!g_MissionLoadDone) {
            g_MissionLoadDone = true;
            ClearLobbyLoadBlob();
            FileLog("[GL-16F] M_LOAD_STARTED from inst %d -> MarkMissionLoadDone (suppress reciprocal force)", fromIdx);
        } else {
            FileLog("[GL-16F] M_LOAD_STARTED from inst %d (already done)", fromIdx);
        }
        break; }
    }
}

void EosDeliver(GameWire::Bytes& data){
    std::lock_guard<std::recursive_mutex> lock(g_M);
    if(online)HandleDatagram(data.data(),data.size());
}
bool EosFast(GameWire::Bytes& data){
    if(data.size()<sizeof(Hdr)||data[offsetof(Hdr,type)]!=M_P2P)return false;
    EosDeliver(data);return true;
}
static void Pump() {
    if (!online) return;
    ULONGLONG now = GetTickCount64();
    if ((!online || onlineOwner) && g_InLobby && g_Lobby.owner == FakeId(g_Instance) && g_Lobby.joinable && now - g_LastAnnounce > 1000) {
        g_LastAnnounce = now; W w; w.u64(g_Lobby.id);
        for (int i = 1; i <= kMaxInstances; ++i) if (i != g_Instance) SendTo(i, M_ANNOUNCE, 0, w.b.data(), w.b.size());
    }
}

struct Wrapped { void* obj; void** orig; void** copy; };
static std::map<void*, Wrapped> g_Wrapped;
static void** Orig(void* self) { auto it = g_Wrapped.find(self); return it == g_Wrapped.end() ? nullptr : it->second.orig; }
static bool Wrap(void* obj, int slots, const std::map<int, void*>& repl, const char* what) {
    if (!obj || g_Wrapped.count(obj)) return false;
    void** vt = *(void***)obj; void** copy = new void*[slots];
    memcpy(copy, vt, sizeof(void*) * slots);
    for (auto& [i, f] : repl) copy[i] = f;
    g_Wrapped[obj] = {obj, vt, copy};
    InterlockedExchangePointer((PVOID*)obj, copy);
    FileLog("[LocalGhost] wrapped %s @%p (%zu slots replaced)", what, obj, repl.size());
    return true;
}
#define ORIG(T, i) ((T)Orig(self)[i])

using GetSteamID_t = uint64_t* (*)(void*, uint64_t*);
static uint64_t* U_GetSteamID(void* self, uint64_t* ret) { *ret = FakeId(g_Instance); return ret; }
struct WebTicket_t { uint32_t ticket; int32_t result; int32_t size; uint8_t data[2560]; };
static uint32_t g_OurTicket = 0; constexpr uint32_t kOurTickets = 0x474C0000;
static uint32_t U_WebTicket(void*, const char*) {
    std::lock_guard<std::recursive_mutex> lock(g_M); static WebTicket_t t; t = {}; t.ticket = g_OurTicket = kOurTickets | (((g_OurTicket & 0xffff) + 1) & 0x7fff); t.result = 1; t.size = 240;
    for (int i = 0; i < t.size; ++i) t.data[i] = (uint8_t)"GlacierLink co-op "[i % 18];
    Post(168, t); FileLog("[GL-LOGIN] the game logs in to the server on this PC"); return t.ticket;
}
using CancelTicket_t = void (*)(void*, uint32_t);
static void U_CancelTicket(void* self, uint32_t ticket) { if ((ticket & 0xffff0000) != kOurTickets) ORIG(CancelTicket_t, 17)(self, ticket); }
using PersonaName_t = const char* (*)(void*);
using FriendPersonaName_t = const char* (*)(void*, uint64_t);
static char g_Names[kMaxInstances + 1][160];
static const char* NameFor(void* self, int idx) {
    const char* base = ORIG(PersonaName_t, 0)(self);
    std::lock_guard<std::recursive_mutex> lock(g_M);
    if (base && *base) g_OwnName = base;
    if (idx == g_Instance && (online || g_Instance == 1)) { strncpy_s(g_Names[idx], base ? base : "Player", _TRUNCATE); return g_Names[idx]; }
    if (online) { strncpy_s(g_Names[idx], g_PeerName.empty() ? "Player 2" : g_PeerName.c_str(), _TRUNCATE); return g_Names[idx]; }
    sprintf_s(g_Names[idx], "%s #%d", base ? base : "Player", idx); return g_Names[idx];
}
static const char* F_GetPersonaName(void* self) { return NameFor(self, g_Instance); }
static const char* F_GetFriendPersonaName(void* self, uint64_t id) {
    int i = LocalIndexOf(id); if (i) return NameFor(self, i);
    return ORIG(FriendPersonaName_t, 6)(self, id);
}
using Send_t = bool (*)(void*, uint64_t, const void*, uint32_t, int, int);
using Avail_t = bool (*)(void*, uint32_t*, int);
using Read_t = bool (*)(void*, void*, uint32_t, uint32_t*, uint64_t*, int);
using Id_t = bool (*)(void*, uint64_t);
using IdCh_t = bool (*)(void*, uint64_t, int);
using State_t = bool (*)(void*, uint64_t, P2PSessionState_t*);
static bool N_Send(void* self, uint64_t dst, const void* d, uint32_t n, int type, int ch) {
    int i = LocalIndexOf(dst);
    GT_SHIM("SendP2PPacket", d, n, "dst=%llx inst=%d type=%d ch=%d", (unsigned long long)dst, i, type, ch);
    if (n >= 170 && GhostTrace::Enabled()) { static long s_Big = 0; if (InterlockedIncrement(&s_Big) <= 300) {
        char hx[300]; GhostTrace::HexDump(hx, sizeof(hx), d, 64); GhostTrace::Event("P2PBIG send len=%u dst=%llx ch=%d head=%s", (unsigned)n, (unsigned long long)dst, ch, hx); GhostTrace::Stack("P2PBIG", 0); } }
    if (!i) return false;
    std::lock_guard<std::recursive_mutex> l(g_M); g_KnownPeers.insert(dst);
    if (i == g_Instance) { g_P2P[ch].push_back({dst, std::vector<uint8_t>((const uint8_t*)d, (const uint8_t*)d + n)}); return true; }
    SendTo(i, M_P2P, ch, d, n, type==2 || type==3); return true;
}
static bool N_Avail(void* self, uint32_t* sz, int ch) {
    { std::lock_guard<std::recursive_mutex> l(g_M); Pump();
      auto& q = g_P2P[ch]; if (!q.empty()) { if (sz) *sz = (uint32_t)q.front().data.size(); return true; } }
    return false;
}
static bool N_Read(void* self, void* dst, uint32_t cap, uint32_t* sz, uint64_t* from, int ch) {
    { std::lock_guard<std::recursive_mutex> l(g_M); Pump();
      auto& q = g_P2P[ch];
      if (!q.empty()) { Pkt pk = std::move(q.front()); q.pop_front();
          uint32_t n = (uint32_t)pk.data.size(); if (n > cap) n = cap;
          if (n) memcpy(dst, pk.data.data(), n); if (sz) *sz = n; if (from) *from = pk.from;
          GT_SHIM("ReadP2PPacket", dst, n, "from=%llx ch=%d queued=%zu", (unsigned long long)pk.from, ch, q.size()); return true; } }
    return false;
}
static bool N_Accept(void* self, uint64_t id) {
    GT_SHIM("AcceptP2PSession", nullptr, 0, "id=%llx local=%d", (unsigned long long)id, LocalIndexOf(id));
    if (LocalIndexOf(id)) { std::lock_guard<std::recursive_mutex> l(g_M); g_KnownPeers.insert(id); return true; }
    return false;
}
static bool N_Close(void* self, uint64_t id) {
    if (LocalIndexOf(id)) { std::lock_guard<std::recursive_mutex> l(g_M); g_KnownPeers.erase(id); return true; }
    return false;
}
static bool N_CloseCh(void* self, uint64_t id, int ch) { return LocalIndexOf(id) ? true : false; }
static bool N_State(void* self, uint64_t id, P2PSessionState_t* s) {
    if (!LocalIndexOf(id)) return false;
    std::lock_guard<std::recursive_mutex> l(g_M);
    if (s) { memset(s, 0, sizeof(*s)); s->active = g_KnownPeers.count(id) ? 1 : 0; s->ip = 0x7F000001; s->port = (uint16_t)(g_PortBase + LocalIndexOf(id)); }
    return true;
}
static bool IsLocalLobby(uint64_t l) { return LobbyOwnerIndex(l) != 0; }
using MM_RequestList_t = uint64_t (*)(void*);
using MM_LobbyByIndex_t = uint64_t* (*)(void*, uint64_t*, int);
using MM_Create_t = uint64_t (*)(void*, int, int);
using MM_Join_t = uint64_t (*)(void*, uint64_t);
using MM_Leave_t = void (*)(void*, uint64_t);
using MM_Invite_t = bool (*)(void*, uint64_t, uint64_t);
using MM_NumMembers_t = int (*)(void*, uint64_t);
using MM_MemberByIndex_t = uint64_t* (*)(void*, uint64_t*, uint64_t, int);
using MM_GetData_t = const char* (*)(void*, uint64_t, const char*);
using MM_SetData_t = bool (*)(void*, uint64_t, const char*, const char*);
using MM_DataCount_t = int (*)(void*, uint64_t);
using MM_DataByIndex_t = bool (*)(void*, uint64_t, int, char*, int, char*, int);
using MM_DelData_t = bool (*)(void*, uint64_t, const char*);
using MM_GetMemberData_t = const char* (*)(void*, uint64_t, uint64_t, const char*);
using MM_SetMemberData_t = void (*)(void*, uint64_t, const char*, const char*);
using MM_SendChat_t = bool (*)(void*, uint64_t, const void*, int);
using MM_ChatEntry_t = int (*)(void*, uint64_t, int, uint64_t*, void*, int, int*);
using MM_RequestData_t = bool (*)(void*, uint64_t);
using MM_SetInt_t = bool (*)(void*, uint64_t, int);
using MM_GetInt_t = int (*)(void*, uint64_t);
using MM_Owner_t = uint64_t* (*)(void*, uint64_t*, uint64_t);
using MM_SetOwner_t = bool (*)(void*, uint64_t, uint64_t);
using MM_SetBool_t = bool (*)(void*, uint64_t, bool);

#define LK std::lock_guard<std::recursive_mutex> l(g_M)
static uint64_t MM_RequestLobbyList(void* self) {
    LK; SetSeeking(true, "RequestLobbyList"); Pump(); return NewCall(CB_LobbyMatchList, LobbyMatchList_t{g_AnnouncedLobby ? 1u : 0u}, true);
}
static uint64_t* MM_GetLobbyByIndex(void* self, uint64_t* ret, int i) { LK; *ret = (i == 0) ? g_AnnouncedLobby : 0; return ret; }
static void MM_LeaveLobby(void* self, uint64_t lobby);
static uint64_t MM_CreateLobby(void* self, int type, int maxMembers) {
    LK; SetSeeking(true, "CreateLobby");
    if (g_InLobby) { FileLog("[LocalGhost] CreateLobby while in lobby %llu (%zu members) -> leaving it first", (unsigned long long)g_Lobby.id, g_Lobby.members.size()); MM_LeaveLobby(self, g_Lobby.id); }
    g_Lobby = {}; g_Lobby.id = LobbyIdFor(g_Instance); g_Lobby.owner = FakeId(g_Instance);
    g_Lobby.members = {g_Lobby.owner}; g_Lobby.limit = maxMembers > 0 ? maxMembers : 2; g_InLobby = true; g_GameLeft = false; g_Chat.clear(); ++g_Revision;
    LobbyCreated_t c{1, g_Lobby.id}; uint64_t h = NewCall(CB_LobbyCreated, c, true);
    g_Deferred.push_back({CB_LobbyCreated, Bytes(c), h});
    g_Deferred.push_back({CB_LobbyEnter, Bytes(LobbyEnter_t{g_Lobby.id, 0, false, 1u}), 0});
    FileLog("[LocalGhost] CreateLobby type=%d max=%d -> %llu", type, maxMembers, (unsigned long long)g_Lobby.id);
    GT_SHIM("CreateLobby", nullptr, 0, "type=%d max=%d lobby=%llu call=%llx", type, maxMembers, (unsigned long long)g_Lobby.id, (unsigned long long)h);
    return h;
}
static uint64_t MM_JoinLobby(void* self, uint64_t lobby) {
    int o = LobbyOwnerIndex(lobby); GT_SHIM("JoinLobby", nullptr, 0, "lobby=%llu ownerInst=%d", (unsigned long long)lobby, o); if (!o) return ORIG(MM_Join_t, 14)(self, lobby);
    LK; uint64_t h = NewCall(CB_LobbyEnter, LobbyEnter_t{lobby, 0, false, 0u}, false);
    if (o == g_Instance && g_InLobby && g_Lobby.id == lobby) { auto& c = g_Calls[h]; c.data = Bytes(LobbyEnter_t{lobby, 0, false, 1u}); c.done = true; PostCallCompleted(h); return h; }
    g_PendingJoinCall = h; W w; w.u64(lobby); SendTo(o, M_JOIN, 0, w.b.data(), w.b.size());
    FileLog("[LocalGhost] JoinLobby %llx -> instance %d", (unsigned long long)lobby, o);
    return h;
}
static void MM_LeaveLobby(void* self, uint64_t lobby) {
    GT_SHIM("LeaveLobby", nullptr, 0, "lobby=%llu", (unsigned long long)lobby);
    if (!IsLocalLobby(lobby)) return ORIG(MM_Leave_t, 15)(self, lobby);
    LK; if (!g_InLobby || g_Lobby.id != lobby) return;
    if (RestartKeepsLobby()) { if (!g_GameLeft) FileLog("[GL-RST] the game leaves the lobby for a level restart: both players stay in it"); g_GameLeft = true; return; }
    for (auto m : g_Lobby.members) { int i = LocalIndexOf(m); if (i && i != g_Instance) SendTo(i, M_LEAVE, 0, nullptr, 0); }
    g_InLobby = g_GameLeft = false; g_Lobby = {}; ++g_Revision;
    g_AutoJoinedLobby = 0; g_PendingJoinCall = 0;
    SetSeeking(false, "LeaveLobby"); DropStaleJoinRequests("LeaveLobby");
}
static bool MM_Invite(void* self, uint64_t lobby, uint64_t user) { return IsLocalLobby(lobby) ? false : ORIG(MM_Invite_t, 16)(self, lobby, user); }
static int MM_NumMembers(void* self, uint64_t lobby) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_NumMembers_t, 17)(self, lobby);
    LK; int n = (g_InLobby && g_Lobby.id == lobby) ? (int)g_Lobby.members.size() : 0;
    if (g_InLobby && g_Lobby.id == lobby && !SelfListed()) { FileLog("[GL-12E-SHIM] GetNumLobbyMembers: self %llx missing from members (%d) -> reporting self too", (unsigned long long)FakeId(g_Instance), n); ++n; }
    QLOG("[GL-12E-SHIM] q GetNumLobbyMembers lobby=%llu -> %d (in=%d cur=%llu)", (unsigned long long)lobby, n, (int)g_InLobby, (unsigned long long)g_Lobby.id); return n;
}
static uint64_t* MM_MemberByIndex(void* self, uint64_t* ret, uint64_t lobby, int i) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_MemberByIndex_t, 18)(self, ret, lobby, i);
    LK; const bool in = g_InLobby && g_Lobby.id == lobby; const int n = (int)g_Lobby.members.size();
    *ret = (in && i >= 0 && i < n) ? g_Lobby.members[i] : (in && i == n && !SelfListed()) ? FakeId(g_Instance) : 0;
    if (!*ret) FileLog("[GL-12E-SHIM] GetLobbyMemberByIndex lobby=%llu i=%d out of range (in=%d n=%d) -> 0", (unsigned long long)lobby, i, (int)in, n);
    QLOG("[GL-12E-SHIM] q GetLobbyMemberByIndex lobby=%llu i=%d -> %llx", (unsigned long long)lobby, i, (unsigned long long)*ret); return ret;
}
static std::string g_RetStr[64]; static int g_RetStrI = 0;
static const char* KeepStr(const std::string& s) { auto& r = g_RetStr[g_RetStrI++ & 63]; r = s; return r.c_str(); }
static const char* MM_GetData(void* self, uint64_t lobby, const char* k) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_GetData_t, 19)(self, lobby, k);
    LK; if (!g_InLobby || g_Lobby.id != lobby || !k) { FileLog("[LocalGhost] GetLobbyData MISS(not-in-lobby) lobby=%llu cur=%llu in=%d key=%s", (unsigned long long)lobby, (unsigned long long)g_Lobby.id, (int)g_InLobby, k ? k : "(null)"); return ""; }
    auto it = g_Lobby.data.find(k); const char* r = it == g_Lobby.data.end() ? "" : KeepStr(it->second);
    if (it == g_Lobby.data.end()) FileLog("[LocalGhost] GetLobbyData MISS key=%s lobby=%llu", k, (unsigned long long)lobby);
    QLOG("[GL-12E-SHIM] q GetLobbyData %s -> \"%.60s\"", k, r);
    GT_SHIM("GetLobbyData", nullptr, 0, "lobby=%llu %s -> \"%s\"", (unsigned long long)lobby, k, r); return r;
}
static int GlLs_PresetToDestIdxRaw(const char* pid, uint64_t seed, int* isRandom) {
    __try {
        *isRandom = 0;
        if (!pid || !pid[0]) return -1;
        const int n = (int)::GL::MapSelectData::kDestCount;
        if (n <= 0) return -1;
        if (strcmp(pid, ::GL::MapSelectData::kRandomPresetId) == 0) { *isRandom = 1; return (int)(seed % (uint64_t)n); }
        for (int i = 0; i < n; ++i) if (strcmp(pid, ::GL::MapSelectData::kDests[i].PresetId) == 0) return i;
        return -1;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -2; }
}
static int roomAction=0;
static uint64_t roomLobby=0;
int RoomAction(){
    std::lock_guard<std::recursive_mutex> guard(g_M);
    return g_InLobby && roomLobby==g_Lobby.id && g_Lobby.owner==FakeId(g_Instance) ? roomAction : 0;
}
static void GlLs_OnOwnerPresetId(const std::string& pid) {
    int rnd = 0;
    roomLobby=g_Lobby.id;
    roomAction=pid.rfind("ca110001-",0)==0?1:pid.rfind("fa110001-",0)==0?3:pid=="6c207ed1-45f9-4279-a3dd-a1f058691e29"?2:0;
    if(roomAction){
        g_Lobby.data.erase("gl_dest");
        if(roomAction!=2)for(auto& dest: ::GL::MapSelectData::kDests)
            if(pid.substr(8)==std::string(dest.PresetId).substr(8)){g_Lobby.data["gl_dest"]=dest.Id;break;}
        return;
    }
    const uint64_t seed = GetTickCount64() ^ (g_Lobby.id * 0x9E3779B97F4A7C15ull);
    const int i = GlLs_PresetToDestIdxRaw(pid.c_str(), seed, &rnd);
    if (i == -2) { FileLog("[GL-LS] host PresetId=%s lookup FAULTED (SEH) -> gl_dest unchanged", pid.c_str()); return; }
    if (i < 0) { FileLog("[GL-LS] host PresetId=%s is not a Glacier Link destination -> gl_dest unchanged", pid.c_str()); return; }
    const auto& d = ::GL::MapSelectData::kDests[i];
    g_Lobby.data["gl_dest"] = d.Id;
    FileLog("[GL-LS] host map pick PresetId=%s%s -> gl_dest=%s loc=%s scene=%s entrance=%s (owner, broadcast)",
            pid.c_str(), rnd ? " (Random Map)" : "", d.Id, d.Location, d.ScenePath, d.EntranceId);
}
static bool MM_SetData(void* self, uint64_t lobby, const char* k, const char* v) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_SetData_t, 20)(self, lobby, k, v);
    LK; if (!g_InLobby || g_Lobby.id != lobby || g_Lobby.owner != FakeId(g_Instance) || !k) return false;
    std::string nv = v ? v : ""; auto it = g_Lobby.data.find(k);
    if (it != g_Lobby.data.end() && it->second == nv) return true;
    g_Lobby.data[k] = nv; FileLog("[LocalGhost] SetLobbyData %s=%s", k, nv.c_str()); GT_SHIM("SetLobbyData", nullptr, 0, "%s=%s", k, nv.c_str());
    if (strcmp(k, "PresetId") == 0) GlLs_OnOwnerPresetId(nv);
    if (!strncmp(k, "gamever_", 8) && !nv.empty()) { NoteGameVer(k, nv); g_MyGameVer = nv; }
    LobbyChanged(0); BroadcastState(); return true;
}
static int MM_DataCount(void* self, uint64_t lobby) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_DataCount_t, 21)(self, lobby);
    LK; return (g_InLobby && g_Lobby.id == lobby) ? (int)g_Lobby.data.size() : 0;
}
static bool MM_DataByIndex(void* self, uint64_t lobby, int i, char* k, int kn, char* v, int vn) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_DataByIndex_t, 22)(self, lobby, i, k, kn, v, vn);
    LK; if (!g_InLobby || g_Lobby.id != lobby || i < 0 || i >= (int)g_Lobby.data.size()) return false;
    auto it = g_Lobby.data.begin(); std::advance(it, i);
    if (k && kn > 0) strncpy_s(k, kn, it->first.c_str(), _TRUNCATE);
    if (v && vn > 0) strncpy_s(v, vn, it->second.c_str(), _TRUNCATE);
    return true;
}
static bool MM_DelData(void* self, uint64_t lobby, const char* k) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_DelData_t, 23)(self, lobby, k);
    LK; if (!g_InLobby || g_Lobby.owner != FakeId(g_Instance) || !k) return false;
    g_Lobby.data.erase(k); LobbyChanged(0); BroadcastState(); return true;
}
static const char* GameVerFallback(uint64_t user, const char* k, const char* why) {
    auto it = g_GameVerSeen.find(k); const char* src = "sticky"; std::string v;
    if (it != g_GameVerSeen.end()) v = it->second; else if (!g_MyGameVer.empty()) { v = g_MyGameVer; src = "own-gamever"; } else { v = "3.280.0.0"; src = "local-default"; }
    FileLog("[GL-12D-SHIM] GetLobbyMemberData %s user=%llx key=%s -> \"%s\" (%s; was MISS)", why, (unsigned long long)user, k, v.c_str(), src);
    return KeepStr(v);
}
static const char* MM_GetMemberData(void* self, uint64_t lobby, uint64_t user, const char* k) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_GetMemberData_t, 24)(self, lobby, user, k);
    if (k && !strncmp(k, "gamever_", 8)) { LK; auto m = g_Lobby.mdata.find(user); if (!g_InLobby || m == g_Lobby.mdata.end() || !m->second.count(k) || m->second[k].empty())
        return GameVerFallback(user, k, !g_InLobby ? "not-in-lobby" : m == g_Lobby.mdata.end() ? "no-member-data" : "key-missing"); }
    LK; if (!g_InLobby || !k) { FileLog("[LocalGhost] GetLobbyMemberData MISS(not-in-lobby) user=%llx key=%s", (unsigned long long)user, k ? k : "(null)"); return ""; }
    auto m = g_Lobby.mdata.find(user); if (m == g_Lobby.mdata.end()) { FileLog("[LocalGhost] GetLobbyMemberData MISS(no-member-data) user=%llx key=%s", (unsigned long long)user, k); return ""; }
    auto it = m->second.find(k); const char* r = it == m->second.end() ? "" : KeepStr(it->second);
    if (it == m->second.end()) FileLog("[LocalGhost] GetLobbyMemberData MISS key=%s user=%llx", k, (unsigned long long)user);
    QLOG("[GL-12E-SHIM] q GetLobbyMemberData user=%llx %s -> \"%.60s\"", (unsigned long long)user, k, r);
    GT_SHIM("GetLobbyMemberData", nullptr, 0, "user=%llx %s -> \"%s\"", (unsigned long long)user, k, r); return r;
}
static void MM_SetMemberData(void* self, uint64_t lobby, const char* k, const char* v) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_SetMemberData_t, 25)(self, lobby, k, v);
    LK; if (!g_InLobby || g_Lobby.id != lobby || !k) return;
    uint64_t me = FakeId(g_Instance); std::string nv = v ? v : "";
    { auto& md = g_Lobby.mdata[me]; auto it = md.find(k); if (it != md.end() && it->second == nv) return; md[k] = nv; NoteGameVer(k, nv); if (!strncmp(k, "gamever_", 8)) g_MyGameVer = nv; }
    FileLog("[LocalGhost] SetLobbyMemberData %s=%s", k, nv.c_str()); GT_SHIM("SetLobbyMemberData", nullptr, 0, "%s=%s", k, nv.c_str()); LobbyChanged(me);
    if (g_Lobby.owner == me) BroadcastState();
    else { W w; w.str(k); w.str(v ? v : ""); SendTo(LocalIndexOf(g_Lobby.owner), M_SETMD, 0, w.b.data(), w.b.size()); }
}
static bool MM_SendChat(void* self, uint64_t lobby, const void* d, int n) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_SendChat_t, 26)(self, lobby, d, n);
    LK; if (!g_InLobby || n < 0) return false;
    uint64_t me = FakeId(g_Instance);
    int id = g_ChatNext++; g_Chat[id] = {me, std::vector<uint8_t>((const uint8_t*)d, (const uint8_t*)d + n)};
    Post(CB_LobbyChatMsg, LobbyChatMsg_t{g_Lobby.id, me, 1, (uint32_t)id});
    if (g_Lobby.owner == me) {
        std::vector<uint8_t> b(8 + n); memcpy(b.data(), &me, 8); if (n) memcpy(b.data() + 8, d, n);
        for (auto m : g_Lobby.members) { int i = LocalIndexOf(m); if (i && i != g_Instance) SendTo(i, M_CHATB, 0, b.data(), b.size()); }
    } else SendTo(LocalIndexOf(g_Lobby.owner), M_CHAT, 0, d, (size_t)n);
    return true;
}
static int MM_ChatEntry(void* self, uint64_t lobby, int id, uint64_t* user, void* d, int cap, int* type) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_ChatEntry_t, 27)(self, lobby, id, user, d, cap, type);
    LK; auto it = g_Chat.find(id); if (it == g_Chat.end()) return 0;
    int n = (int)it->second.data.size(); if (n > cap) n = cap;
    if (d && n > 0) memcpy(d, it->second.data.data(), n); if (user) *user = it->second.user; if (type) *type = 1; return n;
}
static bool MM_RequestData(void* self, uint64_t lobby) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_RequestData_t, 28)(self, lobby);
    LK; Post(CB_LobbyDataUpdate, LobbyDataUpdate_t{lobby, lobby, (uint8_t)(g_InLobby && g_Lobby.id == lobby)}); return true;
}
static bool MM_SetLimit(void* self, uint64_t lobby, int n) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_SetInt_t, 31)(self, lobby, n);
    LK; if (g_InLobby && g_Lobby.owner == FakeId(g_Instance)) { g_Lobby.limit = n; BroadcastState(); } return true;
}
static int MM_GetLimit(void* self, uint64_t lobby) { if (!IsLocalLobby(lobby)) return ORIG(MM_GetInt_t, 32)(self, lobby); LK; return g_Lobby.limit; }
static bool MM_SetType(void* self, uint64_t lobby, int t) { return IsLocalLobby(lobby) ? true : ORIG(MM_SetInt_t, 33)(self, lobby, t); }
static bool MM_SetJoinable(void* self, uint64_t lobby, bool j) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_SetBool_t, 34)(self, lobby, j);
    LK; g_Lobby.joinable = j; return true;
}
static uint64_t* MM_GetOwner(void* self, uint64_t* ret, uint64_t lobby) {
    if (!IsLocalLobby(lobby)) return ORIG(MM_Owner_t, 35)(self, ret, lobby);
    LK; *ret = (g_InLobby && g_Lobby.id == lobby) ? g_Lobby.owner : FakeId(LobbyOwnerIndex(lobby));
    QLOG("[GL-12E-SHIM] q GetLobbyOwner lobby=%llu -> %llx", (unsigned long long)lobby, (unsigned long long)*ret); return ret;
}
static bool MM_SetOwner(void* self, uint64_t lobby, uint64_t o) { return IsLocalLobby(lobby) ? false : ORIG(MM_SetOwner_t, 36)(self, lobby, o); }
namespace Port {
uint64_t Me() { return FakeId(g_Instance); }
bool Ours(uint64_t lobby) { return IsLocalLobby(lobby); }
uint64_t Current() { LK; return g_InLobby ? g_Lobby.id : 0; }
uint32_t Revision() { LK; return g_Revision; }
void Create(int max) { MM_CreateLobby(nullptr, 1, max); }
void Join(uint64_t lobby) { if (IsLocalLobby(lobby)) MM_JoinLobby(nullptr, lobby); }
void Leave(uint64_t lobby) {
    if (!IsLocalLobby(lobby)) return;
    LK; if (g_InLobby && g_Lobby.id == lobby) { MM_LeaveLobby(nullptr, lobby); return; }
    if (!g_PendingJoinCall) return;
    g_PendingJoinCall = 0; SendTo(LobbyOwnerIndex(lobby), M_LEAVE, 0, nullptr, 0);
}
std::vector<uint64_t> Members(uint64_t lobby) { LK; return g_InLobby && g_Lobby.id == lobby ? g_Lobby.members : std::vector<uint64_t>{}; }
uint64_t Partner() { LK; if (g_InLobby) for (const uint64_t m : g_Lobby.members) if (m != FakeId(g_Instance)) return m; return 0; }
std::string Data(uint64_t lobby, const char* key) {
    LK; if (!g_InLobby || g_Lobby.id != lobby || !key) return {};
    const auto it = g_Lobby.data.find(key); return it == g_Lobby.data.end() ? std::string() : it->second;
}
std::string MemberData(uint64_t lobby, uint64_t user, const char* key) {
    LK; if (!g_InLobby || g_Lobby.id != lobby || !key) return {};
    const auto m = g_Lobby.mdata.find(user); if (m == g_Lobby.mdata.end()) return {};
    const auto it = m->second.find(key); return it == m->second.end() ? std::string() : it->second;
}
uint64_t Owner(uint64_t lobby) { LK; return g_InLobby && g_Lobby.id == lobby ? g_Lobby.owner : 0; }
void SetData(uint64_t lobby, const char* key, const char* value) { if (IsLocalLobby(lobby)) MM_SetData(nullptr, lobby, key, value); }
void SetMemberData(uint64_t lobby, const char* key, const char* value) { if (IsLocalLobby(lobby)) MM_SetMemberData(nullptr, lobby, key, value); }
void SetLimit(uint64_t lobby, int max) { if (IsLocalLobby(lobby)) MM_SetLimit(nullptr, lobby, max); }
std::string Name(uint64_t user) {
    LK; const bool own = user == FakeId(g_Instance); const std::string& name = own ? g_OwnName : g_PeerName;
    return !name.empty() ? name : own ? "Player" : "Player 2";
}
void SetOwnName(const std::string& name) { LK; g_OwnName = CleanName(name); }
void Send(uint64_t to, const void* data, uint32_t n) { N_Send(nullptr, to, data, n, 2, 0); }
uint32_t Waiting() { uint32_t n = 0; return N_Avail(nullptr, &n, 0) ? n : 0; }
uint32_t Read(void* data, uint32_t cap, uint64_t* from) { uint32_t n = 0; return N_Read(nullptr, data, cap, &n, from, 0) ? n : 0; }
void Tick() { LK; Pump(); if (!GetModuleHandleA("steam_api64.dll")) { g_Deferred.clear(); g_Calls.clear(); } }
}

using IsDone_t = bool (*)(void*, uint64_t, bool*);
using Fail_t = int (*)(void*, uint64_t);
using Result_t = bool (*)(void*, uint64_t, void*, int, int, bool*);
static bool IsFake(uint64_t c) { return (c >> 52) == 0xF1A; }
static bool UT_IsAPICallCompleted(void* self, uint64_t c, bool* failed) {
    if (!IsFake(c)) return ORIG(IsDone_t, 11)(self, c, failed);
    LK; Pump(); auto it = g_Calls.find(c); if (failed) *failed = it == g_Calls.end(); return it == g_Calls.end() || it->second.done;
}
static int UT_GetAPICallFailureReason(void* self, uint64_t c) { return IsFake(c) ? -1  : ORIG(Fail_t, 12)(self, c); }
static bool UT_GetAPICallResult(void* self, uint64_t c, void* out, int cub, int expected, bool* failed) {
    if (!IsFake(c)) return ORIG(Result_t, 13)(self, c, out, cub, expected, failed);
    LK; auto it = g_Calls.find(c);
    if (it == g_Calls.end() || !it->second.done) { if (failed) *failed = true; return false; }
    if (failed) *failed = it->second.id != expected;
    size_t n = it->second.data.size(); if ((size_t)cub < n) n = (size_t)cub;
    if (out) memcpy(out, it->second.data.data(), n);
    g_Calls.erase(it); return true;
}

using FindIface_t = void* (*)(int32_t, const char*);
using RegCb_t = void (*)(void*, int);
using UnregCb_t = void (*)(void*);
using RunCb_t = void (*)();
static FindIface_t o_FindIface; static RegCb_t o_RegCb; static UnregCb_t o_UnregCb; static RunCb_t o_RunCb;
using GetHUser_t = int32_t (*)();
static GetHUser_t p_GetHSteamUser;

static void WrapByName(void* obj, const char* ver) {
    if (!obj || !ver || !g_ShimOn) return;
    LK;
    if (!strcmp(ver, "SteamUser023")) Wrap(obj, 40, {{2, (void*)&U_GetSteamID}, {14, (void*)&U_WebTicket}, {17, (void*)&U_CancelTicket}}, ver);
    else if (!strcmp(ver, "SteamFriends018")) Wrap(obj, 80, {{0, (void*)&F_GetPersonaName}, {6, (void*)&F_GetFriendPersonaName}}, ver);
    else if (!strcmp(ver, "SteamNetworking006")) Wrap(obj, 22, {{0, (void*)&N_Send}, {1, (void*)&N_Avail}, {2, (void*)&N_Read}, {3, (void*)&N_Accept},
        {4, (void*)&N_Close}, {5, (void*)&N_CloseCh}, {6, (void*)&N_State}}, ver);
    else if (!strcmp(ver, "SteamMatchMaking009")) Wrap(obj, 38, {{4, (void*)&MM_RequestLobbyList}, {12, (void*)&MM_GetLobbyByIndex},
        {13, (void*)&MM_CreateLobby}, {14, (void*)&MM_JoinLobby}, {15, (void*)&MM_LeaveLobby}, {16, (void*)&MM_Invite},
        {17, (void*)&MM_NumMembers}, {18, (void*)&MM_MemberByIndex}, {19, (void*)&MM_GetData}, {20, (void*)&MM_SetData},
        {21, (void*)&MM_DataCount}, {22, (void*)&MM_DataByIndex}, {23, (void*)&MM_DelData}, {24, (void*)&MM_GetMemberData},
        {25, (void*)&MM_SetMemberData}, {26, (void*)&MM_SendChat}, {27, (void*)&MM_ChatEntry}, {28, (void*)&MM_RequestData},
        {31, (void*)&MM_SetLimit}, {32, (void*)&MM_GetLimit}, {33, (void*)&MM_SetType}, {34, (void*)&MM_SetJoinable},
        {35, (void*)&MM_GetOwner}, {36, (void*)&MM_SetOwner}}, ver);
    else if (!strcmp(ver, "SteamUtils010")) Wrap(obj, 40, {{11, (void*)&UT_IsAPICallCompleted}, {12, (void*)&UT_GetAPICallFailureReason},
        {13, (void*)&UT_GetAPICallResult}}, ver);
    else if (SaveFolder::On() && !strcmp(ver, SaveFolder::kInterface) && !g_Wrapped.count(obj)) {
        int n = 0; const SaveFolder::Slot* ours = SaveFolder::Replacements(n); std::map<int, void*> repl; for (int i = 0; i < n; ++i) repl[ours[i].index] = ours[i].fn;
        SaveFolder::Original(*(void* const**)obj); Wrap(obj, SaveFolder::kSlots, repl, ver);
    }
}
static void* H_FindIface(int32_t hUser, const char* ver) {
    void* r = o_FindIface(hUser, ver); WrapByName(r, ver); return r;
}
static void H_RegCb(void* cb, int id) { { LK; g_Callbacks[id].insert(cb); } o_RegCb(cb, id); }
static void H_UnregCb(void* cb) { { LK; for (auto& [id, s] : g_Callbacks) s.erase(cb); } o_UnregCb(cb); }
static bool g_WrappedLate = false;
static void WrapAllNow() {
    if (!o_FindIface || !p_GetHSteamUser) return;
    int32_t h = p_GetHSteamUser(); if (!h) return;
    for (const char* v : {"SteamUser023", "SteamFriends018", "SteamNetworking006", "SteamMatchMaking009", "SteamUtils010"})
        WrapByName(o_FindIface(h, v), v);
    if (SaveFolder::On()) WrapByName(o_FindIface(h, SaveFolder::kInterface), SaveFolder::kInterface);
    g_WrappedLate = true;
}
static bool StaleLobbyCb(const Deferred& d) {
    if (d.id == CB_GameLobbyJoinRequested && !SeekingForAutoJoin()) {
        FileLog("[GL-16C] DROP GameLobbyJoinRequested: not seeking (seeking=%d)", (int)g_MMSeeking);
        return true;
    }
    if ((d.id != CB_LobbyDataUpdate && d.id != CB_LobbyChatUpdate && !(g_GameLeft && d.id == CB_LobbyChatMsg)) || d.data.size() < 8) return false;
    uint64_t lob = 0; memcpy(&lob, d.data.data(), 8);
    if (!IsLocalLobby(lob) || (g_InLobby && !g_GameLeft && g_Lobby.id == lob)) return false;
    FileLog("[GL-12E-SHIM] DROP callback %d for lobby %llu: not in it any more (in=%d cur=%llu)", d.id, (unsigned long long)lob, (int)g_InLobby, (unsigned long long)g_Lobby.id);
    return true;
}
struct CallbackMsg_t { int32_t hSteamUser; int32_t iCallback; uint8_t* pubParam; int32_t cubParam; };
using BGet_t = bool (*)(int32_t, CallbackMsg_t*);
using Free_t = bool (*)(int32_t);
static BGet_t o_BGet = nullptr; static Free_t o_Free = nullptr; static void** g_BGetSlot = nullptr; static void** g_FreeSlot = nullptr;
static std::vector<uint8_t> g_InjBuf; static bool g_InjActive = false; static uint64_t g_Injected = 0;
static bool KeepFromGame(const CallbackMsg_t& m) {
    if (m.iCallback == CB_GameLobbyJoinRequested || m.iCallback == CB_RichPresenceJoinRequested) {
        FileLog("[LocalGhost] a Steam invitation is ignored: joining works with a code");
        return true;
    }
    if (m.iCallback != CB_SteamServersDisconnected) return false;
    LK; const bool ours = g_InLobby && IsLocalLobby(g_Lobby.id);
    FileLog("[LocalGhost] Steam lost its server: %s", ours ? "kept from the game, the lobby runs on this PC" : "passed on, no lobby of ours is open");
    return ours;
}
static bool H_BGet(int32_t pipe, CallbackMsg_t* msg) {
    {
        LK; while (!g_InjActive && !g_Deferred.empty() && StaleLobbyCb(g_Deferred.front())) g_Deferred.erase(g_Deferred.begin());
        if (!g_InjActive && !g_Deferred.empty()) {
            Deferred d = std::move(g_Deferred.front()); g_Deferred.erase(g_Deferred.begin());
            if (d.id == CB_LobbyDataUpdate || d.id == CB_LobbyChatUpdate) { g_QWinUntil = GetTickCount64() + 2000; LogLobbySnap(d.id); }
            g_InjBuf = std::move(d.data); g_InjActive = true;
            msg->hSteamUser = p_GetHSteamUser ? p_GetHSteamUser() : 1; msg->iCallback = d.id;
            msg->pubParam = g_InjBuf.data(); msg->cubParam = (int32_t)g_InjBuf.size();
            if (g_Injected++ < 200) FileLog("[LocalGhost] inject callback %d (%d bytes) via steam_api dispatch", d.id, msg->cubParam);
            return true;
        }
        if (g_InjActive) return false;
    }
    while (o_BGet(pipe, msg)) { if (!KeepFromGame(*msg)) return true; o_Free(pipe); }
    return false;
}
using GetRes_t = bool (*)(int32_t, uint64_t, void*, int, int, bool*);
static GetRes_t o_GetRes = nullptr; static void** g_GetResSlot = nullptr;
static bool H_GetRes(int32_t pipe, uint64_t c, void* out, int cub, int expected, bool* failed) {
    if ((c >> 52) != 0xF1A) return o_GetRes(pipe, c, out, cub, expected, failed);
    LK; auto it = g_Calls.find(c);
    if (it == g_Calls.end() || !it->second.done) { if (failed) *failed = true; return false; }
    if (failed) *failed = it->second.id != expected;
    size_t n = it->second.data.size(); if ((size_t)cub < n) n = (size_t)cub; if (out) memcpy(out, it->second.data.data(), n);
    return true;
}
static bool H_Free(int32_t pipe) {
    { LK; if (g_InjActive) { g_InjActive = false; return true; } }
    return o_Free(pipe);
}
static bool InstallDispatchInjection() {
    HMODULE sc = GetModuleHandleA("steamclient64.dll"), sa = GetModuleHandleA("steam_api64.dll");
    if (!sc || !sa) { FileLog("[LocalGhost] dispatch inject: steamclient64=%p steam_api64=%p (not loaded yet)", sc, sa); return false; }
    void* bget = (void*)GetProcAddress(sc, "Steam_BGetCallback"); void* fr = (void*)GetProcAddress(sc, "Steam_FreeLastCallback");
    void* gr = (void*)GetProcAddress(sc, "Steam_GetAPICallResult");
    if (!bget || !fr) return false;
    auto base = (uint8_t*)sa; auto nt = (IMAGE_NT_HEADERS*)(base + ((IMAGE_DOS_HEADER*)base)->e_lfanew);
    auto sec = IMAGE_FIRST_SECTION(nt);
    for (int i = 0; i < nt->FileHeader.NumberOfSections; ++i, ++sec) {
        if (!(sec->Characteristics & IMAGE_SCN_MEM_WRITE)) continue;
        auto p = (void**)(base + sec->VirtualAddress); size_t n = sec->Misc.VirtualSize / 8;
        for (size_t k = 0; k < n; ++k) { if (p[k] == bget && !g_BGetSlot) g_BGetSlot = &p[k]; else if (p[k] == fr && !g_FreeSlot) g_FreeSlot = &p[k]; else if (gr && p[k] == gr && !g_GetResSlot) g_GetResSlot = &p[k]; }
    }
    if (!g_BGetSlot || !g_FreeSlot) { FileLog("[LocalGhost] dispatch inject: pointer slots not found (bget=%p free=%p)", g_BGetSlot, g_FreeSlot); g_BGetSlot = g_FreeSlot = nullptr; return false; }
    o_BGet = (BGet_t)bget; o_Free = (Free_t)fr;
    InterlockedExchangePointer(g_FreeSlot, (void*)&H_Free); InterlockedExchangePointer(g_BGetSlot, (void*)&H_BGet);
    if (g_GetResSlot) { o_GetRes = (GetRes_t)gr; InterlockedExchangePointer(g_GetResSlot, (void*)&H_GetRes); }
    FileLog("[LocalGhost] dispatch inject: GetAPICallResult slot %s", g_GetResSlot ? "hooked" : "not found");
    FileLog("[LocalGhost] dispatch inject: hooked steam_api64 slots BGetCallback@+0x%llX FreeLastCallback@+0x%llX",
            (unsigned long long)((uint8_t*)g_BGetSlot - base), (unsigned long long)((uint8_t*)g_FreeSlot - base));
    return true;
}
static void RemoveDispatchInjection() {
    if (g_BGetSlot) InterlockedExchangePointer(g_BGetSlot, (void*)o_BGet);
    if (g_FreeSlot) InterlockedExchangePointer(g_FreeSlot, (void*)o_Free);
    if (g_GetResSlot) InterlockedExchangePointer(g_GetResSlot, (void*)o_GetRes);
    g_BGetSlot = g_FreeSlot = nullptr; g_GetResSlot = nullptr;
}
static bool g_InjTried = false, g_InjOk = false;

static void H_RunCb() {
    if (!g_InjTried) { g_InjTried = true; g_InjOk = InstallDispatchInjection(); }
    { LK; Pump(); }
    o_RunCb();
    if (!g_WrappedLate) WrapAllNow();
    if (g_InjOk) return;
    std::vector<Deferred> q; std::map<int, std::vector<void*>> cbs;
    { LK; Pump(); q.swap(g_Deferred); q.erase(std::remove_if(q.begin(), q.end(), [](const Deferred& d) { return StaleLobbyCb(d); }), q.end()); for (auto& d : q) { auto it = g_Callbacks.find(d.id); if (it != g_Callbacks.end()) cbs[d.id].assign(it->second.begin(), it->second.end()); } }
    for (auto& d : q) {
        for (void* cb : cbs[d.id]) {
            void** vt = *(void***)cb;
            if (d.call) ((void (*)(void*, void*, bool, uint64_t))vt[0])(cb, d.data.data(), false, d.call);
            else ((void (*)(void*, void*))vt[1])(cb, d.data.data());
        }
        if (cbs[d.id].empty()) FileLog("[LocalGhost] callback %d had no registered listener (registered before hook?)", d.id);
    }
}

static bool PatchIat(HMODULE mod, const char* dll, const char* fn, void* hook, void** orig) {
    auto base = (uint8_t*)mod; auto dos = (IMAGE_DOS_HEADER*)base; auto nt = (IMAGE_NT_HEADERS*)(base + dos->e_lfanew);
    auto& dir = nt->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT]; if (!dir.VirtualAddress) return false;
    for (auto imp = (IMAGE_IMPORT_DESCRIPTOR*)(base + dir.VirtualAddress); imp->Name; ++imp) {
        if (_stricmp((const char*)(base + imp->Name), dll)) continue;
        auto th = (IMAGE_THUNK_DATA*)(base + imp->FirstThunk); auto oth = (IMAGE_THUNK_DATA*)(base + (imp->OriginalFirstThunk ? imp->OriginalFirstThunk : imp->FirstThunk));
        for (; oth->u1.AddressOfData; ++th, ++oth) {
            if (IMAGE_SNAP_BY_ORDINAL(oth->u1.Ordinal)) continue;
            auto ibn = (IMAGE_IMPORT_BY_NAME*)(base + oth->u1.AddressOfData);
            if (strcmp((const char*)ibn->Name, fn)) continue;
            DWORD old; VirtualProtect(&th->u1.Function, 8, PAGE_READWRITE, &old);
            *orig = (void*)th->u1.Function; th->u1.Function = (ULONGLONG)hook;
            VirtualProtect(&th->u1.Function, 8, old, &old); return true;
        }
    }
    return false;
}

void InstallSteamShim() {
    ResolveInstance();
    g_ShimOn = Opt("-gllocalsteam", "GLACIERLINK_LOCALSTEAM", "1") != "0";
    g_AutoJoin = Opt("-glautojoin", "GLACIERLINK_AUTOJOIN", "1") != "0";
    int pb = atoi(Opt("-glp2pport", "GLACIERLINK_P2P_PORT", "27920").c_str()); if (pb > 1024 && pb < 65000) g_PortBase = (uint16_t)pb;
    if (!g_ShimOn) { sprintf_s(g_Status, "LocalGhost: instance %d, Steam shim OFF", g_Instance); FileLog("%s", g_Status); return; }

    if (GetEnvironmentVariableW(L"GLACIERLINK_TEST_COPY", nullptr, 0) || SecondGame::Mine()) {
        wchar_t p[MAX_PATH]; DWORD k = GetModuleFileNameW(nullptr, p, MAX_PATH); if (!k || k >= MAX_PATH) k = 0; while (k && p[k - 1] != L'\\') --k;
        SaveFolder::Open(std::wstring(p, k) + (SecondGame::Mine() ? L"mods\\GlacierLink\\second\\saves" : L"mods\\GlacierLink\\saves"));
    }
    HMODULE exe = GetModuleHandleA(nullptr);
    HMODULE sa = GetModuleHandleA("steam_api64.dll");
    if (sa) p_GetHSteamUser = (GetHUser_t)GetProcAddress(sa, "SteamAPI_GetHSteamUser");
    bool a = PatchIat(exe, "steam_api64.dll", "SteamInternal_FindOrCreateUserInterface", (void*)&H_FindIface, (void**)&o_FindIface);
    bool b = PatchIat(exe, "steam_api64.dll", "SteamAPI_RegisterCallback", (void*)&H_RegCb, (void**)&o_RegCb);
    bool c = PatchIat(exe, "steam_api64.dll", "SteamAPI_UnregisterCallback", (void*)&H_UnregCb, (void**)&o_UnregCb);
    bool d = PatchIat(exe, "steam_api64.dll", "SteamAPI_RunCallbacks", (void*)&H_RunCb, (void**)&o_RunCb);
    sprintf_s(g_Status, "LocalGhost: instance %d steamid %llu EOS relay | iat find=%d reg=%d unreg=%d run=%d",
        g_Instance, (unsigned long long)FakeId(g_Instance), a, b, c, d);
    FileLog("%s", g_Status);
}

bool InLobby() { LK; return g_InLobby; }
void LeaveKeptLobby(const char* why) { LK; if (!g_InLobby || !g_GameLeft) return; FileLog("[GL-RST] lobby left now: %s", why); MM_LeaveLobby(nullptr, g_Lobby.id); }
uint64_t SharedSeed() {
    LK; if (!g_InLobby || g_Lobby.members.size() < 2) return 0;
    uint64_t h = 1469598103934665603ull ^ (online ? (g_Lobby.id & ~15ull) : g_Lobby.id); auto it = g_Lobby.data.find("HostPublicKey");
    if (it == g_Lobby.data.end() || it->second.empty()) FileLog("[GL-RND] lobby has no host key yet: seed from the lobby id only");
    else for (unsigned char c : it->second) { h ^= c; h *= 1099511628211ull; }
    return h ? h : 1;
}
bool IsLobbyOwner() { LK; return g_InLobby && g_Lobby.owner == FakeId(g_Instance); }
void OnSceneLoad() {
    LK; g_LastSceneLoadMs = GetTickCount64();
    if (g_MMSeeking && !g_InLobby) SetSeeking(false, "scene load (not in lobby)");
    else FileLog("[GL-16C] OnSceneLoad (inLobby=%d seeking=%d)", (int)g_InLobby, (int)g_MMSeeking);
    DropStaleJoinRequests("scene load");
    if (g_HsActive) { g_HsActive = false; FileLog("[GL-16F] handshake cleared on scene load"); }
    ClearLobbyLoadBlob();
}
void BeginStartHandshake(const StartSceneInfo& info) {
    LK; Pump();
    if (g_MissionLoadDone) {
        FileLog("[GL-16F] BeginStartHandshake IGNORED (mission already done)");
        return;
    }
    g_HsInfo = info; g_HsActive = true; g_HsAcked = false; g_PeerLoadStartedMs = 0;
    g_HsBeginMs = GetTickCount64();
    SendLoadingNow();
    FileLog("[GL-16F] BeginStartHandshake scene='%s' type='%s' bricks=%u contract='%s' owner=%d (UDP+lobby retry 100 ms, timeout 3000 ms)",
        info.scene.c_str(), info.type.c_str(), (unsigned)info.bricks.size(), info.contractId.c_str(),
        (int)(g_InLobby && g_Lobby.owner == FakeId(g_Instance)));
}
void TickStartHandshake() {
    LK; Pump();
    PollLobbyLoadBackup();
    if (!g_HsActive || g_HsAcked) return;
    ULONGLONG now = GetTickCount64();
    if (now - g_HsLastSendMs >= 100) SendLoadingNow();
}
bool StartHandshakeAcked() { LK; return g_HsAcked; }
bool StartHandshakeActive() { LK; return g_HsActive; }
bool TakePeerForceStart(StartSceneInfo& out) {
    LK;
    if (g_MissionLoadDone) {
        if (g_ForcePending) { g_ForcePending = false; FileLog("[GL-16F] TakePeerForceStart: drop queued (mission done)"); }
        return false;
    }
    if (!g_ForcePending) return false;
    out = g_ForceInfo; g_ForcePending = false;
    FileLog("[GL-16F] TakePeerForceStart: scene='%s' type='%s' bricks=%u contract='%s'",
        out.scene.c_str(), out.type.c_str(), (unsigned)out.bricks.size(), out.contractId.c_str());
    return true;
}
void NotifyLoadStarted() {
    LK;
    W w; w.u64(g_InLobby ? g_Lobby.id : 0);
    for (int i = 1; i <= kMaxInstances; ++i) if (i != g_Instance) SendTo(i, M_LOAD_STARTED, 0, w.b.data(), w.b.size());
    FileLog("[GL-16F] NotifyLoadStarted: announced mission LoadScene to peers");
}
bool PeerLoadStarted() {
    LK; if (!g_PeerLoadStartedMs) return false;
    bool recent = GetTickCount64() - g_PeerLoadStartedMs < 15000;
    if (recent) g_PeerLoadStartedMs = 0;
    return recent;
}
void MarkMissionLoadDone(const char* why) {
    LK;
    if (g_MissionLoadDone) { FileLog("[GL-16F] MarkMissionLoadDone (already) why=%s", why ? why : ""); return; }
    g_MissionLoadDone = true;
    g_ForcePending = false;
    g_HsActive = false;
    ClearLobbyLoadBlob();
    FileLog("[GL-16F] MarkMissionLoadDone why=%s", why ? why : "");
}
void ResetMissionLoadSession() {
    LK;
    g_MissionLoadDone = false;
    g_ForcePending = false;
    g_HsActive = false;
    g_HsAcked = false;
    ClearLobbyLoadBlob();
    FileLog("[GL-16F] ResetMissionLoadSession (frontend)");
}
bool MissionLoadDone() { LK; return g_MissionLoadDone; }

void ShutdownSteamShim() {
    LK; RemoveDispatchInjection(); if (g_InLobby) MM_LeaveLobby(nullptr, g_Lobby.id);

    for (auto& [obj, w] : g_Wrapped) InterlockedExchangePointer((PVOID*)obj, w.orig);
    g_Wrapped.clear();
    HMODULE exe = GetModuleHandleA(nullptr); void* dummy;
    if (o_FindIface) PatchIat(exe, "steam_api64.dll", "SteamInternal_FindOrCreateUserInterface", (void*)o_FindIface, &dummy);
    if (o_RegCb) PatchIat(exe, "steam_api64.dll", "SteamAPI_RegisterCallback", (void*)o_RegCb, &dummy);
    if (o_UnregCb) PatchIat(exe, "steam_api64.dll", "SteamAPI_UnregisterCallback", (void*)o_UnregCb, &dummy);
    if (o_RunCb) PatchIat(exe, "steam_api64.dll", "SteamAPI_RunCallbacks", (void*)o_RunCb, &dummy);
}

uint64_t CurrentLobbyId() { LK; return g_InLobby ? g_Lobby.id : 0; }
bool SetGlDest(const char* contractId) {
    LK;
    if (!g_InLobby || g_Lobby.owner != FakeId(g_Instance)) {
        FileLog("[GL-MS] SetGlDest refused (not owner or not in lobby)");
        return false;
    }
    const char* v = contractId ? contractId : "";
    g_Lobby.data["gl_dest"] = v;
    FileLog("[GL-MS] SetLobbyData gl_dest=%s", v);
    LobbyChanged(0); BroadcastState();
    return true;
}
std::string GetGlDest() {
    LK;
    if (!g_InLobby) return {};
    auto it = g_Lobby.data.find("gl_dest");
    return it == g_Lobby.data.end() ? std::string() : it->second;
}

}
