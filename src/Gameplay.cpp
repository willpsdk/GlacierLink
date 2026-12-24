#include "Gameplay.h"
#include "GameAddress.h"
#include "FileLog.h"
#include <Windows.h>

namespace GL {

static uint8_t* B() { return (uint8_t*)GetModuleHandleA(nullptr); }

int GameModeId() {
    __try {
        void* mode = *(void**)(B() + 0x31979a8_rva);
        if (!mode) return -1;
        void** vt = *(void***)mode;
        return ((int(__fastcall*)(void*))vt[0xa0 / 8])(mode);
    } __except (EXCEPTION_EXECUTE_HANDLER) { return -1; }
}
bool EnsureGameModeNormal() {
    __try {
        int id = GameModeId();
        if (id == 0) return true;
        if (id < 0) return false;
        ((void(__fastcall*)(void*, int))(B() + 0xf17f00_rva))(B() + 0x3197920_rva, 0);
        FileLog("[GL-VERIFY] SetGameMode(0) forced (was id=%d)", id);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        FileLog("[GL-VERIFY] SetGameMode SEH");
        return false;
    }
}

}
