#pragma once
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include "Packet.h"
#include <Glacier/ZItem.h>
#include <Glacier/TArray.h>

namespace GL {
using ItemSendFn = std::function<void(PacketType, const void*, size_t, bool)>;

TArray<TEntityRef<IItemBase>>* WorldItems();
void ItemSyncInit();

void ItemSyncTick(bool active, uint64_t nowUs, const ItemSendFn& send);
void ItemSyncOnTaken(const uint8_t* body, size_t len);
void ItemSyncOnPlaced(const uint8_t* body, size_t len);
void ItemSyncOnImpact(const uint8_t* body, size_t len);
void ItemSyncOnStick(const uint8_t* body, size_t len);
void ItemSyncOnFuse(const uint8_t* body, size_t len);
void ItemSyncOnOutPin(const ZEntityRef& entity, uint32_t pin);
bool InstallFuses();
void ItemSyncQueueStick(void* item, void* actor, int bone);
void ItemSyncQueueUnstick(void* item);
void ItemSyncQueueImpact(void* item);
void ItemSyncOnClearScene();
void ItemSyncQueueLocalPickup(const ZEntityRef& subaction, bool started);
void ItemSyncOthersPickup(const ZEntityRef& item);
void ItemSyncOnClaim(const uint8_t* body, size_t len);
void ItemSyncSetHost(bool host);
bool InstallPickupGuard();
bool ItemSyncCarried(std::map<std::string, int>& ids);
const char* ItemSyncStatus();
}
