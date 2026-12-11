# Playtest 6 — 2026-10-25, two players over Steam

The host and guest tested world-object persistence, vaults, banks, traps, and guest-created scroll effects.

## Findings and changes

- **Objects vanished and reappeared for the guest:** Trees, fish traps, banks, and vaults were sometimes treated as awake by the engine but still marked inactive by the game's own active variable. The wake helper now restores active state and clears stale sleep-list and temporary-activation bookkeeping in the same way as the game's ProcessCulls path. The sleep-list test passed; a test mutant using the old wake behavior failed.
- **Vault copies diverged:** Reconciliation could not find objects sleeping outside the game's normal lists, so it created an empty duplicate vault. Fixing the wake/sleep bookkeeping also fixed this cause. The guest-side contents that had already been overwritten could not be recovered.
- **Bank balances diverged:** Each client had been accumulating its own bank value. Bank balance is now host-owned and replicated; a guest requests collection and the host awards the coins. The bank harness reported seven passing cases.
- **Wrong resource type from a guest scroll:** The host received a guest-created spawner before the game had set its type, so it defaulted to the druid-tree spawner. The guest now sends the spawner after the next game step, including its final type. A mining-scroll test produced the expected rocks and ore on the host.

## Verification

The general regression suite reported nine passes, the vault suite four passes, and the trap suite six passes. These are automated/debug harness results, not a complete live-network certification.
