# Changelog

What changed for players in each version. The release workflow puts the section of the tagged version into the
GitHub release, and the same text goes into the Steam Workshop changenote (see `.claude/RELEASE.md`).

Write it for players: what they can do now and what works that did not, not which commits or PRs did it.
One line per change; group related fixes into one line.

## v0.2.1-testing

- Inventory gifts let a player choose a backpack stack and recipient, set a partial or full quantity, and confirm the gift with the other player.
- The F3 trade phone lets two players review and confirm a backpack exchange; trade commits use a non-blocking prepare barrier and are recovered safely after a dropped connection.
- Co-op chat is available with T through the Forager console. The bundled ForagerCoopChat companion must be enabled on every PC.
- Reconnecting guests recover their character identity, current shared room, and pending trade result. The host retains the guest's puppet, stations, and chest keys during the reconnect window.
- Chest keys are refunded when the host cannot use them, and completed chest rewards are replayed after reconnects or place changes. Abandoned temporary trade checkpoints are reclaimed with a player-visible notice.
- The Void supports late joins into the host's current level, a guest choice at the portal to join or remain in the world, and safe spawn placement when a generated start is blocked.
- Steam links tolerate brief interruptions, retry refused packets, and reconnect instead of immediately returning the guest to the menu. Unreachable dungeon rooms are not reloaded indefinitely.
- Trade, reconnect, and recovery messages are in English. **The network protocol is 31. Every player must use the same build on the host and all guests.**

## v0.2.0

- While a guest's connection is down, the screen displays "connection lost - reconnecting" and clears the notice when the link returns.
- Pressing Esc closes the Void portal choice as "stay". This release uses protocol 27; all players in a session must use the same build.

## v0.1.6

All players need v0.1.6: it does not play with v0.1.5.

### New

- **Bonk.** Swing your pickaxe at another player up close: they are flattened for a moment, with stars over the head
  and a bonk sound. No damage.
- **/dance** in the chat: your character dances to a chiptune tune. Works alone too; any movement key stops it.
- **Friendly fire from bombs.** The blast of your bomb hurts the other players in its reach.
- **The Void together.** Every player goes into the host's Void level: the same islands and enemies, one timer, and
  the leaderboard for everyone at the end.

### Fixed

- **Puzzles work in co-op**: skull island (gem sockets, skull braziers), the sleeping princess, the eye statue, the
  gem puzzle, the three bells, the desert's battery and dig spot, the fire island's pillars and burning chests, the
  frozen chest. Each is solved once for everyone and gives one chest.
- A gem in a socket can be taken out only by the player who put it in.
- Sword aim and sword hits on the other players; fireballs and explosions are seen by everyone.
- Ice rod shots and what they freeze are seen by every player.
- Signs say the same thing to every player, each in their own game language.
- A guest's craft at a furnace or another station is no longer lost; a station is freed when its crafter walks away.
- In-game text no longer shows icons in place of some letters.
- The game checks the world the host sends before loading it.

### For testers (host only)

- `/puzzlereset <n>` sets a puzzle back; `/chestremove` removes a puzzle chest.

Thanks to @justberlim for the puzzle fixes and to @Caf3z1n for the world checks.
