// World progress kept in global ds_grids is shared (SPEC: museum, global progress): each side reads the grid once a
// second and sends it when it changed; the peer keeps the larger value of each cell.
// The museum's donations (global.museumBundles) for now; donating there takes two of an item. The grid's last two
// rows (a reward chest was made / was opened) are each player's own: every player gets their own bundle chests.
#pragma once

#include <string>

#include "net.h"
#include "yyc.h"

namespace coop::progress {

// Creates the hooks (enabled by the caller): the museum's double price.
bool InstallHooks();

// Game thread, every local player step while connected (both sides).
void Tick(yyc::CInstance* localPlayer, bool host);

// Game thread: applies a progress message; false if `message` is not one.
bool Handle(const net::Message& message, yyc::CInstance* localPlayer);

// Host, game thread: sends guest `peer` the museum bundles whose reward chest it opened before (kept with its
// character on this host). Called when the guest introduces itself, before the world is sent.
void HostOnGuest(const std::string& name, net::PeerId peer);

// Game thread: the museum was put together here again (entered, or rebuilt after a save). Its reward chests went
// with the old copy, so the "chest made" marks start clear; the bundles make their chests anew for this copy.
void MuseumBuilt(yyc::CInstance* localPlayer);

// Forgets what was last seen (the session is over).
void Reset();

}  // namespace coop::progress
