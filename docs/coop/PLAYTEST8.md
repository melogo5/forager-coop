# Playtest 8 — 2026-10-27, two players over Steam

This longer session covered dungeon mechanics, gear preservation, guest summons, combat, bombs, buffs, and Void synchronization.

## Findings and changes

- **Basic gear reset when the skill tree opened:** Creating the skill-tree avatar ran the game's player-create code against the real local player and restored starter gear. The gear hook now ignores this unrelated avatar creation. The skill-tree harness confirmed that three unintended resets were skipped.
- **Guest boss summons and scrolls:** Guest-created bosses, enemies, and animals are now sent to the host for authoritative creation and world synchronization. A debug test confirmed the summoned Slime King appeared on both clients.
- **Guest amulets and buffs:** The host was calculating guest loot bonuses and shrine effects from an incomplete puppet inventory/buff state. Guests now send their equipment and buff state; the host mirrors that state onto the acting puppet. The guest-loot test verified the relevant amulet on the host's puppet.
- **Drop stacking near beacons:** The host's drop logic can merge new drops into a nearby stack. The guest message now includes stack state. Beacon behavior itself was not reproduced consistently and still needed a more precise live scenario.
- **Droid rendering:** A droid could be drawn before its first End Step initialized its drawing variables. The mod suppresses that first premature draw.
- **Purchased islands:** Host and guest could generate different island shapes despite using the same seed because spawned objects also consume random values. The host now sends the authoritative land map after purchase; the guest applies differences. The land-map test reduced the mismatch count from 17 to zero.
- **Museum menus and traders:** Rebuilding the interior during a guest save could invalidate the open socket-menu owner. The owner is rebound to the rebuilt instance. Trader NPCs are now synchronized as world objects.
- **Large skeletons:** Their alpha and large-skeleton flag are now included in synchronized state.
- **Bombs:** Other players receive a visual-only bomb and a visual explosion/sound; they do not receive duplicate blast damage. A two-way test showed the visual bomb was removed after detonation.
- **Shrines:** Guest buff state is mirrored onto the host puppet. The shrine's own cooldown behavior was not fully investigated.
- **Druid quest rewards:** Objects created by an NPC reward on the guest are forwarded to the host.
- **Void:** Multiple issues remained at this point: guest respawn location, guest timer/enemy count, inconsistent terrain, and mixed world/Void state after return. The Void synchronization work is documented in VOID.md.

## Verification

The land-map, guest-loot, museum-menu, summon, and bomb scenarios had harness or debug checks. Some visual and full in-game combat cases remained unverified.
