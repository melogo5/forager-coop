# Manual co-op test scenarios

These are manual game checks. The normal game window is tested at 1280×720. The PowerShell helper tools send window messages to a selected game process; they do not move the physical mouse.

## Start a host and guest

1. Start Forager on both PCs.
2. On the host, open COOP and create a session.
3. On the guest, join through the Steam invite or the configured direct/LAN option.
4. Confirm that both players can see and move, the player count is correct, and the host log records the guest's reserved name.
5. Open the guest's inventory and make a small character change. Use Save and exit to confirm the host receives the latest character.

## Shared-world interactions

- Break a resource as the host and as the guest. Confirm the object disappears for both and the drop/XP is credited to the player who made the final hit.
- Place and remove floors, roads, rails, fences, and different wall variants. Confirm tilemaps and structure variants match on both screens.
- Open a station or storage container on one client, then try to open it on the other. Confirm host arbitration prevents simultaneous ownership and contents are not overwritten.
- Craft at a station, then walk outside its active camera area. Confirm the station remains reserved while its craft is in progress.
- Use a bank, museum donation, quest interaction, display case, puzzle, and land purchase. Confirm shared state propagates to all participants.
- Open keyless treasure chests. For group key chests, contribute keys from each logical participant and confirm the same reward or exact refund is applied once.

## Join and reconnect

1. Join a guest after the host has already entered a dungeon or Void run. Confirm the guest receives the current character, world snapshot, shared place, and run state.
2. While the host is in a generated Void level, send repeated late-join requests from one guest. Confirm the host emits no more than one seed/place announcement per peer every five seconds and a legitimate guest retrying on that interval is still brought in.
3. Disconnect and rejoin the guest within the reconnect hold. Confirm its puppet, name, station/storage state, and chest contribution are retained.
4. Restart the guest process and rejoin using the same Steam account. Confirm the host repeats the full character/world handshake even when the remembered PeerId is reused.
5. Disconnect a guest, move the host to another room/place, then reconnect. The guest must receive the host's current place even when its local room value appears unchanged.
6. Have the host choose Save and exit. Confirm a clean goodbye ends reconnect attempts on the guest.

## UI and player-specific state

- Open the skill tree on either player while the other keeps moving. Confirm the world remains active and the mouse cursor is visible.
- Buy a shared skill from one player. Confirm the unlock appears for both, while each player keeps their own point balance.
- Equip cosmetics, gear, amulets, buffs, and familiars on each player. Confirm they appear on the correct owner and guest-specific effects are calculated from that player's state.
- Summon an enemy or boss with a sigil or scroll. Confirm the host creates the authoritative enemy and both clients see it.
- Fire arrows, bombs, and other projectiles. Confirm visual replicas appear for other players while damage and loot remain host-authoritative.

## Debug and regression scripts

Scripts in tools/gametest can start game processes, send window input, capture screenshots, and inspect debug endpoints. Use the script's built-in help to see the current parameter names. Debug environment variables are documented alongside their owning module; do not assume an old variable remains supported.

The standalone chat_test and trade_test programs are run by CI. They test deterministic protocol/chat and trade journal behavior without launching Forager.

## Evidence to collect

For any failure, keep:
- The exact DLL/Workshop build and protocol version.
- The host and every guest's coop_native log.
- The game's error.log if there was a GameMaker error.
- A short reproduction sequence and whether the host or guest disconnected first.
- Screenshots or a short screen recording where visual state differs.

Do not label a scenario live-game verified based only on compilation, a local harness, or two game processes on one PC. Real Steam/network tests are needed for timing, reconnect, and multi-PC behavior.
