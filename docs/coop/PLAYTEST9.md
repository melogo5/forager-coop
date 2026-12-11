# Playtest 9 — 2026-10-27, Crystal Cave dungeon

This report focused on dungeon chests and the boss key.

## Findings and changes

- **Blue dungeon chest incorrectly requested a key:** The blue chest uses a different in-game event and is keyless. The shared-key hook had classified every treasure chest as a key chest. Blue chests now use the keyless shared-open path. The room 16 test showed the chest opening for both players.
- **Guest melted a boss key but the host could not use it:** The guest only changed the frozen state on its local copy. The frozen/burned state is now mirrored, and an interaction with the boss key is repeated for each player so the key follows its own owner rather than a remote puppet. The test confirmed a guest could melt the key and the host could use it.
- **Other frozen objects:** The same state synchronization was extended to frozen chests and doors. Those additional object types were not present in the test room and were not verified in this report.

## Verification

The boss-key behavior was checked in the Crystal Cave scenario. The report had only guest logs, so host-side timing and any unrelated failures were not independently compared.
