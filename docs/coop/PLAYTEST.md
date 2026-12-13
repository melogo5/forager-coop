# Playtest 1 — 2026-10-19, two PCs, approximately one hour

This was the first real network session with one host and one guest. Findings were prioritized as P1 (progress or core loop), P2 (major gameplay issue), and P3 (cosmetic).

## Main findings and follow-up

| Finding | Cause or implementation change | Verification status at the time |
|---|---|---|
| Guest level/XP progression could fail when a saved numeric value was an integer rather than a real. | The level hook was changed to accept either numeric representation. The guest's skill-point calculation was fixed in the later skill-tree work. | The debug XP scenario reached levels 1–4 for a new and returning guest; a repeat in the live game was still requested. |
| Items taken from storage could be lost if the guest left before the periodic character upload. | A guest now uploads the just-saved character immediately after choosing Save and exit, before disconnecting. | A test exit near the end of the 15-second upload interval showed the host receiving the latest character. A hard process/window close could still lose the last upload interval. |
| Destroyed or missing world objects remained different between host and guest. | Host reconciliation sends nearby resource/building identifiers periodically. A mismatch must persist across checks before the guest removes or creates a local copy. | The debug desync case removed an extra object after about five seconds and restored a missing object after about ten seconds. |
| Opening a menu or skill tree could pause or desynchronize shared-world interactions. | Menu and skill-tree behavior was moved into the shared world-room implementation; see PLAYTEST2.md and PLAYTEST3.md. | Follow-up tests were recorded in those reports. |

## Skill-tree follow-up

The chosen design is a shared skill tree with personal skill points. A skill unlocked by one player is unlocked for everyone, while each player spends their own points. The shared level grants points to each participant. The current implementation is described in SKILLS.md.

## Test limitations

This report documents one session and its code-level follow-up. A harness result or debug log is not proof that every case works across separate PCs and real Steam network conditions. Later playtest reports record additional fixes and unverified items.
