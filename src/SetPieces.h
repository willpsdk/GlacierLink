#pragma once
#include <cstdint>
#include <functional>
#include "Glacier/ZEntity.h"
#include "Packet.h"

namespace GL {
bool SetPieceNative(const ZEntityRef& e);
void SetPieceIndex(const ZEntityRef& e);
bool SetPieceOut(const ZEntityRef& e, uint32_t pin, const ZObjectRef& data, bool applying);
void SetPieceUse(const ZEntityRef& prompt, uint32_t pin);
void SetPiecePeerUse();
void SetPieceOnPacket(const PinEventPayload& p);
void SetPieceTick(const std::function<void(const PinEventPayload&)>& send);
void SetPieceSetHost(bool host);
void SetPiecePeerGone();
void SetPieceClear();
}
