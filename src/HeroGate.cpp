#include "HeroGate.h"
#include "HeroGateLogic.h"
#include "EntityKey.h"
#include "FileLog.h"
#include "Globals.h"
#include "ItemSync.h"
#include "SceneShare.h"
#include <Windows.h>
#include <Glacier/EntityFactory.h>
#include <Glacier/Reflection.h>
#include <Glacier/ZTypeRegistry.h>
#include <array>
#include <mutex>
#include <string_view>
#include <utility>

namespace GL {
namespace {
using namespace HeroGate;
using CommandFn = void* (*)(void*, void*, void*, void*);
CommandFn g_Real[kCount] = {};
std::array<std::pair<const uint8_t*, const uint8_t*>, kCount> g_Tables = {};
std::mutex g_Mx; Owners g_Owners; uint32_t g_Held[kCount] = {}; int g_Lines = 0;

bool RefSeh(void* self, ZEntityRef* out) { __try { return EntityOf(self, *out); } __except (EXCEPTION_EXECUTE_HANDLER) { return false; } }
int UpSeh(const ZEntityRef& e, Up (&up)[12]) {
    int n = 0;
    __try {
        ZEntityRef c = e;
        for (; n < 12; ++n) {
            c = c.GetLogicalParent(); if (!c) break;
            const auto* t = c->GetType(); auto* f = c.GetBlueprintFactory();
            up[n] = { t ? t->m_nEntityID : 0, f ? (int64_t)f->GetSubEntitiesCount() : 0, c.GetEntity() };
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return n;
}
const void* Piece(const ZEntityRef& e) { Up up[12]; return PieceOf(up, UpSeh(e, up)); }
bool ItemOfSeh(const uint8_t* self, ZEntityRef* out) {
    __try { const uint64_t* h = *(const uint64_t* const*)(self + 0x38); if (!h || !*h) return false; *(uint64_t*)out = *h; return true; }
    __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
bool TheirsLate(void* self) {
    const uint64_t now = GetTickCount64();
    { std::lock_guard l(g_Mx); if (!g_Owners.Any(now)) return false; }
    ZEntityRef e; if (!RefSeh(self, &e)) return false;
    const void* p = Piece(e); std::lock_guard l(g_Mx); return g_Owners.Theirs(p, now);
}
bool Hold(size_t i, void* self) {
    const Command& c = kCommands[i]; const bool now = GhostApplying() || SceneTheirsRunning();
    if (!now && !(Late(c.what) && TheirsLate(self))) return false;
    ZEntityRef item; if (c.what == What::Pickup && ItemOfSeh((const uint8_t*)self, &item)) ItemSyncOthersPickup(item);
    std::lock_guard l(g_Mx); ++g_Held[i];
    if (g_Lines++ < 200) FileLog("[GL-OWNBODY] %s.%s came from the other player's action%s: this player is left alone", c.type, c.pin, now ? "" : ", a little later");
    return true;
}
template <size_t I> void* Gate(void* self, void* a, void* b, void* c) { return Hold(I, self) ? nullptr : g_Real[I](self, a, b, c); }
template <size_t... I> constexpr std::array<CommandFn, sizeof...(I)> Gates(std::index_sequence<I...>) { return { &Gate<I>... }; }
constexpr auto kGates = Gates(std::make_index_sequence<kCount>{});

const IClassType* ClassSeh(const char* name) {
    __try {
        auto* reg = Globals::TypeRegistry ? *Globals::TypeRegistry : nullptr; if (!reg) return nullptr;
        const auto* id = reg->GetTypeID(ZString(std::string_view(name))); const auto* t = id ? id->GetTypeInfo() : nullptr;
        return t && t->IsClass() && t->pszTypeName && !std::strcmp(t->pszTypeName, name) ? (const IClassType*)t : nullptr;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return nullptr; }
}
bool InGame(const void* p) {
    MEMORY_BASIC_INFORMATION m{}; return p && VirtualQuery(p, &m, sizeof m) && m.AllocationBase == (void*)GetModuleHandleA(nullptr) && (m.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY));
}
bool PatchSeh(const IClassType* c, uint32_t pin, size_t i) {
    __try {
        for (uint16_t k = 0; k < c->m_nInputPins; ++k) {
            if (c->m_pInputPins[k].m_nPinID != pin) continue;
            void** slot = (void**)&c->m_pInputPins[k].m_InputPinInfo.m_functor.func.__pfn; if (!InGame(*slot)) return false;
            DWORD old; if (!VirtualProtect(slot, sizeof *slot, PAGE_READWRITE, &old)) return false;
            g_Real[i] = (CommandFn)*slot; InterlockedExchangePointer(slot, (void*)kGates[i]); DWORD was; VirtualProtect(slot, sizeof *slot, old, &was); return true;
        }
    } __except (EXCEPTION_EXECUTE_HANDLER) {}
    return false;
}
}

bool InstallHeroGate(bool on) {
    if (!on) { FileLog("[GL-OWNBODY] off: the other player's actions can move this player"); return false; }
    size_t ok = 0;
    for (size_t i = 0; i < kCount; ++i) {
        if (g_Real[i]) { ++ok; continue; }
        const IClassType* c = ClassSeh(kCommands[i].type);
        if (c) g_Tables[i] = { (const uint8_t*)c->m_pInputPins, (const uint8_t*)(c->m_pInputPins + c->m_nInputPins) };
        if (c && PatchSeh(c, Pin(kCommands[i].pin), i)) ++ok; else FileLog("[GL-OWNBODY] %s.%s: NOT FOUND in this game", kCommands[i].type, kCommands[i].pin);
    }
    FileLog("[GL-OWNBODY] what the other player's actions do to their body, clothes, hands and pockets stays theirs: %zu of %zu commands", ok, kCount);
    return ok == kCount;
}
void HeroGateUsed(const ZEntityRef& prompt, bool theirs) {
    const void* p = Piece(prompt); std::lock_guard l(g_Mx); g_Owners.Used(p, theirs, GetTickCount64());
}
bool HeroGateOnly(const ZEntityRef& source) {
    __try {
        const auto* t = source ? source->GetType() : nullptr; const uint64_t* v = t ? *(const uint64_t* const*)((const uint8_t*)t + 0x40) : nullptr; if (!v) return false;
        const bool here = (v[2] >> 62) & 1; const uint8_t* b = here ? (const uint8_t*)v : (const uint8_t*)v[0]; const uint8_t* e = here ? b + (v[2] & 0xff) * 0x28 : (const uint8_t*)v[1];
        if (!b || e <= b || (size_t)(e - b) > 0x28 * 512) return false;
        for (; b < e; b += 0x28) {
            const uint8_t* info = *(const uint8_t* const*)(b + 8); bool own = false;
            for (const auto& r : g_Tables) if (info >= r.first && info < r.second) own = true;
            if (!own) return false;
        }
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
}
void HeroGateClear() {
    std::lock_guard l(g_Mx); g_Owners.Clear(); g_Lines = 0;
    for (size_t i = 0; i < kCount; ++i) if (g_Held[i]) { FileLog("[GL-OWNBODY] clear scene: %s.%s kept away from this player %u times", kCommands[i].type, kCommands[i].pin, g_Held[i]); g_Held[i] = 0; }
}
}
