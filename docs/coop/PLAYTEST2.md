# Playtest 2 — 2026-10-20, two players over Steam

The host and guest joined through a Steam invite. The first join and subsequent rejoin both worked.

## Findings

- **Skill points and the skill-tree menu:** The guest could miss a skill-point update when the shared level increased while the guest was inside the skill-tree interface. The menu was a special room/UI path and did not run the normal co-op update loop in the same way as the overworld. Follow-up work moved the skill tree into the world room and corrected the guest's personal point calculation; see PLAYTEST3.md and SKILLS.md.
- **World continuity:** The intended behavior is that opening the skill tree does not move the host or guest out of the shared world room. The world should keep simulating for the other player.
- **Guest identity and saves:** The guest's chosen co-op name identifies the character file stored by the host. Rejoining must restore that character rather than creating a new identity.

## Verification boundary

The report confirms Steam joining in this two-player session. It does not certify every skill-tree interaction. Later automated test notes are recorded separately.
