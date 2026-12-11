# Playtest 3 — 2026-10-20, two players over Steam

This session focused on duplicate world objects, the skill tree, and quest-state behavior.

## Main findings

- **Duplicate objects on the guest:** The guest could create or retain large batches of objects that did not match the host's world. The reconciliation path and suppression of duplicate spawn behavior were refined so the host remains authoritative.
- **Skill tree in the world room:** The skill-tree interface was reconstructed in the world room so the host can use it without stopping the guest's world. The tree uses its own 1280×720 drawing/layout context while the world continues to simulate.
- **Guest skill points:** The previous implementation wrote the guest's points to a world-controller variable that the game did not use for the skill-tree UI. The correct per-player field is objPlayer.skills. The value is now calculated from shared level and the skills bought by that player.
- **Druid quest progress:** The guest and host could see inconsistent quest-stage state. The report records follow-up investigation; do not assume every quest path was verified by this session.

## Verification

The automated regression and rejoin scripts were reported passing for two players. The skill-tree scenario was also checked with the guest at level 12 and 11 available personal points. This report does not claim complete live verification of every quest.
