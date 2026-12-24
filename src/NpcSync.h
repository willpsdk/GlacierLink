#pragma once
#include <string>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <vector>
#include "Packet.h"
class ZEntityRef;

namespace GL {
using NpcSendFn = std::function<void(PacketType, const void*, size_t, bool)>;
void NpcSyncTick(bool active, uint64_t nowUs, const NpcSendFn& send);
uint64_t NpcSyncWrong(uint64_t key, const void*& place);
std::string NpcSyncTell(uint64_t key);
void NpcSyncOnPacket(const uint8_t* body, size_t len);
void NpcSyncOnPose(const uint8_t* body, size_t len);
void NpcSyncOnContainer(const uint8_t* body, size_t len);
void NpcSyncQueueContainer(int kind, void* mv);
void NpcSyncInstallContainerRegistry();
void NpcSyncInstallNoise();
void NpcSyncTouched(void* actor, bool hands, const char* what, bool held = false);
void NpcSyncSeqStarting(uintptr_t retAddr, void* victim);
void NpcSyncOnClaim(const uint8_t* body, size_t len);
bool NpcSyncShown(const void* actor);
bool NpcSyncIconQuiet(const void* actor);
bool NpcSyncShownSlot(const void* actor);
uint64_t NpcSyncOwnActionMs();
bool NpcSyncPeerCaused(const void* actor);
bool NpcSyncRunsNearby(const float at[3], float radius);
void NpcSyncOnCloset(const uint8_t* body, size_t len);
void NpcSyncLeavingCloset();
void NpcSyncLocalCrime();
void NpcSyncLocalThrow();
void NpcSyncPeerDowned(bool down);
bool NpcSyncBlockHeroHide(void* hero, uintptr_t retAddr);
void NpcSyncOnSound(const uint8_t* body, size_t len);
void NpcSyncOnAct(const uint8_t* body, size_t len);
void NpcSyncQueueAct(uintptr_t retAddr, void* victim, uint32_t p2, uint32_t p3, uint32_t p6, uint8_t p7, uint32_t p8, uint32_t p9);
void NpcSyncOnSeq(const uint8_t* body, size_t len);
void NpcSyncQueueSeqStart(uintptr_t retAddr, void* victim, void** handlePtr, const void* nameA, const void* nameB, uint8_t p6, float p7, uint8_t p8);
void NpcSyncQueueSeqEnd(uintptr_t retAddr, void* victim);
void NpcSyncQueueSeqBeat(void* victim, const char* eventName, const char* endName);
void* NpcCallSeqStart(void* victim, const char* a, const char* b, uint8_t p6, float p7, uint8_t p8);
bool NpcCallDumpBodyPrep(void* actor, void* container, uint64_t containerRef);
void NpcSyncNoteDumpRoot(void* actor, const float* root);
void NpcSyncOnDumpRoot(const uint8_t* body, size_t len);
bool NpcCallSeqEnd(void* victim);
bool NpcCallSeqFinish(void* actor);
void* LocalHeroObj();
bool LocalHeroWorldPos(float out[3]);
bool NpcCallSeqEvent(void* seq, const char* name);
bool NpcCallStruggleBlend(void* actor, float blend);
void NpcSeqRelease(void* seq);
bool NpcCallSeqPost(void* actor);
bool NpcHookInstalled(uint32_t rva);
bool NpcCallVictimAct(void* victim, const NpcActPayload& p);
bool NpcCallFighting(const void* victim);
bool NpcCallEndFight(const void* victim);
bool NpcSyncIsPeerDragged(const void* actor);
bool NpcSyncIsPeerDraggedRef(uint64_t entityRef);
bool NpcSyncPeerDragNear(float radius);
void NpcSyncQueueSound(uintptr_t retAddr, void* producer, const void* ev);
void NpcSyncOnEntity(void* zEntityRefPtr);
void NpcSyncQueueOrder(void* member, void* order, uint32_t flag);
bool NpcSyncYieldOrder(void* member, void* order);
bool NpcSyncNoteTension(void* actor, int tension);
void NpcSyncOnTension(const uint8_t* body, size_t len);
void NpcSyncOnShot(const uint8_t* body, size_t len); void NpcSyncQueueShot(const NpcShotPayload& p);
bool NpcCallHeroFighting();
int NpcCallExpireFight(void* actor);
void NpcSyncOnOrder(const uint8_t* body, size_t len);
void NpcSyncSetAuthority(bool authority);
void NpcSyncSetShown(int n);
void NpcSyncOnWalk(const uint8_t* body, size_t len);
void NpcSyncNoteLocomotion(void* anim, const void* req);
bool NpcSyncOwnsLocomotion(void* anim, const void* req, uintptr_t retAddr);
void NpcSyncNoteGhost(const float pos[3]);
bool NpcCallLocomotion(void* anim, const float pos[3], uint32_t speed, uint32_t mode, const float face[4]);
void NpcSyncOnMember(void* member);
void NpcSyncOnAlert(const uint8_t* body, size_t len);
bool NpcCallSetOrder(void* member, void* order, uint32_t flag);
void NpcSyncOnActivated(void* zEntityRefPtr);
void NpcSyncOnClearScene();
uint64_t NpcSyncActorKey(const void* actor);
bool NpcSyncPeerAt(float at[3]);
bool NpcSyncShown(const ZEntityRef& who);
uint64_t NpcSyncKeyOf(const ZEntityRef& who);
bool NpcSyncActorRef(uint64_t key, ZEntityRef& out);
bool NpcSyncSent(const ZEntityRef& who);
bool NpcSyncLetGo(const ZEntityRef& who, bool weapons);
struct NpcInfo { uint64_t key; void* actor; float m[16]; uint8_t state; int8_t mode; bool shown, guard; int tension; char name[40]; };
void NpcSyncList(std::vector<NpcInfo>& out);
void* NpcSyncDownActor(uint64_t key, uint64_t* ref);
const char* NpcSyncStatus();
}
