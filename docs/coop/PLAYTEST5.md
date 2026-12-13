# Playtest 5 — 2026-10-23, two players over Steam

This session continued work on the culling crash, vault synchronization, and group treasure chests.

## Findings and changes

- **Stale sleeping-object IDs:** Destroyed objects could remain in one or more culling-cell lists or in the deactivated-instance list. A later ProcessCulls call attempted to find a dead instance and crashed. Destruction now removes the ID from all relevant sleep lists. The test save was repaired and the host/guest object census matched (138 objects on each side).
- **Vault state:** Guest and host could disagree on vault capacity and contents. Capacity is now shared consistently when any participant has the relevant capacity skill. An open vault sends its contents on close rather than repeatedly broadcasting an intermediate state that could overwrite another player's changes. The vault regression script reported four passing cases.
- **Group key chests:** The design changed so a key chest requires a contribution from every logical participant and opens for the group with the same reward. A guest should not lose a chest merely because the host opened it during the guest's absence. The chest test script reported seven passing cases on an intermediate implementation; the final reward-by-ID version was not fully rerun at the time.
- **Save-data corruption:** Empty Herbs entries and truncated Entities lists were traced to instances that were asleep but absent from all sleep lists while the game serialized the zone. Deferring the save by one frame did not solve it. A save repair hook was added before world loading. It preserves a .broken copy and removes invalid records, but may discard objects the original save had already failed to serialize. The underlying serialization/culling cause was not considered fully eliminated in this report.

## Verification

The repaired test slot loaded, the host and guest world counts matched, and the sleep-list regression plus nine general regression cases passed. One debug chest mutant failed as expected. Real gameplay verification remained necessary.
