# Playtest 10 — 2026-11-02 to 2026-11-06, local two-process tests and player reports

This report covers structure rendering, world interactions, player cosmetics, projectiles, hit effects, and special island objects. Both test windows ran on one PC, so the setup did not exercise real network delay.

## Findings and changes

| Area | Change | Verification recorded |
|---|---|---|
| Floors, paths, and rails | Tile placement/removal is now sent as a tile operation because these are tilemap data, not ordinary world objects. | Build checked. |
| Structure variants | Construction state now includes structure, type, and placed fields, so stone/iron variants do not revert to wooden defaults. | Build checked. |
| Display cases | Display contents are compared and synchronized by position and item. | Harness script was written but not run. |
| Four-pillar puzzle | The pillar animation/frame is synchronized, not only its usable flag. | Build checked. |
| Skill-tree cursor | The tree draws before the game's cursor layer so the cursor remains visible. | Build checked. |
| Cosmetics and color effects | Puppet cosmetics are recalculated and player image blend is included in state. | Build checked. |
| Arrows and projectiles | Guest shots are sent as visual-only replicas; the host remains authoritative for damage and drops. | Partial harness check; not fully run. |
| Land filling | Replaying another player's landfill action restores the local screen-shake value to avoid camera shake on both clients. | Build checked. |
| Enemy hit feedback | Guests also play the local visual/audio feedback for hits while the host remains authoritative for actual damage. | Build checked. |
| Furnace save-load error | A furnace could call PlayerFind while the player list was empty. A fallback to the local player is used when available; the root cause was not fully identified. | Build checked only. |
| Droids and familiars | Each player reports their familiars; the host relays lists and clients maintain visual copies attached to the owning player's puppet. Copies are recreated when rooms are rebuilt. | The droids harness reported all checks passing. |

## Special island objects

A later investigation found that the guest's deterministic island-generation replay could remove special objects already received from the host. Suppressed replay deletions are now kept local, and missing host-owned special objects are recreated. A dedicated test reported matching museums, four-pillar structures, rainbows, and fairy ponds for host and guest. The land-purchase, museum, and general regression scripts also passed.

## Remaining issues in this report

A treasure chest mismatch in a dungeon and two host-only trees were not explained. A legacy Workshop build installed alongside the current DLL could load a second old co-op DLL; users should avoid running both packages together.

## Verification boundary

Most findings were build-checked or tested through a local two-process harness. Only the droid and special-island scripts were explicitly reported passing their full scripted checks. Real multi-PC network behavior was not tested here.
