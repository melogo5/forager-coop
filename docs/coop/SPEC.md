# Forager Co-op specification

This specification describes the intended co-op behavior for the Steam build of Forager 4.1.9. Implementation details are in ARCHITECTURE.md; current verification status is in STATUS.md.

## Session

- Up to four players: one host and up to three guests.
- Guests can join through Steam invitations or supported direct/LAN networking.
- The host creates and owns the shared world. Guests cannot continue that world after the host has ended the session.
- Each guest selects a co-op name. The host stores that guest's character under the reserved name.

## Shared and personal state

**Shared and host-authoritative:** world terrain and objects, resources and enemies, world progression, island purchases, shared coins, quests, museum progress, common unlocks, stations, storage contents, and group chest state.

**Personal to each player:** character identity, inventory, equipment, personal skill points, and the player's own input/UI state. Shared skill unlocks are visible and active for all participants.

Drops and XP are attributed to the player responsible for the final hit. Guests do not independently award themselves shared-world loot.

## World and movement

The host owns shared world simulation. Guests receive synchronized object state and player puppets. The host remains responsible for contested shared interactions such as stations, storage, and chests.

A guest entering or leaving an interior must not pause the overworld for the other players. The wizard tower, druid tree, and museum are reconstructed inside the shared world room so the host can visit them without unloading the world.

## Zones and dungeons

The host controls shared transitions into dungeons and the Void. A shared place identifies the overworld, a dungeon room, or an individual Void level. Guests follow the host's place and synchronize the current destination after reconnecting.

The host is authoritative for the Void seed, level, timer, completion state, and portal position. Guests can request to join an existing host run. Returning to the overworld resets per-run Void state.

## Death and leaving

A player death during co-op should not end the session or force the other players into a game-over state. The player respawns at a safe start for the current shared place or run, according to the implemented game path.

A guest that chooses Save and exit uploads its character before leaving. A temporary transport dropout retains peer identity and state for a limited reconnect window. A clean goodbye must stop the guest from retrying a departed host.

## Out of scope

A public server browser, persistent dedicated server, direct guest-to-guest networking, player-versus-player combat, and a new standalone dungeon editor are not part of this specification.
