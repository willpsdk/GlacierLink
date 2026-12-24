#include "StorySync.h"
#include "GameAddress.h"
#include "FileLog.h"
#include "MissionSyncLogic.h"
#include "WeaponReplay.h"
#include <Glacier/Reflection.h>
#include <Windows.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <iterator>
#include <unordered_map>
#include <unordered_set>
#include <vector>

namespace GL {
namespace {
using namespace Story;
const uint32_t kRegistry = 0x3197660_rva ;
const uint32_t kConditionType = 0x4634308_rva, kListenerType = 0x4634bf0_rva, kStories = 0x316b5c0_rva , kShow = 0xe17590_rva ;
const uint32_t kOperation = 0xe39130_rva, kSignal = 0xe39be0_rva;
constexpr uint8_t kOperationPro[] = { 0x40,0x56,0x41,0x56,0x48,0x83,0xec,0x38,0x4c,0x8b,0x49,0x38,0x48,0x8d,0x51,0x28,0x0f,0xb6,0x71,0x45 };
constexpr uint8_t kSignalPro[] = { 0x40,0x53,0x56,0x41,0x56,0x48,0x83,0xec,0x30,0x0f,0xb6,0x71,0x45,0x48,0x8d,0x51,0x28 };
const uint32_t kCondOperation = 0x1f09028_rva, kCondSignal = 0x1f09328_rva, kCondNot = 0x1df6af8_rva, kCondGet = 0x1f09898_rva, kCondSwitch = 0x1f08620_rva;
const uint32_t kHearOperation = 0x1f08690_rva, kHearSignal = 0x1f09b48_rva, kHearIntel = 0x1f03838_rva, kIntel = 0x1f03870_rva;
constexpr size_t kList = 0x28, kMode = 0x40, kValue = 0x44, kEmpty = 0x45, kFlagsOperation = 0x46, kFlagsSignal = 0x48;
constexpr size_t kIntelCond = 0x90, kIntelType = 0x9c, kSteps = 0xb8, kFinished = 0xd0, kDisabled = 0xe8, kFailed = 0x100, kIntelUp = 0x2a8, kIntelNow = 0x2b8, kIntelFlags = 0x2fc;
const uint32_t kEntityOf = 0xf40eb0_rva;
const uint32_t kReveal = 0x1f05c28_rva, kHearReveal = 0x1f05bf0_rva, kRing = 0x4f0d0_rva;
constexpr size_t kRevealHear = 0xa0, kRevealedCond = 0xe8, kRevealRing = 0x100, kRevealState = 0x120; constexpr uint8_t kRevealed = 8;
constexpr int kSpeech = 3;
constexpr uint64_t kTogether[] = { 0xb979c77ddb20cd99ull };
constexpr uint32_t kPerFrame = 500; constexpr uint64_t kLookMs = 150, kFullMs = 15000, kRescanMs = 4000;

using WorkFn = void (*)(uint8_t*); using ShowFn = void (*)(void*, uint8_t);
WorkFn o_Operation = nullptr, o_Signal = nullptr; bool g_Ready = false; DWORD g_Thread = 0;
uint8_t* Base() { return (uint8_t*)GetModuleHandleA(nullptr); }

struct Source { uint8_t* ref; uint8_t* cond; };
struct Row { Source* begin; Source* end; uint64_t cap; };
bool Read(const void* p, void* out, size_t n) { __try { std::memcpy(out, p, n); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
template <class T> T Get(const void* p, T none = T{}) { T v; return p && Read(p, &v, sizeof v) ? v : none; }
int Items(const uint8_t* row, Source* out, int cap) {
    __try {
        const Row* r = (const Row*)row; const Source* b = r->begin; int n = (r->cap >> 62) & 1 ? (b = (const Source*)r, int(r->cap & 0xff)) : int(r->end - r->begin); if (n < 0 || n > 4096) return 0; if (n > cap) n = cap;
        for (int i = 0; i < n; ++i) out[i] = b[i]; return n;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return 0; }
}
std::vector<Source> Row16(const uint8_t* row) { Source s[256]; const int n = Items(row, s, 256); return { s, s + n }; }
uint8_t* Owner(uint8_t* ref) { const uint8_t* t = Get<uint8_t*>(ref); const int64_t o = t ? Get<int64_t>(t + 0x50) : 0; return o ? ref + o : nullptr; }
uint64_t EntityId(uint8_t* ref) { const uint8_t* t = Get<uint8_t*>(ref); return t ? Get<uint64_t>(t + 0x58) : 0; }
uint8_t* FaceSeh(uint8_t* ref, const uint8_t* type) {
    __try {
        const uint8_t* t = *(uint8_t* const*)ref; const uint8_t* row = t ? *(uint8_t* const*)(t + 0x20) : nullptr; if (!row) return nullptr;
        const uint64_t cap = *(const uint64_t*)(row + 0x10); const Source* e = (cap >> 62) & 1 ? (const Source*)row : *(Source* const*)row; const uint32_t n = (cap >> 62) & 1 ? uint32_t(cap & 0xff) : uint32_t((*(const uint8_t* const*)(row + 8) - (const uint8_t*)e) / 16);
        for (uint32_t i = 0; i < n && i < 512; ++i) if (e[i].ref == type) return ref + (int64_t)e[i].cond; return nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
bool InGame(const void* p) {
    static const size_t size = [] { const uint8_t* b = Base(); return (size_t)((const IMAGE_NT_HEADERS*)(b + ((const IMAGE_DOS_HEADER*)b)->e_lfanew))->OptionalHeader.SizeOfImage; }(); return (size_t)((const uint8_t*)p - Base()) < size;
}
void* VtOf(const void* p) { const uintptr_t a = (uintptr_t)p; return (a & 7) || a < 0x10000 || a > 0x00007FFFFFFEFFFFull ? nullptr : Get<void*>(p); }
struct Thing { uint8_t* obj = nullptr; uint8_t* ref = nullptr; char type[64]{}; };
bool DescribeSeh(uint8_t* cond, Thing& t) {
    if (!InGame(VtOf(cond))) return false;
    __try {
        void* v[2] = {}; ((void* (*)(void*, void**))(*(void***)cond)[1])(cond, v); if (!v[0] || !v[1]) return false; t.obj = (uint8_t*)v[1];
        if (!InGame(VtOf(t.obj)) || (uint8_t*)(*(void***)t.obj)[5] != Base() + kEntityOf) return false; void* r = nullptr; ((void* (*)(void*, void**))(*(void***)t.obj)[5])(t.obj, &r); t.ref = (uint8_t*)r; const IType* ty = ((const STypeID*)v[0])->GetTypeInfo(); if (!ty || !ty->pszTypeName || !t.ref) return false;
        const char* s = ty->pszTypeName; size_t i = 0; for (; i + 1 < sizeof t.type && s[i]; ++i) t.type[i] = s[i]; t.type[i] = 0; return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool AskSeh(uint8_t* cond, const void* table) { __try { return *(void**)cond == table && ((bool (*)(void*))(*(void***)cond)[5])(cond); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
bool ListedSeh(const uint8_t* cond) {
    __try {
        const uint8_t* reg = Base() + kRegistry; const uint32_t* heads = *(uint32_t* const*)(reg + 0x18); const uint8_t* nodes = *(uint8_t* const*)(reg + 0x20); const uint32_t buckets = *(const uint32_t*)(reg + 0x10); if (!heads || !nodes || !buckets) return false;
        const uint64_t v = (uint64_t)cond; uint32_t i = heads[(uint32_t(v) * 0x13285cd7u + uint32_t(v >> 32) * 0x9e3779b9u) % buckets];
        for (int guard = 0; i != 0xffffffffu && guard < 4096; ++guard) { const uint8_t* n = nodes + (size_t)i * 0x28; if (*(const uint8_t* const*)(n + 8) == cond) return true; i = *(const uint32_t*)n; } return false;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
enum class What : uint8_t { Operation, Signal, Intel, Reveal };
struct Heard { uint8_t* obj; What what; bool operator<(const Heard& o) const { return obj < o.obj; } bool operator==(const Heard& o) const { return obj == o.obj && what == o.what; } };
constexpr uint32_t kBroken = 0xffffffffu;
uint32_t WalkSeh(uint32_t from, uint32_t steps, Heard* out, int cap, int& n) {
    __try {
        uint8_t* base = Base(); const uint8_t* reg = base + kRegistry; const uint32_t* heads = *(uint32_t* const*)(reg + 0x18); const uint8_t* nodes = *(uint8_t* const*)(reg + 0x20); const uint32_t buckets = *(const uint32_t*)(reg + 0x10); if (!heads || !nodes) return 0;
        uint32_t b = from; for (uint32_t done = 0; b < buckets && done < steps; ++b) {
            ++done; uint32_t i = heads[b]; for (int guard = 0; i != 0xffffffffu && guard < 4096; ++guard, i = *(const uint32_t*)(nodes + (size_t)i * 0x28)) {
                const uint8_t* row = nodes + (size_t)i * 0x28 + 0x10; const uint64_t cap3 = *(const uint64_t*)(row + 0x10); uint8_t* const* r = (cap3 >> 62) & 1 ? (uint8_t* const*)row : *(uint8_t* const* const*)row; uint8_t* const* e = (cap3 >> 62) & 1 ? r + (cap3 & 0xff) : *(uint8_t* const* const*)(row + 8);
                for (; r < e; ++r, ++done) {
                    uint8_t* f = *r ? FaceSeh(*r, base + kListenerType) : nullptr; if (!f) continue; const uint8_t* vt = *(uint8_t* const*)f; if (n >= cap) return b;
                    if (vt == base + kHearOperation) out[n++] = { f - 0x20, What::Operation }; else if (vt == base + kHearSignal) out[n++] = { f - 0x20, What::Signal }; else if (vt == base + kHearIntel && *(uint8_t* const*)(f - 0x60) == base + kIntel) out[n++] = { f - 0x60, What::Intel }; else if (vt == base + kHearReveal && *(uint8_t* const*)(f - kRevealHear) == base + kReveal) out[n++] = { f - kRevealHear, What::Reveal };
                }
            }
        }
        return b < buckets ? b : 0;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return kBroken; }
}

struct ListObj { uint8_t* obj; bool signal; };
struct Cond { uint8_t* cond; const void* table; bool heard = false, gone = false; };
struct Set { Table table; std::vector<ListObj> list; std::vector<Cond> cond; std::unordered_map<uint8_t*, int> nodeOf; std::vector<uint8_t*> story; std::vector<uint64_t> id; std::vector<char> last; std::unordered_set<uint8_t*> roots, pieces, wanted, inside; uint64_t rows = 0; };
Set g_Set; bool g_Built = false;
std::vector<Heard> g_Found, g_Last; uint32_t g_At = 0, g_Count = 0; bool g_Walking = false, g_Again1 = false; uint64_t g_WalkAt = 0, g_LookAt = 0, g_FullAt = 0, g_ShowAt = 0;
bool g_Active = false, g_Host = false; std::vector<int> g_Again; std::vector<uint32_t> g_Sent; std::unordered_map<uint32_t, int> g_PeerRank, g_SentRank;
Tracked g_Show; uint32_t g_Seen = 0xffffffffu, g_ShowSent = 0; bool g_ShowWait = false, g_ShowSaid = false;
uint32_t g_Seq = 0, g_Tx = 0, g_Rx = 0, g_Builds = 0, g_Gone = 0, g_Passed = 0, g_PeerPrint = 0, g_Logged = 0, g_Forced = 0; bool g_PrintSaid = false; double g_WorstMs = 0; std::atomic<uint32_t> g_Elsewhere{ 0 };

double Ms() { static LARGE_INTEGER f = [] { LARGE_INTEGER x; QueryPerformanceFrequency(&x); return x; }(); LARGE_INTEGER n; QueryPerformanceCounter(&n); return n.QuadPart * 1000.0 / f.QuadPart; }
bool Own(int c) { const Cond& x = g_Set.cond[c]; return !x.gone && AskSeh(x.cond, x.table); }

void ForceSeh(uint8_t* o, bool v, WorkFn go) {
    uint64_t row[3]; std::memcpy(row, o + kList, sizeof row); const uint8_t was = o[kEmpty];
    __try { const uint64_t none[3] = { 0, 0, 0x4000000000000000ull }; std::memcpy(o + kList, none, sizeof none); o[kEmpty] = v ? 1 : 0; go(o); }
    __finally { std::memcpy(o + kList, row, sizeof row); o[kEmpty] = was; }
}
void Work(uint8_t* o, size_t flags, WorkFn go) {
    if (GetCurrentThreadId() != g_Thread) { ++g_Elsewhere; go(o); return; } if (g_Set.nodeOf.empty()) { go(o); return; }
    const auto i = g_Set.nodeOf.find(o); if (i == g_Set.nodeOf.end()) { go(o); return; }
    const bool v = g_Set.table.Result(i->second, Own, GetTickCount64()); g_Set.last[i->second] = v; if ((o[kValue] != 0) == v && (o[flags] & 1)) return;
    ++g_Forced; ForceSeh(o, v, go);
}
void H_Operation(uint8_t* o) { Work(o, kFlagsOperation, o_Operation); }
void H_Signal(uint8_t* o) { Work(o, kFlagsSignal, o_Signal); }
bool Usable(const ListObj& l) { const uint8_t* b = Base(); return Get<const uint8_t*>(l.obj + 0x18) == b + (l.signal ? kCondSignal : kCondOperation) && Get<const uint8_t*>(l.obj + 0x20) == b + (l.signal ? kHearSignal : kHearOperation) && (Get<uint8_t>(l.obj + (l.signal ? kFlagsSignal : kFlagsOperation)) & 2); }
void WorkAgain(std::vector<int>& again) {
    std::sort(again.begin(), again.end()); again.erase(std::unique(again.begin(), again.end()), again.end());
    for (int i : again) { if (i < 0 || i >= (int)g_Set.list.size()) continue; const ListObj l = g_Set.list[i]; if (Usable(l)) l.signal ? H_Signal(l.obj) : H_Operation(l.obj); }
}

uint32_t Fold(uint64_t h) { const uint32_t k = uint32_t(h ^ (h >> 32)); return k ? k : 1; }
uint64_t Mix(uint64_t h, uint64_t v) { for (int b = 0; b < 8; ++b) { h ^= (v >> (b * 8)) & 0xff; h *= 1099511628211ull; } return h; }
uint64_t Place(uint8_t* ref) { uint64_t h = 1469598103934665603ull; for (int i = 0; ref && i < 32; ++i, ref = Owner(ref)) h = Mix(h, EntityId(ref)); return h; }
bool Inside(uint8_t* ref, uint8_t* cond, uint8_t* root) {
    for (uint8_t* o = Owner(ref); o; o = Owner(o)) { if (o == root) return true; if (FaceSeh(o, Base() + kConditionType) != cond) return false; } return false;
}
Who Looks(const char* type) {
    static const char* const own[] = { "ZUIOptionCondition", "ZMenuCondition", "ZDifficultyParameterReaderEntity", "ZDifficultyCondition", "ZGameTensionCondition", "ZOpportunityRevealCondition" };
    for (const char* o : own) if (!strcmp(o, type)) return Who::Own; return !strncmp(type, "ZHero", 5) ? Who::Hero : Who::World;
}
struct Found { uint8_t* obj; bool signal; uint8_t* cond; uint8_t* ref; uint8_t* root; int node; };
struct Piece { uint8_t* obj; uint8_t* ref; uint8_t* root; uint8_t* up; int step; bool ends; int line; };
class Builder {
public:
    static constexpr int kMaxLists = 48;
    Set out; uint32_t clash = 0, hero = 0, loose = 0, unknown = 0;
    bool Run(const std::vector<Heard>& heard) {
        for (const Heard& h : heard) { if (h.what == What::Reveal) continue; if (h.what == What::Intel) Add(h.obj); else { Thing t; uint8_t* c = h.obj + 0x18; if (DescribeSeh(c, t)) { m_Of[c] = (int)m_List.size(); m_List.push_back({ h.obj, h.what == What::Signal, c, t.ref, nullptr, -1 }); } } }
        for (size_t i = 0; i < m_Piece.size(); ++i) {
            const size_t rows[4] = { kSteps, kFinished, kDisabled, kFailed }; Add(Get<uint8_t*>(m_Piece[i].obj + kIntelUp));
            for (int r = 0; r < 4; ++r) { const std::vector<Source> s = Row16(m_Piece[i].obj + rows[r]); for (size_t k = 0; k < s.size(); ++k) { const int c = Add(s[k].cond); if (c < 0 || m_Piece[c].up || c == (int)i) continue; m_Piece[c].up = m_Piece[i].obj; m_Piece[c].step = r ? -1 : (int)k; m_Piece[c].ends = r >= 2; } }
        }
        if (m_Piece.empty()) return false;
        std::sort(m_Piece.begin(), m_Piece.end(), [](const Piece& a, const Piece& b) { return a.obj < b.obj; }); m_PieceOf.clear(); for (size_t i = 0; i < m_Piece.size(); ++i) m_PieceOf[m_Piece[i].obj] = (int)i;
        std::unordered_set<uint8_t*> roots; for (const Piece& p : m_Piece) if (p.root) roots.insert(p.root);
        for (Found& l : m_List) for (uint8_t* o = Owner(l.ref); o; o = Owner(o)) { if (roots.count(o)) { l.root = o; out.inside.insert(l.obj); break; } if (FaceSeh(o, Base() + kConditionType) != l.cond) break; }
        std::unordered_map<uint8_t*, int> size; for (const Found& l : m_List) if (l.root) ++size[l.root]; for (Found& l : m_List) if (l.root && size[l.root] > kMaxLists) { l.root = nullptr; ++loose; }
        for (Piece& p : m_Piece) {
            uint8_t* top = p.obj; bool ends = p.ends; int step = p.step; for (int g = 0; g < 8; ++g) { const Piece& q = m_Piece[m_PieceOf[top]]; if (!q.up || !m_PieceOf.count(q.up)) break; if (g) step = -1; ends = ends || q.ends; top = q.up; }
            p.line = LineOf(top); p.step = step; p.ends = ends; uint8_t* c = Get<uint8_t*>(p.obj + kIntelCond); if (!c) continue;
            const auto l = m_Of.find(c); if (l != m_Of.end() && !m_List[l->second].root) { m_List[l->second].root = p.root; Take(l->second, p); } else Follow(c, p, 0);
        }
        for (size_t i = 0; i < m_List.size(); ++i) {
            Found& l = m_List[i]; if (!l.root || l.node >= 0) continue; bool in = false; for (const Source& s : Row16(l.obj + kList)) { Thing t; if (s.cond && DescribeSeh(s.cond, t) && !Inside(t.ref, s.cond, l.root)) in = true; }
            if (!in) continue; const Piece* main = nullptr; for (const Piece& p : m_Piece) if (p.root == l.root && (!main || Row16(p.obj + kSteps).size() > Row16(main->obj + kSteps).size())) main = &p; if (!main) continue;
            m_Line = main->line; if (!HasSetting(Plan(l.cond, l.root, true, 0))) Take((int)i, *main);
        }
        for (size_t i = 0; i < m_List.size(); ++i) {
            const uint8_t* const none = nullptr; Found& l = m_List[i]; if (l.node >= 0 || l.root != none || std::find(std::begin(kTogether), std::end(kTogether), EntityId(l.ref)) == std::end(kTogether)) continue;
            Line n; n.key = Fold(Place(l.ref)); out.table.lines.push_back(n); out.story.push_back(nullptr); out.id.push_back(EntityId(l.ref)); Take((int)i, Piece{ nullptr, l.ref, nullptr, nullptr, -1, false, (int)out.table.lines.size() - 1 });
            FileLog("[GL-STORY] list %016llx of this level counts what both players have together", (unsigned long long)EntityId(l.ref));
        }
        Table& t = out.table; std::unordered_map<uint32_t, int> used;
        for (size_t i = 0; i < t.nodes.size(); ++i) {
            Node& n = t.nodes[i]; Found& l = m_List[m_Taken[i]]; m_Line = n.line; n.plan = Plan(l.cond, l.root, true, 0); n.direct = false; for (const Expr& k : n.plan.kids) if (k.outside) n.direct = true;
            if (!used.emplace(n.key, (int)i).second) { ++clash; n.key ^= 0x5bd1e995u + (uint32_t)i; } out.list.push_back({ l.obj, l.signal }); out.nodeOf[l.obj] = (int)i;
        }
        for (size_t i = 0; i < t.nodes.size(); ++i) { const auto c = m_CondOf.find(m_List[m_Taken[i]].cond); if (c != m_CondOf.end()) t.nodes[i].cond = c->second; }
        for (const Piece& p : m_Piece) { out.pieces.insert(p.obj); if (uint8_t* c = Get<uint8_t*>(p.obj + kIntelCond)) out.wanted.insert(c); } out.roots = std::move(roots);
        out.last.assign(t.nodes.size(), 0); return true;
    }
private:
    std::vector<Found> m_List; std::unordered_map<uint8_t*, int> m_Of; std::vector<Piece> m_Piece; std::unordered_map<uint8_t*, int> m_PieceOf, m_LineOf, m_CondOf; std::vector<int> m_Taken; std::unordered_map<uint32_t, int> m_KeyOf; int m_Line = 0;
    int Add(uint8_t* intel) {
        if (!intel || Get<uint8_t*>(intel) != Base() + kIntel || Get<int>(intel + kIntelType) == kSpeech) return -1; const auto f = m_PieceOf.find(intel); if (f != m_PieceOf.end()) return f->second;
        Thing t; if (!DescribeSeh(intel + 0x60, t) || t.obj != intel) return -1; m_Piece.push_back({ intel, t.ref, Owner(t.ref), nullptr, -1, false, -1 }); return m_PieceOf[intel] = (int)m_Piece.size() - 1;
    }
    int LineOf(uint8_t* intel) {
        const auto f = m_LineOf.find(intel); if (f != m_LineOf.end()) return f->second; const Piece& p = m_Piece[m_PieceOf[intel]]; Line l; l.key = Fold(Place(p.ref)); out.table.lines.push_back(l); out.story.push_back(intel); out.id.push_back(p.root ? EntityId(p.root) : EntityId(p.ref)); return m_LineOf[intel] = (int)out.table.lines.size() - 1;
    }
    void Take(int list, const Piece& p) {
        Found& l = m_List[list]; if (l.node >= 0) return; Node n; n.line = p.line; n.stage = p.ends ? -1 : p.step; n.ends = p.ends; n.key = Fold(Mix(Mix(0x4c49535453ull, out.table.lines[p.line].key), Place(l.ref)));
        l.node = (int)out.table.nodes.size(); out.table.nodes.push_back(std::move(n)); m_Taken.push_back(list); for (const Source& s : Row16(l.obj + kList)) if (s.cond) Follow(s.cond, p, 1);
    }
    void Follow(uint8_t* cond, const Piece& p, int depth) {
        if (depth > 12) return; const auto f = m_Of.find(cond); if (f != m_Of.end()) { if (m_List[f->second].root == p.root) Take(f->second, p); return; }
        const uint8_t* vt = Get<uint8_t*>(cond); if (vt != Base() + kCondNot && vt != Base() + kCondGet) return; Thing t; if (!DescribeSeh(cond, t) || !Inside(t.ref, cond, p.root)) return;
        if (uint8_t* c = Get<uint8_t*>(cond + 0x18)) Follow(c, p, depth + 1);
    }
    int CondOf(uint8_t* cond) { const auto f = m_CondOf.find(cond); if (f != m_CondOf.end()) return f->second; out.cond.push_back({ cond, Get<void*>(cond), ListedSeh(cond) }); return m_CondOf[cond] = (int)out.cond.size() - 1; }
    static Expr Never() { Expr e; e.op = Op::List; e.mode = Mode::Any; return e; }
    Expr Plan(uint8_t* cond, uint8_t* root, bool top, int depth) {
        Thing t; if (!cond) return Never(); if (!DescribeSeh(cond, t)) { ++unknown; Expr e; e.ref = CondOf(cond); e.who = Who::Own; return e; }
        const uint8_t* vt = Get<uint8_t*>(cond); const uint8_t* b = Base(); Expr e; e.outside = !top && !Inside(t.ref, cond, root);
        const auto l = m_Of.find(cond); if (!top && l != m_Of.end() && m_List[l->second].root) { e.op = Op::Stored; e.ref = CondOf(cond); return e; }
        if ((vt == b + kCondOperation || vt == b + kCondSignal) && depth < 10) {
            uint8_t* o = cond - 0x18; e.op = Op::List; e.mode = (Mode)Get<int>(o + kMode); e.ifEmpty = Get<uint8_t>(o + kEmpty) != 0; for (const Source& s : Row16(o + kList)) if (s.cond) e.kids.push_back(Plan(s.cond, root, false, depth + 1)); return e;
        }
        if ((vt == b + kCondNot || vt == b + kCondGet) && depth < 10) { uint8_t* c = Get<uint8_t*>(cond + 0x18); if (!c) { Expr n = Never(); n.outside = e.outside; return n; } e.op = vt == b + kCondNot ? Op::Not : Op::Pass; e.kids.push_back(Plan(c, root, false, depth + 1)); return e; }
        e.op = Op::Leaf; e.ref = CondOf(cond); e.who = Looks(t.type); e.key = Fold(Mix(Mix(0x434f4e44ull, out.table.lines[m_Line].key), Place(t.ref)));
        const auto k = m_KeyOf.emplace(e.key, e.ref); if (!k.second && k.first->second != e.ref) { ++clash; e.who = Who::Own; } if (e.who == Who::Hero) ++hero; return e;
    }
};

struct Bulb { uint8_t* obj; uint32_t key; bool own, taken; };
std::vector<Bulb> g_Bulbs;
uint8_t* RefSeh(uint8_t* obj) { if (!InGame(VtOf(obj))) return nullptr; __try { if ((uint8_t*)(*(void***)obj)[5] != Base() + kEntityOf) return nullptr; void* r = nullptr; ((void* (*)(void*, void**))(*(void***)obj)[5])(obj, &r); return (uint8_t*)r; } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; } }
int RevealSeh(uint8_t* o) {
    __try { if (*(uint8_t**)o != Base() + kReveal) return -1; if (o[kRevealState] & kRevealed) return 0; o[kRevealState] |= kRevealed; ((void (*)(uint8_t*))(Base() + kRing))(o + kRevealRing); return 1; } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
void FindBulbs() {
    std::vector<Bulb> now; for (const Heard& h : g_Last) if (h.what == What::Reveal) {
        uint8_t* r = RefSeh(h.obj); if (!r) continue; Bulb b{ h.obj, Fold(Mix(0x42554c42ull, Place(r))), false, false }; for (const Bulb& o : g_Bulbs) if (o.key == b.key) { b.own = o.own; b.taken = o.taken; } now.push_back(b);
    }
    if (now.size() != g_Bulbs.size()) FileLog("[GL-STORY] this level has %zu light bulbs", now.size()); g_Bulbs = std::move(now);
}
void Bulbs(std::vector<uint32_t>& all) {
    if (g_Bulbs.empty()) return;
    for (Bulb& b : g_Bulbs) {
        if (Get<uint8_t*>(b.obj) != Base() + kReveal) continue; uint8_t* c = Get<uint8_t*>(b.obj + kRevealedCond); const bool own = c && AskSeh(c, Get<void*>(c));
        if (own && !b.own) FileLog("[GL-STORY] light bulb %08x: seen by this player%s", b.key, g_Set.table.PeerHas(b.key) ? ", the other one had it already" : "");
        b.own = own; if (own) all.push_back(b.key); else if (g_Set.table.PeerHas(b.key)) { const int r = RevealSeh(b.obj); if (r && !b.taken) { b.taken = true; FileLog("[GL-STORY] light bulb %08x: the other player has seen it, gone here too%s", b.key, r < 0 ? " (FAULT)" : ""); } }
    }
    std::sort(all.begin(), all.end()); all.erase(std::unique(all.begin(), all.end()), all.end());
}

uint64_t RowPrint(uint64_t h, const uint8_t* row) { Source s[256]; const int n = Items(row, s, 256); for (int i = 0; i < n; ++i) h = Mix(Mix(h, (uint64_t)s[i].ref), (uint64_t)s[i].cond); return Mix(h, (uint64_t)n); }
uint64_t Rows(const Set& s) {
    uint64_t h = 1469598103934665603ull; for (const ListObj& l : s.list) h = Mix(RowPrint(h, l.obj + kList), Get<uint32_t>(l.obj + kMode));
    for (const auto& p : s.pieces) { uint64_t one = Mix(Mix(Mix(1469598103934665603ull, (uint64_t)p), Get<uint64_t>(p + kIntelCond)), Get<uint64_t>(p + kIntelUp)); for (size_t r : { kSteps, kFinished, kDisabled, kFailed }) one = RowPrint(one, p + r); h += one; } return h;
}
bool Matters(const Heard& h, bool came) {
    if (h.what == What::Reveal) return false; if (!came) return g_Set.pieces.count(h.obj) || g_Set.nodeOf.count(h.obj) || g_Set.inside.count(h.obj); if (h.what == What::Intel) return Get<int>(h.obj + kIntelType) != kSpeech;
    uint8_t* const c = h.obj + 0x18; Thing t; if (g_Set.wanted.count(c)) return true; if (!DescribeSeh(c, t)) return false; if (std::find(std::begin(kTogether), std::end(kTogether), EntityId(t.ref)) != std::end(kTogether)) return true;
    for (uint8_t* o = Owner(t.ref); o; o = Owner(o)) { if (g_Set.roots.count(o)) return true; if (FaceSeh(o, Base() + kConditionType) != c) return false; } return false;
}
void Build(uint64_t now) {
    FindBulbs();
    const double t0 = Ms(); Builder b; if (!b.Run(g_Last)) { if (g_Built) FileLog("[GL-STORY] no mission stories or intel in this level any more"); g_Set = Set{}; g_Set.rows = Rows(g_Set); g_Built = true; return; }
    Set& s = b.out; s.table.Finish(s.cond.size(), now, [&](int i) { return Get<uint8_t>(s.list[i].obj + kValue) != 0; }); s.table.TakeOver(g_Set.table); s.table.linked = g_Active; for (size_t i = 0; i < s.list.size(); ++i) s.last[i] = Get<uint8_t>(s.list[i].obj + kValue) != 0;
    s.rows = Rows(s); g_Set = std::move(b.out); g_Again.clear(); for (const auto& [k, r] : g_PeerRank) g_Set.table.PeerRank(k, r, g_Again); g_Set.table.All(g_Again); g_Built = true; ++g_Builds; g_FullAt = 0; const double ms = Ms() - t0; if (ms > g_WorstMs) g_WorstMs = ms;
    size_t steps = 0, judged = 0; for (uint8_t* p : g_Set.story) if (p && !Row16(p + kSteps).empty()) ++steps; for (const Node& n : g_Set.table.nodes) judged += n.judged;
    FileLog("[GL-STORY] this level: %zu mission stories, %zu other pieces of intel, %zu condition lists (%zu compared as a whole), %zu conditions, %u about a player, %u keys used twice, %u without a name, %u lists outside a template, print %08x, %.1f ms", steps, g_Set.table.lines.size() - steps, g_Set.table.nodes.size(), judged, g_Set.cond.size(), b.hero, b.clash, b.unknown, b.loose, g_Set.table.Print(), ms);
}
void Look(uint64_t now) {
    const uint32_t count = Get<uint32_t>(Base() + kRegistry + 8);
    if (!g_Walking) { if (g_Built && !g_Again1 && count == g_Count) return; if (now < g_WalkAt) return; g_Walking = true; g_Again1 = false; g_At = 0; g_Count = count; g_Found.clear(); }
    static Heard found[8192]; int n = 0; g_At = WalkSeh(g_At, kPerFrame, found, 8192, n); if (g_At == kBroken) { g_Walking = false; g_Again1 = true; g_WalkAt = now + 500; return; } g_Found.insert(g_Found.end(), found, found + n); if (g_At) return;
    g_Walking = false; g_WalkAt = now + kRescanMs; std::sort(g_Found.begin(), g_Found.end()); g_Found.erase(std::unique(g_Found.begin(), g_Found.end()), g_Found.end());
    size_t came = 0, went = 0; const uint32_t gone = g_Gone;
    if (g_Built && !g_Gone) {
        const bool same = Rows(g_Set) == g_Set.rows; if (g_Found == g_Last && same) return; std::vector<Heard> in, out; std::set_difference(g_Found.begin(), g_Found.end(), g_Last.begin(), g_Last.end(), std::back_inserter(in)); std::set_difference(g_Last.begin(), g_Last.end(), g_Found.begin(), g_Found.end(), std::back_inserter(out));
        bool bulbs = false; for (const Heard& h : in) { came += Matters(h, true); bulbs = bulbs || h.what == What::Reveal; } for (const Heard& h : out) { went += Matters(h, false); bulbs = bulbs || h.what == What::Reveal; }
        g_Last = g_Found; if (!came && !went && same) { ++g_Passed; for (Cond& c : g_Set.cond) if (!c.heard && !c.gone) c.heard = ListedSeh(c.cond); if (bulbs) FindBulbs(); return; }
    }
    if (g_Built) FileLog("[GL-STORY] the stories changed: %zu parts came, %zu went, %u conditions gone", came, went, gone);
    g_Last = g_Found; g_Gone = 0; Build(now);
}

uint8_t* ShownNow() { uint8_t* m = Base() + kStories; uint8_t* p = Get<uint8_t*>(m + 0x110); return Get<uint8_t*>(m + 0x108) && p && Get<uint8_t*>(p) == Base() + kIntel ? p : nullptr; }
uint32_t ShownKey() { uint8_t* p = ShownNow(); if (!p) return 0; for (size_t i = 0; i < g_Set.story.size(); ++i) if (g_Set.story[i] == p) return g_Set.table.lines[i].key; Thing t; return DescribeSeh(p + 0x60, t) ? Fold(Place(t.ref)) : 0; }
bool ShowSeh(uint8_t* story, bool on) { __try { ((ShowFn)(Base() + kShow))(story, on ? 1 : 0); return true; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
void Follow(uint64_t now) {
    const uint32_t k = ShownKey();
    if (k != g_Seen) { g_Seen = k; if (g_Show.OnLocal(k)) { g_ShowWait = false; FileLog("[GL-STORY] this player follows %s %08x now (change %u)", k ? "story" : "no story", k, g_Show.version); } }
    if (!g_ShowWait || now < g_ShowAt) return; g_ShowAt = now + 500; if (k == g_Show.key) { g_ShowWait = false; return; }
    uint8_t* story = nullptr; const bool on = g_Show.key != 0; if (!on) story = ShownNow(); else for (size_t i = 0; i < g_Set.story.size(); ++i) if (g_Set.table.lines[i].key == g_Show.key) story = g_Set.story[i];
    if (!story || Get<uint8_t*>(story) != Base() + kIntel || (on && !(Get<uint32_t>(story + kIntelFlags) & 1))) { if (!g_ShowSaid) { g_ShowSaid = true; FileLog("[GL-STORY] the other player follows story %08x: %s here so far", g_Show.key, story ? "not available" : "not known"); } return; }
    const bool ok = ShowSeh(story, on); g_Seen = ShownKey(); g_ShowWait = g_Seen != g_Show.key; if (!g_ShowWait) g_ShowSaid = false; FileLog("[GL-STORY] shown here as in the other game: %s %08x%s", on ? "story" : "no story", g_Show.key, !ok ? " (FAULT)" : g_ShowWait ? " (the game did not take it yet)" : "");
}

void Steps() {
    Table& t = g_Set.table;
    for (size_t i = 0; i < g_Set.story.size(); ++i) {
        uint8_t* s = g_Set.story[i]; if (Get<uint8_t*>(s) != Base() + kIntel) continue; uint8_t* now = Get<uint8_t*>(s + kIntelNow); int at = -1; bool ended = false;
        if (now) { const std::vector<Source> steps = Row16(s + kSteps); for (size_t k = 0; k < steps.size(); ++k) if (steps[k].cond == now) at = (int)k; if (at < 0) { for (const Source& x : Row16(s + kFinished)) if (x.cond == now) at = 1000; for (size_t r : { kDisabled, kFailed }) for (const Source& x : Row16(s + r)) if (x.cond == now) ended = true; if (ended) at = t.lines[i].current; } }
        const Line& l = t.lines[i]; const int was = l.current, rank = l.rank; const bool wasEnded = l.ended; t.Stage((int)i, at, ended, g_Again);
        if ((at != was || ended != wasEnded) && g_Logged < 400) { ++g_Logged; FileLog("[GL-STORY] story %08x (entity %016llx): step %d -> %d%s, finished alone here %d%s, there %d", l.key, (unsigned long long)g_Set.id[i], was, at, ended ? ", FAILED or closed" : at == 1000 ? ", COMPLETE" : "", l.rank, l.rank != rank ? " (new)" : "", l.peerRank); }
    }
}
void Tell(const std::vector<uint32_t>& all, uint64_t now, const StorySendFn& send) {
    const bool full = now >= g_FullAt; std::vector<uint32_t> on, off; std::vector<StoryRank> ranks;
    if (full) on = all; else { std::set_difference(all.begin(), all.end(), g_Sent.begin(), g_Sent.end(), std::back_inserter(on)); std::set_difference(g_Sent.begin(), g_Sent.end(), all.begin(), all.end(), std::back_inserter(off)); }
    for (const Line& l : g_Set.table.lines) { const auto r = g_SentRank.find(l.key); if (l.rank && (full || r == g_SentRank.end() || r->second != l.rank)) { StoryRank x{}; x.Key = l.key; x.Rank = (uint8_t)(l.rank > 250 ? 250 : l.rank); ranks.push_back(x); g_SentRank[l.key] = l.rank; } }
    if (!full && on.empty() && off.empty() && ranks.empty() && g_ShowSent == g_Show.version) return;
    if (on.size() > 60000 || off.size() > 60000) return; StoryStateHeader h{}; h.Seq = ++g_Seq; h.Print = g_Set.table.Print(); h.ShowVersion = g_Show.version; h.ShowKey = g_Show.key; h.On = (uint16_t)on.size(); h.Off = (uint16_t)off.size(); h.Ranks = (uint16_t)ranks.size(); h.Full = full;
    std::vector<uint8_t> b(sizeof h + 4 * (on.size() + off.size()) + sizeof(StoryRank) * ranks.size()); uint8_t* p = b.data(); auto put = [&](const void* d, size_t n) { if (n) std::memcpy(p, d, n); p += n; }; put(&h, sizeof h); put(on.data(), 4 * on.size()); put(off.data(), 4 * off.size()); put(ranks.data(), sizeof(StoryRank) * ranks.size());
    send(PacketType::StoryState, b.data(), b.size(), true); ++g_Tx; g_Sent = all; g_ShowSent = g_Show.version; if (full) g_FullAt = now + kFullMs;
}
}

void InstallStorySync() {
    o_Operation = (WorkFn)InstallNearHook(kOperation, kOperationPro, sizeof kOperationPro, (void*)&H_Operation); o_Signal = (WorkFn)InstallNearHook(kSignal, kSignalPro, sizeof kSignalPro, (void*)&H_Signal);
    g_Ready = o_Operation && o_Signal;
    FileLog("[GL-STORY] mission stories, equal in both games: %s (condition lists exe+0x%X %s, exe+0x%X %s)", g_Ready ? "ready" : "NOT ACTIVE", kOperation, o_Operation ? "hooked" : "prologue MISMATCH", kSignal, o_Signal ? "hooked" : "prologue MISMATCH");
}
void StoryTick(bool active, bool host, uint64_t now, const StorySendFn& send) {
    if (!g_Ready) return; g_Thread = GetCurrentThreadId(); g_Host = host;
    if (!active && !g_Built) { g_Active = false; return; }
    if (active != g_Active) { g_Active = active; g_Set.table.linked = active; g_Set.table.All(g_Again); g_FullAt = 0; if (g_Built) FileLog("[GL-STORY] %s", active ? "the other game is there" : "the other game is gone: its last word stays, this game decides alone"); }
    Look(now); if (!g_Built) return; Steps();
    if (now >= g_LookAt) {
        g_LookAt = now + kLookMs; for (Cond& c : g_Set.cond) if (c.heard && !c.gone && !ListedSeh(c.cond)) { c.gone = true; ++g_Gone; g_Again1 = true; }
        std::vector<uint32_t> all = g_Set.table.Poll(Own, g_Again); Bulbs(all); for (size_t i = 0; i < g_Set.list.size(); ++i) if ((Get<uint8_t>(g_Set.list[i].obj + kValue) != 0) != (g_Set.last[i] != 0)) g_Again.push_back((int)i);
        Follow(now); if (active) Tell(all, now, send);
        if (active && g_PeerPrint && !g_PrintSaid && !g_Walking && g_Set.table.Print() != g_PeerPrint) { g_PrintSaid = true; FileLog("[GL-STORY] the stories are not set up the same in the two games yet: print %08x here, %08x there", g_Set.table.Print(), g_PeerPrint); }
    }
    if (!g_Again.empty()) { std::vector<int> again; again.swap(g_Again); WorkAgain(again); }
}
void StoryOnPacket(const uint8_t* body, size_t len) {
    StoryStateHeader h; if (!g_Ready || len < sizeof h) return; std::memcpy(&h, body, sizeof h); if (len != sizeof h + 4u * ((size_t)h.On + h.Off) + sizeof(StoryRank) * (size_t)h.Ranks) return; ++g_Rx;
    std::vector<uint32_t> on(h.On), off(h.Off); const uint8_t* p = body + sizeof h; if (h.On) std::memcpy(on.data(), p, 4u * h.On); p += 4u * h.On; if (h.Off) std::memcpy(off.data(), p, 4u * h.Off); p += 4u * h.Off;
    g_Set.table.Peer(h.Full != 0, on.data(), on.size(), off.data(), off.size(), g_Again);
    for (int i = 0; i < h.Ranks; ++i, p += sizeof(StoryRank)) { StoryRank r; std::memcpy(&r, p, sizeof r); g_PeerRank[r.Key] = r.Rank; g_Set.table.PeerRank(r.Key, r.Rank, g_Again); }
    if (h.Print != g_PeerPrint) { g_PeerPrint = h.Print; if (g_Built && h.Print == g_Set.table.Print()) { g_PrintSaid = false; FileLog("[GL-STORY] both games have the same stories and conditions (print %08x)", h.Print); } }
    if (g_Show.OnRemote(h.ShowVersion, h.ShowKey, !g_Host)) { g_ShowWait = true; g_ShowSaid = false; g_ShowAt = 0; }
}
void StoryOnClearScene() {
    if (g_Built) FileLog("[GL-STORY] clear scene: lists decided for both %u times, sent %u, received %u, set up %u times, left alone %u times", g_Forced, g_Tx, g_Rx, g_Builds, g_Passed);
    g_Bulbs.clear(); g_Set = Set{}; g_Built = g_Walking = g_Again1 = false; g_Found.clear(); g_Last.clear(); g_At = g_Count = 0; g_WalkAt = g_LookAt = g_FullAt = g_ShowAt = 0; g_Again.clear(); g_Sent.clear(); g_PeerRank.clear(); g_SentRank.clear(); g_Active = false;
    g_Show = Tracked{}; g_Seen = 0xffffffffu; g_ShowSent = 0; g_ShowWait = g_ShowSaid = g_PrintSaid = false; g_PeerPrint = g_Gone = g_Passed = g_Forced = g_Tx = g_Rx = g_Builds = g_Logged = 0; g_WorstMs = 0;
}
void StoryLogStats() {
    if (!g_Built) return; size_t gone = 0; for (const Cond& c : g_Set.cond) gone += c.gone;
    FileLog("[GL-STORY] stats: stories and intel %zu, lists %zu, conditions %zu (%zu gone), true there %zu, lists decided for both %u, sent %u, received %u, shown %08x (change %u), print %08x / %08x, longest set-up %.1f ms, on other threads %u", g_Set.table.lines.size(), g_Set.table.nodes.size(), g_Set.cond.size(), gone, g_Set.table.PeerTrue(), g_Forced, g_Tx, g_Rx, g_Show.key, g_Show.version, g_Set.table.Print(), g_PeerPrint, g_WorstMs, g_Elsewhere.load());
}
}
