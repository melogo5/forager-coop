# Forager Co-op architecture

This document describes the current implementation of SPEC.md. Observations marked as verified were confirmed with the game tracer or in-game test harness; a source-level explanation is not the same as live multiplayer certification.

## Authority and player model

Each machine has its own real objPlayer. The player keeps local input, inventory, equipment, user interface, and character state. The host is authoritative for shared world state: resources, enemies, drops, buildings, chests, time, islands, progression, and shared world objects.

Guests do not independently simulate the shared world. They receive host-owned objects and apply network updates. Other players are represented locally by puppets: objPlayer instances whose gameplay events are suppressed while drawing and presentation remain active. Puppets inherit the game's ally behavior, so enemy targeting can treat them as players.

## Acting as a guest on the host

The PlayerFind(0) hook returns the current actor. Ordinarily this is the host's local player. While the host performs an action requested by a guest, it returns that guest's puppet. Player properties read by game code—such as tool damage, skills, buffs, and equipment—are mirrored onto the acting puppet.

Results that belong to the acting guest are routed back to that guest rather than applied to the host: XP, item gain/removal, coins, damage, energy damage, notifications, and sounds.

The host attributes drops and XP to the player responsible for the final hit. A guest's earned drops are sent only to that guest.

## World actions

Guest actions that mutate shared state are requests to the host. The host validates and applies them under the guest's actor context, then distributes the resulting shared state. This covers tool hits, construction, land purchases, storage, stations, quests, museum progress, puzzles, chests, and dungeon interactions.

For shared stations and chests, the host arbitrates ownership. A second player is refused if another participant already owns the interaction. Guest-owned station and storage state is released when that guest leaves.

## Menus and world simulation

Forager does not have a single global pause: the local player continues stepping while menus are open, but many world objects independently check menu state. The co-op hooks preserve the local player's actual menu state while preventing the host's UI from pausing shared world simulation for everyone.

## Culling and remote views

The game deactivates objects outside its camera. On the host, an object must remain active if it falls within the camera-sized area around any guest as well as the host. The culling hooks account for each participant's view instead of using one huge rectangle between distant players. World reconciliation is also scoped to individual guests.

## Rooms, dungeons, and the Void

The host controls room and place transitions. A shared place identifies the overworld, a dungeon room, or a particular Void level. Guests follow the host's destination and receive the current place again after reconnecting. The Void uses the host's seed, level, timer, completion state, and portal position.

## Networking and persistence

The network uses TCP for direct/LAN connections and Steam P2P for Steam sessions. Receive work runs off the game thread; messages are applied on the game thread during the world update. Guests connect to the host in a star topology; they do not connect directly to one another. The host relays guest state and shared-world messages where needed.

A host-side peer ID identifies each guest within a session. Guest character files are stored separately under the guest's reserved name. Reconnect handling retains peer identity and logical participant state for a limited window, then repeats the character, world, room, and pending transaction handshakes for a returning process.

## Important implementation boundary

The host is authoritative for the shared world, not for each player's private inventory. Any change to this boundary must preserve guest ownership, prevent stale saves from replacing newer committed state, and remain idempotent under retransmission.
