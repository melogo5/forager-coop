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
- The Void supports late joins into the host's current level, with per-guest request throttling to prevent repeated broadcasts; blocked starts and respawns use a bounded safe-spawn search out to 256 px.
- Steam links tolerate brief interruptions, retry refused packets, and reconnect instead of immediately returning the guest to the menu. Unreachable dungeon rooms are not reloaded indefinitely.
- Trade, reconnect, and recovery messages are in English. **The network protocol is 31. Every player must use the same build on the host and all guests.**

## v0.2.0

- Quality of life: while a guest's link is down the screen says so ("connection lost - reconnecting"), so a short
  dropout no longer looks like the game freezing; the notice clears itself when the link is back. Esc closes the
  Void portal choice as "stay".
- Install this DLL on the host and every guest (protocol 27).

## v0.1.11

- The Void together: a guest who joins while the host is already inside is brought into the current level, and a
  level start that lands in water or in a solid is moved to the nearest free tile (and is used for respawns too).
- At the Void portal a guest now chooses: play the host's Void, or stay in the world. Nothing is asked of the host
  until the guest picks.
- A guest whose connection drops for a few seconds comes back as the same player: the host keeps its puppet, its
  stations and its chest keys while it reconnects, instead of clearing them and taking the guest as a newcomer.
- Key chests never eat a key: if the host cannot use it, the guest gets the key back and can try again.
- Fewer disconnects: Steam links tolerate a longer silence and a slow greeting, a failed Steam packet is retried
  for a few seconds (so a second of lost Wi-Fi no longer tears the link down), and a guest reconnects to the host
  instead of dropping to the menu. A short network hiccup keeps the guest's session state for approximately 30 seconds instead
  of three, a join gives up on an unreachable host in three seconds and retries, and a dungeon room that cannot be
  reached is not reloaded forever.
- Install this DLL on the host and every guest (protocol 27).

## v0.1.10

- Open the inventory and use send item to choose a backpack stack and a player. Both players confirm the gift without a counter-offer.
- Drag the quantity slider to send part of a stack, or leave it at the maximum for the whole stack.
- Update the host and all guests to this DLL (protocol 26).

## v0.1.9

- The host and guests now see their own outgoing co-op messages with their player name in the T console.

## v0.1.8

- The F3 trade phone recognizes matrix inventories and stacks with up to eight additional integer attributes. Trading preserves those attributes.
- Install version.dll 0.1.8 on the host and all guests (protocol 25).

## v0.1.7

- Press T, type in the Forager console and press Enter to chat with the group. Install and enable the bundled ForagerCoopChat companion on each PC.
- Press F3 in the shared overworld to offer backpack items and review a trade with another player.
- Use the same DLL (protocol 24) on the host and guests.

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
