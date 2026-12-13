#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

namespace yyc { struct CInstance; }

namespace coop {

constexpr uint16_t kGamePort = 7790;

// Creates the session hooks (enabled by the caller). `-coop host|join` launch options still work for testing.
// Returns false only if a hook could not be created.
bool SessionInstall();

namespace session {

enum class Role { kNone, kHost, kGuest };

// Host: accept a guest and announce this game on the LAN once the player is in a world.
void Host();
// Guest: connect to a host; its world arrives in world::kGuestSlot.
void Join(const std::string& address, uint16_t port);
// Guest: the same through Steam, to the host's Steam account (after accepting its invite).
void JoinSteam(uint64_t hostSteamId);
// Back in the main menu after playing: ends the session (the host tells the guest first) and forgets it,
// so Host/Join work again.
void Leave();
// Host, back in the main menu, every step before Leave: tells the guests and waits (a few seconds at most) for
// their last character saves. True when Leave may go.
bool HostFarewellDone();
// The current session has been in a world.
bool PlayedWorld();
// A message for the COOP screen about how the last session ended (empty if none); taken once.
std::string TakeNotice();

std::vector<std::pair<uint8_t, std::string>> TradePartners();
// Number of logical session participants, including temporarily held reconnecting peers.
int ParticipantCount();
bool GameMenuOpen(yyc::CInstance* player);
void RejoinAfterTrade(yyc::CInstance* player);
// Host: committed trade files are durable but the live inventory could not be updated; return to the menu to reload.
void HostReloadAfterTrade(yyc::CInstance* player);
Role CurrentRole();
bool IsConnected();
// The world's Draw GUI End: a guest whose link is down says so, so a reconnect does not look like a freeze.
void DrawNotice(yyc::CInstance* self);

}  // namespace session

}  // namespace coop
