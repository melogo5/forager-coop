# Co-op decisions, open questions, and known limitations

This file records the design decisions that guide implementation. Older observations are historical; use STATUS.md and the current test plan for the present verification state.

## Decisions

| Topic | Current decision |
|---|---|
| Guest identity | Each guest chooses a name in the COOP menu. The name is stored locally and identifies the character file kept by the host. Names remain reserved while a guest is temporarily held for reconnect. |
| Network topology | Host-and-guests star topology. Guests do not connect directly to one another. |
| World authority | The host owns shared world state and arbitrates shared interactions. |
| Character ownership | Each player retains their own character inventory, equipment, and personal skill points. |
| Coins and progression | Coins, world progression, and the skill tree are shared by the session. |
| Skills | The skill tree is shared: an unlock by one player applies to everyone. Skill points are personal and each participant receives a point on a shared level-up. |
| Drops | XP and drops are credited to the player responsible for the final hit. |
| Stations and storage | The host arbitrates ownership. A held station or storage interaction is not released merely because a transport link briefly disappears. |
| Key chests | A key chest is a group transaction. The host tracks key contributions and distributes the same reward or an exact refund. |
| Language | Player-facing UI and project documentation use English. In-game strings are lowercase to match the game's font mapping. |

## Open questions and limitations

- Real multi-PC Steam testing with three and four players is still needed, especially for reconnects, simultaneous interactions, and host departure.
- The reconnect and trade recovery paths need live crash testing at each commit/acknowledgement boundary.
- Some historical reports mention isolated tree or chest mismatches without enough logs to identify a root cause. See the corresponding PLAYTEST reports.
- The save repair path prevents known malformed zone records from crashing load, but an invalid record already omitted by the game serializer may represent lost world data.
- A guest that hard-closes the game can lose changes that had not yet been uploaded. The immediate Save and exit upload reduces this window but cannot guarantee delivery after an abrupt process kill.

## Reporting a bug

Include the exact mod build and protocol version, both players' coop_native logs, the steps immediately before the issue, whether either player rejoined, and whether the host or guest left first. For crashes, include the game's error log if available.
