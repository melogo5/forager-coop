# Wi-Fi dropout test plan (two PCs)

How to verify that a one- or two-second network dropout no longer ends a co-op session, and where the real
boundary now sits. Written for the network changes in `native/src/net.cpp` and `native/src/session.cpp`; the code cannot be tested in
CI, only on two real PCs in the game.

## What the code does now

| Timer | Value | Where | What it decides |
|---|---|---|---|
| Steam send retry | 100 × 50 ms = **5 s** | `net.cpp` `Write` | A refused P2P packet is retried this long before the link is given up |
| Offline grace | ~**30 s** (`kOfflineGraceSteps` 1800) | `session.cpp` | How long the guest keeps replicas, puppets, pending chest contributions and stations while `IsConnected()` is false |
| Guest give-up | ~**30 s** (`kGuestGiveUpSteps` 1800) | `session.cpp` | After this the guest goes back to the main menu |
| Steam silence | **30 s** | `net.cpp` `CheckSteamLinks` | A Steam link with nothing heard this long is closed |
| Steam greeting | **20 s** | `net.cpp` `kGreetMs` | A link that never greets is closed |
| Steam grace | **30 s** | `net.cpp` `kSteamGraceMs` | No silence check on a brand-new link |
| Keepalive ping | **1 s** | `net.cpp` `kPingEveryMs` | Sends a ping down each Steam link; only inbound peer traffic refreshes the heard timestamp used by liveness checks |
| TCP connect timeout | **3 s** | `net.cpp` `kConnectMs` | A join gives up on an unreachable host and retries every 1 s |
| Peer id memory | **30 s** | `net.cpp` `kPeerIdMemoryMs` | Host: a guest that dropped keeps its peer id for a reconnect |
| Peer state hold | ~**30 s** (`kPeerLeftGraceSteps` 1800) | `session.cpp` | Host: the peer's puppet, stations and chest keys are retained for the reconnect window |
| LAN announce | 2 Hz | `session.cpp` | Not gameplay traffic |

Gameplay traffic is TCP (`7790`) or Steam P2P. UDP (`7791`) is only the LAN announcement, so a packet loss test
with `ping` or a UDP flood proves nothing about the session.

Step counts are game steps: about 60 per second while the world runs. A menu, a pause or the skill tree stops the
count — stay in the world for every timed case.

## Setup

1. Two PCs, two Steam accounts, both running Forager 4.1.9 with the same `version.dll` build.
2. Host: **COOP → CREATE → +** for a **new Classic** world. Do not load the real save (the bottom entry of the
   list in `SCENARIOS.md` is the user's own world).
3. Guest: join through the Steam invite (**F2** on the host is optional — the lobby is enough) so the Steam P2P
   path is the one under test. Run the LAN cases (D11, D12) separately over TCP.
4. Put both players in the overworld next to each other. Place one chest with a known item and one station with a
   craft in progress, so state loss is visible. Note what is in the chest.
5. Note both log paths: `<game folder>\coop_native_<pid>.log`. Log lines carry `[t=12.345s]`, seconds since
   process start — use it to measure the actual outage instead of trusting the stopwatch.
6. Know how to kill the guest's network for an exact time: Windows **Settings → Network & Internet → Wi-Fi → off**,
   airplane mode, or (elevated) `netsh interface set interface "Wi-Fi" admin=disable` /
   `admin=enable`. Turning the adapter back on is the slow part — measure from "Wi-Fi off" to "Wi-Fi back", not
   to the first log line.
7. Do one control run (**D0**) with no toggle at all, so any reconnect line seen later is known to be caused by
   the test and not by Steam warming up.

## How to score a run

PASS / PARTIAL / FAIL per case, using the logs and what both players see.

**Expected on a short dropout (under the 5 s retry)** — the point of the change:

- Guest log: **no** `net: Steam link to the host is gone - reconnecting`.
- Host log: **no** `net: guest N connected through Steam` for a new peer id.
- Neither side: `session: peer gone`.
- Both games keep running; after the network returns, movement and world changes resume within about a second.
- `steam: P2P session with <id> failed (error N)` **may** appear. Steam emits it on its own; it is informational
  and is not a failure. Only the `reconnecting` / new-peer lines mean the link was torn down.

**Expected on a longer dropout (5–30 s)**:

- Guest: `net: Steam link to the host is gone - reconnecting`, then traffic resumes when the P2P path is available.
- Host: `session: player N's link is gone - holding its state`, and then **no** `session: player N left` while the
  logical peer hold remains active. When the guest's frames arrive again, either the old link is reused (no
  `connected through Steam` line at all) or a new link reuses the **same N**.
