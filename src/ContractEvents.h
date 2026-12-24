#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>
#include "Hooks.h"
#include "Glacier/ZObject.h"
#include "ExitLogic.h"
#include "MissionSyncLogic.h"
#include "Packet.h"
#include "ScoreLogic.h"

namespace GL {

class ContractEvents {
public:
    using SendFn = std::function<void(PacketType, const void*, size_t, bool)>;
    ~ContractEvents();
    void Init();
    void OnClearScene();
    void Tick(bool p_Active, uint64_t p_NowMs, const SendFn& p_Send);
    void OnPacket(PacketType p_Type, const uint8_t* p_Body, size_t p_Len);
    bool Finished();
    void LogStats();
    void TheirBody(const char* p_Actor);
    void TheirCrowd();
    uint32_t m_PingMs = 0;
    int Send(uint8_t* p_Bus, ZDynamicObject* p_Event);
    std::string Report(const std::string& p_Name, const std::string& p_Json);
    static void Hand();
    void Take(uint8_t* p_Manager, uint32_t p_Index, ZDynamicObject* p_Event);

private:
    DECLARE_DETOUR_WITH_CONTEXT(ContractEvents, void, OnEventSent, ZAchievementManagerSimple* th, uint32_t eventIndex, const ZDynamicObject& event);
    struct Held { ZDynamicObject event; std::string name, value; uint8_t* bus = nullptr; };
    struct OnWay { std::string name, value; bool tell = false, fed = false, hand = false; std::vector<Mission::Guid> only; };
    struct Obj { uint64_t hereMs = 0, thereMs = 0; bool healed = false, reported = false; };
    int Give(uint8_t* p_Bus, ZDynamicObject* p_Event, const std::string& p_Name, const std::string& p_Value, bool p_Tell, const std::vector<Mission::Guid>* p_Only, bool p_Hand = false);
    void Release(Mission::Twins::Out& p_Out);
    void Queue(const std::string& p_Name, const std::string& p_Value, const std::vector<Mission::Guid>& p_Moved, bool p_Heal, bool p_Hand = false);

    std::mutex m_Mx;
    Mission::Twins m_Twins;
    Exit::End m_End;
    void ScoreStep(bool p_Active, uint64_t p_NowMs, std::vector<uint8_t>& p_Packet, std::string& p_Line);
    Score::Sheet m_Score; Score::Numbers m_ScoreTold, m_ScoreTheirs; std::string m_ScoreLine; uint64_t m_ScoreToldMs = 0, m_ScoreFileMs = 0; bool m_ScoreShared = false;
    std::unordered_map<uint32_t, OnWay> m_OnWay;
    std::unordered_map<std::string, Obj> m_Obj;
    std::unordered_map<std::string, std::vector<Mission::Event>> m_History;
    std::vector<std::vector<uint8_t>> m_OutEvents;
    std::vector<ObjectivePayload> m_OutObj;
    std::vector<MissionEndPayload> m_OutEnd;
    bool m_Active = false, m_Finished = false; uint64_t m_ActiveSince = 0;
    uint32_t m_Seq = 0, m_Events = 0, m_OfLevel = 0, m_Logged = 0, m_ObjTx = 0, m_ObjRx = 0, m_EndTx = 0, m_EndRx = 0, m_EvTx = 0, m_EvRx = 0, m_Missing = 0, m_Faults = 0, m_NoVictim = 0;
};

ContractEvents& Events();

}
