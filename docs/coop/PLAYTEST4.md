# Playtest 4 — 2026-10-22, two players over Steam

This approximately one-hour session exposed a save-data corruption path and several gameplay attribution issues.

## Findings and changes

- **World save failed to load:** The game encountered empty entries in saved Herbs data and later called asset lookup with an undefined value. The exact co-op path that first produced the invalid entries was not identified. The project added save-list validation/repair and logging before saving. A damaged test save was repaired and loaded on both host and guest; one repeat corruption occurred before the second protection update.
- **Crash diagnostics:** GameMaker errors were written to a shared error.log that could be overwritten by a later failure. The DLL now copies the error text and stack into its own log.
- **Drop ownership:** Drops should belong to the player who hit the resource or enemy last. The host now clears an earlier guest attribution when the host lands the final hit.
- **Guest skills:** The host temporarily applies the acting guest's skill tree while executing that guest's actions, then restores the host's own skills.
- **Vault capacity:** Vault capacity is updated from each player's applicable skill state while shared contents remain consistent.
- **Repair kits and scrolls:** Guest repairs and guest-created resource/boss spawners were routed to the host for authoritative application. Some cases were only build-checked at the time.
- **Island purchase XP:** Duplicate guest-side spawn simulation could grant XP repeatedly. Guest-side simulated spawn rewards are now suppressed.
- **Treasure chests:** The original per-player chest model caused a guest to miss a chest opened by the host while away. The group-key-chest design was introduced later; see PLAYTEST5.md and IDEAS.md.
- **Chest placement:** The host now sends the settled location of a chest after its physics/grounding step.

## Follow-up: culling crash

A later test identified a stale instance ID left in a culling cell after an enemy was destroyed. The object had been activated without removing its old sleep-list membership. The wake path was changed to mirror the game's own ProcessCulls bookkeeping. The follow-up test showed no dead IDs or duplicate sleep-list entries; see PLAYTEST5.md.

## Verification

The repaired test save loaded on both sides. Several fixes in this report were only build-checked or debug-checked at the time, not visually verified in a live session.