- A returning guest that receives a different peer id before the hold expires is a FAIL: record both ids and the
  host log lines around them.
- Guest: still **no** `session: peer gone`; the offline grace is now approximately 30 seconds, not 10.

**Expected past the 30 s offline grace**:

- Guest: at approximately 30 seconds without a live link, the session cleans up its offline replicas and returns to
  the main menu (`the host is gone`). It does not remain in the session waiting indefinitely for an automatic
  re-sync; the player must rejoin through the lobby/invite.
- Host: after its logical peer hold expires, `session: player N left` is logged and the remembered peer id can
  expire too. A later join is a new logical peer and must complete the fresh character/world handshake.

**Expected past the give-up (over ~30 s)**:

- Guest: `session: the host is gone; back to the main menu`. Rejoining needs the lobby/invite again.

**Always a FAIL**, whatever the duration: a menu on either PC, a frozen game after the network is back, a
duplicate puppet, a second copy of a placed station or chest, or a GML error in the log.

## Cases

Run them in order; each one starts from a connected session with the network back and settled for 30 s.

| # | Path | Who loses the network | Outage | What must happen |
|---|---|---|---|---|
| D0 | Steam | nobody | none | Control: no link lines, no `peer gone`, no new peer |
| D1 | Steam | guest | 1 s | Nothing in the logs; no visible interruption |
| D2 | Steam | guest | 2 s | The target case: no `reconnecting`, no new peer, no `peer gone` |
| D3 | Steam | guest | 4 s | Still nothing — under the 5 s retry |
| D4 | Steam | guest | 6 s | `reconnecting` on the guest; host holds the peer (`player N's link is gone`), no `player N left`, same id; **no** `peer gone` |
| D5 | Steam | guest | 9 s | Same as D4; still under the ~30 s offline grace. An early `peer gone` or `player N left` indicates premature cleanup |
| D6 | Steam | guest | 20 s | Still inside the ~30 s offline grace: peer state and character identity remain held; rejoin should restore the current world without a `peer gone` reset |
| D7 | Steam | guest | 35 s | Guest reaches the ~30 s give-up boundary and returns to the menu with `the host is gone`; a later join is a fresh handshake |
| D8 | Steam | host | 2 s | Guest sees no interruption; no `reconnecting` on the guest |
| D9 | Steam | host | 6 s | Guest may reconnect; host keeps peer N (hold line, no `player N left`); guest stays in session |
| D10 | Steam | guest | 5 × 2 s, 15 s apart | One continuous session through all five |
| D11 | TCP/LAN | guest | 2 s | TCP usually survives: no `connection to peer 0 closed`; if it does close, record it — that is the router's reset, not the mod |
| D12 | TCP/LAN | guest | 5 s | `net: connection to peer 0 closed`, then `net: connected to <ip>:7790` within ~1–2 s of the network returning; host logs `net: guest M connected from <ip>` and `net: guest M greeted` with a new peer id |

### D13 — dropout during a transfer

The riskiest case: the send queue is busy and a frame is mid-flight.

1. Guest stands still in the overworld.
2. Host buys an island (BUY LAND) **or** the group enters a Void level through the portal.
3. 0.5 s after the host starts it, kill the guest's Wi-Fi for 2 s and bring it back.
4. Watch for 15 s after the network returns.

PASS: the purchase/level appears for both, the guest's game does not fall back to a menu, and no objects are
duplicated or missing afterwards (compare with `tools/gametest/census-diff.ps1` if the harness is available).
PARTIAL: the transfer has to be redone (e.g. the guest missed the island and only a rejoin fixes it) — record it.

## In-game checklist after every case

Check both screens, then answer yes/no:

