# Playtest 11 — November 2026, two PCs over Steam

The players reported completing the game. The available logs were from the host's PC only; the second player's logs were not available, so some observations could not be cross-checked.

## Findings and changes

- **Guest crafting completed visually but produced no item:** The game's crafting event closes the menu in the same event that starts crafting. The old co-op code only recognized the guest's own craft if the menu was still open. The station code now remembers the menu that was open on the previous step. The crafting-menu harness passed; a mutant using the old behavior failed.
- **Crafting could be overwritten when the guest walked away:** A station could go to sleep outside the guest's view, and instance_find then reported it missing. The host could release the station and start its own craft over the guest's work. A sleeping but existing station now remains reserved. The test passed with the guest moving 1500 pixels away; the old behavior failed.
- **Void entry and progression diverged:** The Void is a zone inside the normal game room, not a distinct room. The old synchronization treated both participants as still being in the overworld. The Void-specific synchronization was implemented and its 16-case harness passed; the standard dungeon and regression scripts also passed.
- **Large key chests could leave both players waiting:** In some logs, six chests opened for everyone. When the host could not find its matching chest instance, a guest's key was silently lost. A refund path was identified as necessary; subsequent chest work added exact, retryable refunds and replayable rewards.
- **Additional reports:** Building costs, museum completion when both players donate, the picked-item list, and laser damage against crystal-cave gates were not investigated due to missing logs.
- **Droid ownership:** A report that drones followed the wrong player was considered fixed in the previous playtest; the reporting player may have been running an older build.
- **Crash at the end of a host log:** The crash was an access violation with no useful GML stack. The same period contained a large burst of repeated chest spawns at identical locations; the root cause was not established.

## Verification

The crafting and sleeping-station harnesses passed and their old-behavior mutants failed. The Void harness reported 16 passing cases. The host-side crash and several secondary gameplay reports remained unresolved in the available evidence.
