#pragma once

#include "net.h"
#include "yyc.h"

namespace coop::trade {

// Called on the local player before its normal input step.
bool Input(yyc::CInstance* player);
bool Open();
void Draw(yyc::CInstance* control);
bool Handle(const net::Message& message, yyc::CInstance* player);
void PeerLeft(net::PeerId peer);
// Host, after a peer's character handshake: replay any durable commit decision awaiting its acknowledgement.
void PeerJoined(net::PeerId peer);
// Game thread, every step: advances non-blocking trade barriers and retries commit acknowledgements.
void Tick(yyc::CInstance* player);
void Reset();
// Finish installing both images of a committed exchange before loading this slot.
bool Recover();
bool BeforeLoad();
bool AcceptCharacterSave(net::PeerId peer);
}  // namespace coop::trade
