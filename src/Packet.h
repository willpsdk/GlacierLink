#pragma once
#include <cstdint>
#include <cstring>

namespace GL {
constexpr uint32_t kMagic = 0x4B4C4C47;
constexpr uint16_t kVersion = 59;
enum class PacketType : uint8_t { Hello = 1, Transform = 2, Ping = 3, Pong = 4, Bye = 5,
    MapSelect = 10, Ready = 11, StartMission = 12,
    SceneState = 24, SceneLoad = 25, CutsceneSkip = 26,
    DoorPin = 40 ,
    MissionPin = 47 ,
    Objective = 50 ,
    MissionEnd = 51 ,
    PlayerState = 60 ,
    GhostShot = 61 ,
    ItemTaken = 62 ,
    ItemPlaced = 63 ,
    Revive = 64 ,
    NpcState = 65 ,
    ItemImpact = 66 ,
    NpcPose = 67 ,
    NpcContainer = 68 ,
    NpcCloset = 70 ,
    NpcSound = 71 ,
    NpcAct = 72 ,
    Score = 73 ,
    NpcSeq = 74 ,
    NpcOrder = 75 ,
    NpcWalk = 76 ,
    NpcAlert = 77 ,
    NpcTension = 78 ,
    NpcDumpRoot = 79 ,
    NpcBrain = 80 ,
    ItemStick = 83 ,
    ItemFuse = 99 ,
    NpcShot = 84 ,
    NpcBones = 85 ,
    LinkStats = 86 ,
    BreakImpact = 87 ,
    DoorStates = 88 ,
    ItemClaim = 89 ,
    NpcClaim = 90 ,
    LevelRestart = 91 ,
    Sequences = 92 ,
    CrowdDeath = 93 ,
    ItemClang = 94 ,
    NpcVoice = 95 ,
    MissionEvent = 96 ,
    StoryState = 97 ,
    NpcSeen = 98  };

#pragma pack(push, 1)
struct LinkStatsEntry { uint8_t Type; uint32_t Tx, Rx, TxRel; };
struct CrowdDeathPayload { uint64_t Crowd; uint32_t Seq; uint16_t Index, Age; uint8_t How, HaveHit, F160, F200; float Pos[3]; float A[12], B[22], C[12], D[7]; };
struct ItemClaimPayload { uint64_t Key; uint32_t Seq; uint8_t Kind, HaveRepo, Pad[2]; float Pos[3]; uint8_t Repo[16]; };
struct DoorStatesHeader { uint32_t Seq; uint16_t Count; uint8_t Part, Parts; };
struct DoorStateEntry { uint64_t Key; uint8_t Open; };
struct SequencesHeader { uint32_t Seq; uint16_t Count; uint8_t Part, Parts; };
struct SequenceEntry { uint64_t Key; uint32_t At, Whole; uint16_t Begins; uint8_t On, Pad; };
struct BreakImpactPayload { uint64_t Key; uint32_t Seq; uint8_t Type, Forced; uint16_t Shape; float Pos[3]; float Energy, Radius; float Push[3], Turn[3]; };
struct SceneStatePayload { uint64_t SceneHash; uint8_t Loaded; uint8_t Pad[3]; uint32_t Run; };
struct TransformPayload {
    float Pos[3];
    float XAxis[3], YAxis[3], ZAxis[3];
    float Speed = 0.f;
    uint64_t MovementFlags = 0;
    uint32_t LocomotionFlag = 0;
    float MoveLocal[2] = {0, 0};
    float Yaw = 0.f, YawRate = 0.f;
};
struct LevelSyncHdr { uint32_t LoadSeq; uint8_t HaveCtx; char ContractId[64]; char LocationId[48]; uint8_t Entrance[16]; uint8_t Disguise[16]; };
struct CutsceneSkipPayload { uint64_t SceneHash; uint32_t Seq; };
struct PingPayload { uint64_t EchoTimestampUs; };
struct MapSelectPayload { char Scene[160]; char ContractId[64]; };
struct ReadyPayload { uint8_t Ready; };
struct StartMissionPayload { char Scene[160]; char ContractId[64]; uint64_t SceneHash; uint32_t Seed; };
struct PinEventPayload { uint8_t Cat; uint8_t DataKind; uint64_t Key; uint32_t Pin; uint32_t Data; };
struct MissionPinPayload { uint64_t Key; uint32_t Pin; uint8_t Dir; uint8_t DataKind; uint8_t Pad[2]; uint32_t Data; };
struct ObjectivePayload { uint8_t Kind; uint8_t Pad[3]; uint32_t Seq; char Id[48]; };
struct MissionEventHeader { uint32_t Seq; uint8_t Moved, Flags; uint16_t TextLen; };
struct StoryStateHeader { uint32_t Seq, Print, ShowVersion, ShowKey; uint16_t On, Off, Ranks; uint8_t Full, Pad; };
struct StoryRank { uint32_t Key; uint8_t Rank, Pad[3]; };
struct ScoreHeader { uint16_t N[7]; uint8_t Done, Count; };
struct MissionEndPayload { uint8_t Reason; uint8_t Pad[3]; uint32_t ScoreHint; };
struct PlayerStatePayload { uint8_t Downed; uint8_t Pad[3]; uint32_t Seq; };
struct ItemTakenPayload { uint64_t Key; uint32_t Seq; uint32_t Picked; float Pos[3]; uint8_t Repo[16]; uint8_t HaveRepo; uint8_t Pad2[3]; };
struct ItemPlacedPayload { uint64_t Key; uint8_t Repo[16]; float Pos[3]; float Rot[9]; uint8_t Final; uint8_t Pad[3]; uint32_t Seq; };
struct RevivePayload { uint32_t Seq; };
struct NpcShotPayload { uint64_t Actor; uint8_t Repo[16]; float Muzzle[3]; float Target[3]; float Aim[12]; uint8_t HaveAim, HaveTarget, MayStartSound, Over; uint32_t Seq; };
struct NpcSeenHeader { uint32_t Seq; float Eye[3], Zoom; uint16_t Count; uint8_t Got, Lost; };
struct NpcBonesHeader { uint64_t Key; uint32_t Seq, Ms, Skeleton; uint8_t Part, Parts, Why, Flags; uint16_t Gap, From; };
struct ItemStickPayload { uint64_t Key; uint64_t Actor; float Off[12]; int32_t Bone; uint32_t Seq; };
struct ItemFusePayload { uint64_t Key; uint8_t Went, Npc, Blast, Pad[5]; float Pos[3], Rot[9]; uint8_t Repo[16]; };
struct ItemImpactPayload { uint64_t Key; float Pos[3]; uint32_t Seq; };
struct ItemClangPayload { uint64_t Key; uint32_t Seq; float Pos[3]; float Speed; uint8_t Type, ClassA, ClassB, Class; uint32_t Group, State, OtherGroup, OtherState; };
struct NpcContainerPayload { uint64_t ContainerKey; uint64_t ActorKey; uint8_t Kind; uint8_t Shown; uint8_t Pad[2]; uint32_t Seq; };
struct NpcSoundPayload { uint32_t Producer; uint32_t Seq; uint64_t Ref[4]; uint8_t Raw[0x48]; };
struct NpcSeqPayload { uint64_t Victim; float Mat[16]; float From[3];  float P7; uint8_t Kind; uint8_t P6; uint8_t P8; uint8_t HasMat; uint32_t Seq; uint32_t Caller; char A[128]; char B[128]; };
struct NpcActPayload { uint64_t Victim; uint32_t P2, P3, P6, P8, P9; uint8_t P7; uint8_t Pad[3]; uint32_t Seq; uint32_t Caller; };
struct NpcOrderPayload { uint64_t Key; uint8_t Params[0x28]; uint32_t Flag; uint32_t TypeId; uint32_t Seq; uint8_t Cls; uint8_t Pad[3]; };
struct NpcAlertPayload { uint64_t Key; uint32_t Seq; uint32_t TypeId; uint32_t Flag; uint32_t NameRva; uint8_t Cls; uint8_t Pad[3]; float Pos[4]; uint8_t Raw[0x80]; };
struct NpcTensionPayload { uint64_t Key; uint32_t Seq; int32_t Tension; };
struct NpcDumpRootPayload { uint64_t Key; uint32_t Seq; float Root[16]; };
struct NpcBrainHeader { uint8_t Count; uint8_t Pad[3]; uint32_t Seq; };
struct NpcBrainEntry { uint64_t Key; uint64_t Act; uint32_t Behaviour; uint8_t State; uint8_t Pad[3]; float Pos[3]; };
struct NpcWalkHeader { float Hero[3]; uint8_t Count; uint8_t Kind; uint8_t Pad[2]; uint32_t Seq; };
struct NpcVoiceHeader { uint8_t Count; uint8_t Pad[3]; uint32_t Seq; };
struct NpcVoiceEntry { uint64_t Key, Line; uint16_t Id, Age; uint8_t Kind, Steps; uint16_t Pad; uint16_t Step[12]; };
struct NpcClaimHeader { uint8_t Count; uint8_t Pad[3]; uint32_t Seq; };
struct NpcClaimEntry { uint64_t Key; uint8_t What; uint8_t Took; uint8_t Duty; uint8_t Pad; uint32_t Epoch; };
struct NpcOwnerEntry { uint64_t Key; uint8_t Client; uint32_t Epoch; };
struct NpcWalkEntry { uint64_t Key; float Pos[3]; float Rot[4]; uint32_t Speed; uint32_t Mode; uint8_t Loco; uint8_t PadW[3]; uint32_t Epoch; float Body[3]; };
struct NpcClosetPayload { uint64_t Key; uint8_t Kind; uint8_t Pad[3]; float Peek; uint32_t Seq; float Look; };
struct NpcPoseHeader { uint64_t Key; uint32_t Seq; uint8_t Count; uint8_t Final; uint8_t Pad[2]; };
struct NpcStatePayload { uint64_t Key; uint8_t State; uint8_t Pad[3]; float Pos[3]; uint32_t Seq; };
struct GhostShotPayload { uint8_t Repo[16]; float Muzzle[3]; float Dir[3]; float Aim[12]; uint8_t HaveAim; uint8_t MayStartSound; uint8_t HaveTarget; uint8_t Over; float Target[3]; uint32_t Seq; };
#pragma pack(pop)

inline uint32_t Fnv1a32(const char* s, size_t n) {
    uint32_t h = 2166136261u;
    for (size_t i = 0; i < n; ++i) { h ^= uint8_t(s[i]); h *= 16777619u; }
    return h;
}

inline uint64_t Fnv1a64Lower(const char* s, size_t n) {
    uint64_t h = 1469598103934665603ull;
    for (size_t i = 0; i < n; ++i) {
        char c = s[i];
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        h ^= uint8_t(c); h *= 1099511628211ull;
    }
    return h;
}

inline bool SceneBound(PacketType t) {
    switch (t) {
    case PacketType::Hello: case PacketType::Ping: case PacketType::Pong: case PacketType::Bye: case PacketType::MapSelect: case PacketType::Ready: case PacketType::StartMission:
    case PacketType::SceneState: case PacketType::SceneLoad: case PacketType::CutsceneSkip: case PacketType::LinkStats: case PacketType::LevelRestart: return false;
    default: return true;
    }
}
inline int PacketPriority(PacketType t) {
    switch (t) {
    case PacketType::NpcBrain: return 3;
    case PacketType::NpcBones: case PacketType::NpcPose: return 2;
    case PacketType::NpcWalk: case PacketType::ItemPlaced: case PacketType::NpcDumpRoot: return 1;
    default: return 0;
    }
}
}
