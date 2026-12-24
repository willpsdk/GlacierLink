#pragma once
#include <cstdint>
#include <functional>
#include <mutex>
#include <unordered_map>
#include <unordered_set>
#include <vector>
#include "Hooks.h"
#include "Glacier/ZEntity.h"
#include "Glacier/ZObject.h"
#include "Packet.h"

namespace GL {

class MissionParity {
public:
    using SendFn = std::function<void(PacketType, const void*, size_t, bool)>;
    ~MissionParity();
    void Init();
    void RegisterTrigger(const ZEntityRef* entity);
    void OnClearScene();
    void Tick(bool p_Active, bool p_IsHost, uint64_t p_NowUs, const SendFn& p_Send);
    void OnPacket(PacketType p_Type, const uint8_t* p_Body, size_t p_Len);
    void DrawUI();
    void LogStats();

    uint32_t m_PinTx = 0, m_PinRx = 0, m_PinApplied = 0, m_PinUnresolved = 0, m_PinEcho = 0, m_PinBlockedClient = 0;
    uint32_t m_Faults = 0, m_ZoneTx = 0, m_ZoneRx = 0;

private:
    DECLARE_DETOUR_WITH_CONTEXT(MissionParity, bool, OnOutPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data);
    DECLARE_DETOUR_WITH_CONTEXT(MissionParity, bool, OnInPin, ZEntityRef entity, uint32_t pinId, const ZObjectRef& data);

    static bool IsMissionPin(uint32_t pin);
    static bool IsObjectivePin(uint32_t pin);
    static const char* PinLabel(uint32_t pin);

    bool m_Active = false;
    bool m_IsHost = false;
    std::recursive_mutex m_Mx;
    std::unordered_map<uint64_t,ZEntityRef> m_Triggers;
    std::unordered_set<uint64_t> m_LocalInside, m_RemoteInside;
    std::unordered_map<uint64_t, ZEntityRef> m_ByKey;
    std::unordered_map<const void*, uint64_t> m_ByEnt;
    std::unordered_map<uint64_t, uint64_t> m_SuppressUntil;
    std::unordered_map<uint64_t, uint64_t> m_LocalObjUntil;
    std::vector<MissionPinPayload> m_Out;
    uint32_t m_LogPins = 0;
};

MissionParity& Parity();

}
