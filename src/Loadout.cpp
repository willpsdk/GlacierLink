#include <WinSock2.h>
#include "Loadout.h"
#include "LoadoutLogic.h"
#include "FileLog.h"
#include "GameAddress.h"
#include "HeroTrace.h"
#include "ItemSync.h"
#include <Functions.h>
#include <Glacier/ZHitman5.h>
#include <Glacier/ZInventory.h>
#include <IModSDK.h>
#include <Windows.h>
#include <cstring>
#include <fstream>
#include <iterator>
namespace GL::LocalGhost { std::string ServerDir(); }
namespace GL {
namespace {
Loadout::Start g_Start; std::vector<std::string> g_Wanted;
const uint32_t kLobby = 0xb55b70_rva, kPlanning = 0xb57920_rva;
struct Site { uint32_t rva, at; };
bool KeepSlots(uint8_t* p) {
    const uint8_t was[] = { 0x83, 0xFA, 0x01, 0x75 }; DWORD old = 0;
    __try { if (std::memcmp(p, was, sizeof was)) return false; } __except (EXCEPTION_EXECUTE_HANDLER) { return false; }
    if (!VirtualProtect(p + 2, 1, PAGE_EXECUTE_READWRITE, &old)) return false;
    p[2] = 4; VirtualProtect(p + 2, 1, old, &old); FlushInstructionCache(GetCurrentProcess(), p, 4); return true;
}
std::string Short(const std::string& id) { return id.substr(0, 8); }
}
bool InstallLoadout() {
    uint8_t* b = (uint8_t*)GetModuleHandleA(nullptr); int done = 0;
    for (const Site s : { Site{ kLobby, 0x55 }, Site{ kPlanning, 0x87 } }) if (s.rva && KeepSlots(b + s.rva + s.at)) ++done;
    FileLog("[GL-LOAD] the lobby keeps all four loadout slots: %s", done == 2 ? "ready" : "MISMATCH, OFF"); return done == 2;
}
std::string GiveItem(const std::string& id) {
    const auto hero = SDK()->GetLocalPlayer(); if (!hero || !Functions::ZCharacterSubcontrollerInventory_CreateItem) return "no player";
    const auto who = hero.m_pInterfaceRef->m_pCharacter; const auto parts = who ? who.m_pInterfaceRef->m_rSubcontrollerContainer : TEntityRef<ZCharacterSubcontrollerContainer>(); if (!parts) return "no parts";
    for (auto& c : parts.m_pInterfaceRef->m_aReferencedControllers) {
        char name[96] = {}; if (c.m_pInterfaceRef) HeroTrace::RttiName(c.m_pInterfaceRef, name, sizeof name); if (!std::strstr(name, "SubcontrollerInventory")) continue;
        TArray<ZRepositoryID> none; const bool ok = Functions::ZCharacterSubcontrollerInventory_CreateItem->Call((ZCharacterSubcontrollerInventory*)c.m_pInterfaceRef, ZRepositoryID(id), "", none, ZCharacterSubcontrollerInventory::ECreateItemType::ECIT_SupportItem) != nullptr;
        return ok ? "ok" : "refused";
    }
    return "no inventory";
}
void LoadoutTick(bool playing) {
    const uint64_t ms = GetTickCount64(); std::map<std::string, int> carried;
    if (!g_Start.gaveMs && g_Start.Give(playing && ItemSyncCarried(carried), ms)) {
        std::ifstream f(LocalGhost::ServerDir() + "\\..\\gl-loadout", std::ios::binary);
        g_Wanted = Loadout::Read(std::string(std::istreambuf_iterator<char>(f), {}));
        const auto missing = Loadout::Missing(g_Wanted, carried);
        FileLog("[GL-LOAD] chosen in Planning: %zu items, %zu not carried yet", g_Wanted.size(), missing.size());
        for (const auto& id : missing) FileLog("[GL-LOAD] %s handed to the player: %s", Short(id).c_str(), GiveItem(id).c_str());
    }
    if (g_Start.Look(ms) && !g_Wanted.empty()) {
        if (!ItemSyncCarried(carried)) return;
        const auto missing = Loadout::Missing(g_Wanted, carried);
        FileLog("[GL-LOAD] carried now: %zu of %zu", g_Wanted.size() - missing.size(), g_Wanted.size());
        for (const auto& id : missing) FileLog("[GL-LOAD] %s is still not carried", Short(id).c_str());
    }
}
void LoadoutOnClearScene() { g_Start.Reset(); g_Wanted.clear(); }
}