1. Both players move and see each other move.
2. The other player exists once — no duplicate or frozen puppet.
3. The chest still holds the item it held before; opening it works for both.
4. The station still runs its craft, and the product goes to the player who started it.
5. Enemies and critters still move; a hit on a rock is seen by both.
6. Chat (`T`) reaches the other player.
7. No visible freeze longer than about a second after the network returns.
8. During the outage the guest shows `connection lost - reconnecting` at the top of the screen, and the notice is
   gone once the link is back (after the grace it reads `- bringing the world back`).
9. No new lines in either log after the recovery except the expected ones above.

## What this plan is meant to find out

These are open questions, not known answers:

- Does the reconnecting guest really keep its puppet, stations and chest keys? The host remembers the Steam peer id
  for 30 s of wall-clock time and holds logical peer state for ~30 s of game steps. The guest's offline grace and
  give-up timers are also ~30 s of game steps. A 6–20 s dropout should therefore recover without a `peer gone`
  reset, provided the actual game-step and wall-clock windows have not expired. Record both logs; the timers do not
  share a clock.
- Which of the two reconnect shapes happens: the old Steam link survives (only the guest's sends failed) and the
  session resumes with no `connected through Steam` line, or the host's link died too and the remembered id makes
  the new link log `- back after a dropout`. Both should keep the same peer id; the logs should say which.
- Is the 5 s send retry in practice enough for a 2 s Wi-Fi dropout, including the time the router takes to
  reassociate the client?
- Does `peer gone` appear before the guest's ~30 s offline grace expires, or does it fail to run at the boundary?
- Is host-side loss symmetric? The host has no `reconnecting` path: it waits for the guest, or its own link
  fails and the guest's reconnect lands on a new peer.

## Report template

```
Case: D__
Path (Steam / TCP): ___
Outage requested / actual (from [t=] stamps): ___ s / ___ s
Guest log: reconnecting? ___  peer gone? ___
Host log: new peer id? ___ (old id ___, new id ___)
In-game: state kept? ___  duplication? ___  menu? ___
Verdict: PASS / PARTIAL / FAIL — ___
Notes: ___
```

Attach both `coop_native_<pid>.log` files to the report; a verdict without the logs is not reproducible.


## Additional recovery cases for the current review

Run these after the basic dropout cases. They require a fresh test world and at least three players where indicated.

| # | Scenario | Action | Expected result |
|---|---|---|---|
| D14 | Fresh-process rejoin | Crash the guest, restart Forager, and rejoin the same Steam host within the remembered-peer window. | The host sends the stored character and full world snapshot again. The guest reaches the host's current shared room and becomes playable. No stale handshake wait. |
| D15 | Host room change during dropout | Disconnect one guest, move the host to another room/place, then reconnect the guest. | The returning guest receives the host's current place even if its local place value was unchanged. A manual request for the already-current place is acknowledged. |
| D16 | New Void run | Enter the Void, return to the overworld, then use the portal for another run as a guest. | The guest resets the previous run state and asks to join the new run instead of sending a stale in-Void join request. |
| D17 | Three-player chest | Have the host and one guest contribute keys, disconnect that guest, and let the third player approach the chest. Reconnect the contributor before the hold expires. | The chest does not open by silently reducing the requirement to the linked-player count. The guest receives the current key state and the eventual reward/refund exactly once. |
| D18 | Chest reward while offline | Contribute a key, disconnect, and reconnect around the chest completion boundary. | A completed reward or exact refund is replayed after reconnect. Duplicate packets do not grant duplicate items. |
| D19 | Trade commit interruption | Drop the guest connection immediately after the host commits the journal, then reconnect or restart the guest. | The committed decision is replayed; the older guest save is fenced; Installed is retried until acknowledged. Neither side freezes while waiting. |
| D20 | Clean host exit | Have the host use Save and exit to menu while the guest is connected. | The guest receives the clean goodbye and stops reopening Steam links to the departed host. |
| D21 | Reward replay after host changes place | Guest contributes a key and disconnects. Host completes that chest, changes to a different shared place, and then the guest reconnects. | Even though the original chest is absent, the recorded item pickup appears at the guest's current position exactly once; the host receives the reward acknowledgement and stops replaying it. |

The peer-state hold is measured in game steps, while the Steam peer-ID memory and silence checks use wall-clock time. Record actual timestamps from both logs; do not infer the precise expiration order from the requested Wi-Fi outage duration alone.
