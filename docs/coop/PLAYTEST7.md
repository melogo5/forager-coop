# Playtest 7 — 2026-10-26, two players over Steam

No crashes were reported during this session. The main work concerned the reconstructed museum, shared donations, and character equipment.

## Findings and changes

- **Museum shelves were empty:** Reconstructed museum objects were created without running the original room creation code that assigns bundle IDs, names, items, and display ownership. The extraction pipeline now records and invokes that creation code. The museum test reported eight correctly numbered bundles and 69 displays with valid bundle ownership.
- **Museum donations did not synchronize:** The game's museum progress is a ds_grid, not a ds_list. The old code used list operations on the grid handle. Synchronization now transfers the grid dimensions and cells and merges progress by taking the maximum cell value, so concurrent donations are not lost. The museum test passed simultaneous donations into different bundles.
- **Equipment appeared to disappear:** The logs did not establish a root cause. Gear state is now logged on change to make future diagnosis possible. A reproduction with guest equipment pickup, upload, rejoin, and host restart did not reproduce the loss.
- **Reconnect while the host leaves:** The guest could lose the last character upload interval if the host left before receiving the upload. This was later addressed by reconnect and save-handshake work; see STATUS.md.

## Verification

The general regression suite reported nine passes and the museum test seven passes. The equipment loss itself was not reproduced.
