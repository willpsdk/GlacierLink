#pragma once
#include <cstdint>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <vector>
#include "Hooks.h"
#include "Glacier/ZEntity.h"
#include "Glacier/ZObject.h"
#include "Packet.h"

namespace GL {
class GhostSync {
public:
    using SendFn = std::function<void(PacketType, const void*, size_t, bool)>;
    ~GhostSync();
    void Init();
    void OnClearScene();
    void Tick(bool p_Active, uint64_t p_NowUs, const SendFn& p_Send);
    void OnPacket(PacketType p_Type, const uint8_t* p_Body, size_t p_Len);
    void DrawUI();
    bool m_Enabled = false;
    bool m_IsHost = false;
    bool m_AutoCloseSync = true;
    bool m_SharedExit = true;
    bool m_ExitBoth = true;
    bool m_FullUse = true;
    void InstallUseGate();
    bool OnLocalUse(void* self, void* who, uint32_t how);
    bool OnLocalStart(void* self);
    const char* ExitText();
    bool ExitLeaving();
    uint32_t m_DoorTx = 0, m_DoorRx = 0, m_DoorApplied = 0, m_DoorUnresolved = 0, m_DoorEchoBlocked = 0, m_Doors = 0, m_IndexFaults = 0;
    bool m_IndexDone = false;
private:
    DECLARE_DETOUR_WITH_CONTEXT(GhostSync, bool, OnInPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data);
    DECLARE_DETOUR_WITH_CONTEXT(GhostSync, bool, OnOutPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data);
public:
    int Classify(const ZEntityRef& e);
private:
    void IndexStep(uint64_t now);
    void ExitStep(const SendFn& send);
    void DoorStatesTx(const SendFn& send);
    void DoorStatesRx(const uint8_t* b, size_t n);
    struct DoorCmp { uint64_t sinceUs = 0; uint8_t peer = 0; };
    std::unordered_map<uint64_t, DoorCmp> m_DoorCmp;
    std::unordered_map<uint64_t, uint64_t> m_HeroDoorUs;
    uint64_t m_StatesTxUs = 0, m_CmpLogUs = 0; uint32_t m_StatesSeq = 0;
    uint32_t m_CmpSame = 0, m_CmpDiff = 0, m_CmpFixed = 0, m_CmpMoving = 0, m_CmpMissing = 0, m_CmpHeld = 0;
    std::recursive_mutex m_Mx;
    std::unordered_map<const void*, int> m_TypeClass;
    std::unordered_map<uint64_t, ZEntityRef> m_DoorsByKey;
    std::unordered_map<const void*, uint64_t> m_DoorKeyByEnt;
    std::unordered_map<uint64_t, uint64_t> m_DoorSuppress;
    std::vector<PinEventPayload> m_OutDoor;
    std::unordered_map<uint64_t, int> m_DoorPendingOpen;
    std::unordered_map<uint64_t, int> m_DoorLocalState;
    std::unordered_map<uint64_t, int> m_DoorPendNpcClose;
    std::unordered_map<uint64_t, int> m_DoorLastDir;
    std::unordered_map<uint64_t, uint64_t> m_DoorReopenTxUs;
    uint32_t m_NpcDoorTx = 0, m_NpcDoorRx = 0;
    uint32_t m_DoorNativeOk = 0, m_DoorNativeFail = 0, m_DoorSkipSame = 0;
    std::vector<std::pair<void*, ZEntityRef>> m_Queue;
    size_t m_QueueHead = 0; uint64_t m_IndexStartUs = 0, m_SecStartUs = 0; uint32_t m_SecTx = 0;
    bool m_Active = false; uint64_t m_Visited = 0;
};
GhostSync& Ghost();
}
