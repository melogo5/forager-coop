# Ideas and deferred work

This document records decisions and ideas that are not active implementation tasks.

## Invisible dedicated game instance — cancelled

The proposal was to launch a second hidden Forager process alongside the host. That process would remain in the world and act as the server, allowing the visible host to enter menus or leave without stopping simulation.

The idea was cancelled on 2026-10-23. It would require moving host-only privileges (shared progression, coins, land purchases, achievements, and host loot) to a separate authority, running two full game processes, and handling the fact that one game instance cannot be in both the overworld and a dungeon. Reconstructing the existing interiors inside the world room was a smaller solution; see INTERIORS.md.

## Shared key chests — implemented

The design is a group chest: every logical participant contributes a key, and everyone receives the same reward when the required contributions are complete. This avoids a chest disappearing for a guest merely because the host opened it while that guest was away.

The implementation is in native/src/chests.cpp. Disconnect, room-change, refund, and reward replay paths are covered by the current regression work; live multiplayer validation is still required.

## Two-player pressure-plate dungeon — deferred

The idea is a puzzle door that requires both players to stand on separate pressure plates. The base game does not provide a suitable pressure-plate object or sprite, so the mod would need to implement the visual and interaction logic itself. Existing dungeon rooms are fixed GameMaker rooms, making a new room a larger undertaking.

The preferred future prototype is two plates in an existing dungeon, with host-owned occupancy state and a door that remains closed until both players are present. This work was deferred on 2026-11-11.

## Area damage from lightning potions — declined

Area damage from potion effects affecting other players was considered and declined. Friendly fire remains limited to bombs, whose blast can affect nearby players.
