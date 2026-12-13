// Buying an island (only the host buys - the guest's sale signs are inert): the host runs SpawnLand as usual
// and tells the guest, which runs the same SpawnLand (same seed) and removes the purchase sign there.
// Resources on the new island reach the guest through the normal object sync (the guest spawns none).
#pragma once

#include "net.h"
#include "yyc.h"

namespace coop::land {

// Creates the hooks (enabled by the caller).
bool InstallHooks(bool (*isHost)(), bool (*isGuest)());

// Game thread, every local player step: the host's land map goes out a while after a purchase.
void Tick(yyc::CInstance* localPlayer);

// Host: the land map goes out a little later (land generated at both from one seed may still differ: a Void level).
void HostSendMapSoon();

// Game thread, every local player step (testing aid, see land.cpp).
void DebugTick(yyc::CInstance* localPlayer);

// Testing aid (debug port `buyland`): the host buys the island of the nearest sale sign now (the BUY LAND tab must
// be open: the signs exist only then).
void DebugBuy(yyc::CInstance* localPlayer);

// Game thread: applies a land message; false if `message` is not one.
bool Handle(const net::Message& message, yyc::CInstance* localPlayer);

// Whether the tile at (x, y) is water (the game's own WaterCollision). Used to keep a respawn out of the sea.
bool IsWater(yyc::CInstance* self, double x, double y);

// A spawn point that is not water or a solid: `*x, *y` unchanged if the point is good, otherwise a nearby free
// grid cell (16 px, the world's tile grid). The inner rings are exhaustive; outer rings are sampled to bound the
// number of game collision calls in one frame. If no sample is free, the original point is kept.
bool SafeSpawn(yyc::CInstance* self, double* x, double* y);

}  // namespace coop::land
