# The Void in co-op

Implementation: native/src/voidzone.cpp. The Void remains a zone of the normal game room, not a separate room. In the base game, global.zoneCurrent distinguishes the overworld zone from the Void zone.

## Base-game behavior

Using the Void portal starts a run, increments the level number, saves the world, and transitions into the Void zone. Each level is generated again rather than loaded from a persistent level save. The Void controller creates the level, resources, enemies, player start, timer, and next portal. When the enemies are gone, the level is complete; every fifth level has a Void treasure chest. Running out of time displays the leaderboard. Returning from the leaderboard goes back to the overworld.

## Co-op model

The host is authoritative for the Void run. Guests follow the host's level, seed, timer, completion state, and portal position.

- A shared place identifies the normal room or a Void level. Void places use the level number added to a dedicated base value, so different Void levels are distinct places.
- When the host starts a level, the seed and shared place are sent to guests. Guests use the host's seed for generation and suppress their local resource/enemy spawns; the host's world state supplies those entities.
- The host sends the level number, timer, completion flag, and portal position. Guest timers advance locally between host updates.
- The host controls level transitions. A guest entering a portal asks the host to move the group to the corresponding place.
- A guest entering the session after the host has already started a Void run requests the current seed and level. The request repeats until the guest reaches the host's level. The host accepts at most one request per guest every five seconds, so repeated packets cannot trigger an unbounded seed/place broadcast.
- A guest using the overworld portal is asked whether to join the host's Void or remain in the overworld. No transition or network request is made until the player chooses.
- A death during a co-op run respawns the player at the safe start for the current level; it does not end the other players' run.

When the host returns to the overworld, guests reset their per-run Void state. This reset also happens when a reconnect announcement says the guest is already in the overworld, so a stale level number cannot cause a later portal use to be treated as an existing run.

## Safe spawn search

If the generated start point is in water or solid terrain, land::SafeSpawn searches a 16-pixel grid out to **256 pixels**. The first two rings are exhaustive; rings 3–16 test eight evenly spaced perimeter samples each. Including the original point, this caps the collision predicate at 137 calls in one frame. If no sampled location is suitable, the original point is retained.

## Verification status

The existing Void game harness recorded passing checks for host/guest level agreement, shared seed and terrain, enemy synchronization, timer and completion state, portal transitions, return to the overworld, and absence of GML errors in those scenarios.

The following still require live multiplayer verification: Void treasure chests on milestone levels, three- and four-player runs, and a guest joining a Void run already in progress. The reconnect and fresh-process paths added in this PR have not been tested in a live game.
