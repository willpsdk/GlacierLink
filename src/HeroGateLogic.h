#pragma once
#include <cstddef>
#include <cstdint>
#include <unordered_map>

namespace GL::HeroGate {
constexpr uint32_t Pin(const char* s) {
    uint32_t c = 0xFFFFFFFFu;
    for (; *s; ++s) { c ^= (uint8_t)*s; for (int k = 0; k < 8; ++k) c = (c >> 1) ^ (0xEDB88320u & (0u - (c & 1))); }
    return ~c;
}
enum class What : uint8_t { Body, Hands, Pocket, Pickup, Clothes, Health, View, Crime };
struct Command { const char* type; const char* pin; What what; };
inline constexpr Command kCommands[] = {
    { "ZHM5DisguiseSafeZoneEntity", "EnterSafeZone", What::Body },
    { "ZHM5DisguiseSafeZoneEntity", "EnterSafeZoneNoAnim", What::Body },
    { "ZHM5ForceIntoSafeZone", "Activate", What::Body },
    { "ZHM5ForceCover", "Activate", What::Body },
    { "ZHM5ForceLocomotion", "Activate", What::Body },
    { "ZHM5LedgeMount", "Activate", What::Body },
    { "ZForceSwipe", "Activate", What::Body },
    { "ZForceSniping", "Activate", What::Body },
    { "ZSafeZoneNetworkRequestEntity", "Request", What::Body },
    { "ZFocusedInteractionNetworkRequestEntity", "Request", What::Body },
    { "ZHeroHealthOverride", "Teleport", What::Body },
    { "ZHeroHealthOverride", "TeleportTo", What::Body },
    { "ZHeroOutfitModifier", "GiveOutfit", What::Clothes },
    { "ZHeroInventoryAction", "HolsterEquipped", What::Hands },
    { "ZHeroInventoryAction", "HolsterEquippedLeft", What::Hands },
    { "ZHeroInventoryAction", "HolsterEquippedInstant", What::Hands },
    { "ZHeroInventoryAction", "DropEquipped", What::Hands },
    { "ZHeroInventoryAction", "StoreEquipped", What::Hands },
    { "ZHeroInventoryAction", "RestoreEquipped", What::Hands },
    { "ZHeroAccessoryItemAction", "AttachLeftHand", What::Hands },
    { "ZHeroAccessoryItemAction", "AttachRightHand", What::Hands },
    { "ZHeroAccessoryItemAction", "AttachFreeBone", What::Hands },
    { "ZHeroBoneAttachEntity", "Attach", What::Hands },
    { "ZHeroItemAttachment", "Attach", What::Hands },
    { "ZHeroContainerItemAction", "PlaceIntoContainerItem", What::Pocket },
    { "ZHeroContainerItemAction", "PlaceIntoContainerItemInstant", What::Pocket },
    { "ZHeroContainerItemAction", "EquipContainedItem", What::Hands },
    { "ZHeroContainerItemAction", "EquipContainedItemLeft", What::Hands },
    { "ZHeroItemAction", "Equip", What::Hands },
    { "ZHeroItemAction", "EquipLeft", What::Hands },
    { "ZHeroItemAction", "EquipInstant", What::Hands },
    { "ZHeroItemAction", "EquipInstantLeft", What::Hands },
    { "ZHeroItemAction", "EquipContainedItem", What::Hands },
    { "ZHeroItemAction", "UseEquipped", What::Pocket },
    { "ZHeroItemAction", "UseLeftHandItem", What::Pocket },
    { "ZHeroItemAction", "UseInventory", What::Pocket },
    { "ZHeroItemAction", "PickupIntoHands", What::Pickup },
    { "ZHeroItemAction", "PickupIntoPocket", What::Pickup },
    { "ZHeroItemAction", "ConsumeFromInventory", What::Pocket },
    { "ZHeroItemAction", "Drop", What::Pocket },
    { "ZHeroItemAction", "DropAndEquipSupportItem", What::Pocket },
    { "ZHeroItemAction", "Place", What::Pocket },
    { "ZHeroItemAction", "PlacePendingPickup", What::Pocket },
    { "ZHeroItemAction", "DetachAndHide", What::Pocket },
    { "ZHeroItemAction", "DetachAndReleaseItem", What::Pocket },
    { "ZHeroItemAction", "DetachAndReleaseItemSilently", What::Pocket },
    { "ZHeroItemAction", "Holster", What::Hands },
    { "ZHeroItemAction", "HolsterInstant", What::Hands },
    { "ZHeroItemAction", "HolsterInstantLeft", What::Hands },
    { "ZHeroItemAction", "RequestPutInContainer", What::Pocket },
    { "ZHM5HitmanHealthModifier", "DrainHealth", What::Health },
    { "ZHitmanDamageOverTime", "Activate", What::Health },
    { "ZHM5GameCamProfileEntity", "BlendIn", What::View },
    { "ZIllegalActionEntity", "Trigger", What::Crime },
};
inline constexpr size_t kCount = sizeof kCommands / sizeof *kCommands;
constexpr uint64_t kLateMs = 30000, kSceneRoot = 0xfffffffffffffffeull;
constexpr bool Late(What w) { return w != What::Health; }

class Owners {
    struct Use { uint64_t ms; bool theirs; };
    std::unordered_map<const void*, Use> m;
    uint64_t last = 0;
public:
    void Used(const void* piece, bool theirs, uint64_t now) { if (theirs) last = now; if (piece) m[piece] = { now, theirs }; }
    bool Any(uint64_t now) const { return last && now - last < kLateMs; }
    bool Theirs(const void* piece, uint64_t now) const { const auto i = m.find(piece); return piece && i != m.end() && i->second.theirs && now - i->second.ms < kLateMs; }
    void Clear() { m.clear(); last = 0; }
};

struct Up { uint64_t id; int64_t parts; const void* at; };
inline const void* PieceOf(const Up* up, int n) {
    const void* best = nullptr;
    for (int i = 0; i < n && up[i].id != kSceneRoot; ++i) if (up[i].parts > 0) best = up[i].at;
    return best;
}
}
