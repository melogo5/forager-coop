# Trading (F3)

## Player guide

Open the trade phone with **F3** while both players are in the shared overworld. Select a partner, choose a backpack stack, set the quantity, and send the offer. The other player opens the request with F3. Both players review the two offers and confirm the exact exchange.

The English in-game labels are lowercase: **trade**, **choose a partner**, **choose an offer**, **review both offers**, **ready - waiting**, **waiting for partner**, **partner ready - review**, **partner busy**, **partner disconnected**, **check inventory / space**, **send item**, **confirm**, **cancelled**, and **completed**. The inventory button is labelled **send item**.

A full stack may free its slot for a different item. A partial stack must fit into a compatible existing stack, a known empty slot, or a backpack that the game demonstrably allows to grow. The exchange is rejected if the source slot, item, quantity, attributes, or receiving capacity changed after the offer was made. Item attributes are preserved. The prepare barrier is non-blocking: the host waits at most seven seconds for checkpoints, guests use a twenty-second recovery deadline, and an aborted prepare imposes a five-second host-side retry cooldown.

Coins are shared by the session and are not part of this exchange. Vaults and equipment are not changed by the backpack trade. A transaction is limited to one pair at a time and expires after 90 seconds.

## Transaction protocol

The host coordinates a two-party transaction:

1. The host binds a transaction ID to the two peer IDs and the two immutable offers. The request and review messages are private to those two participants; they are not relayed to unrelated guests.
2. After both participants confirm, the host sends a prepare request. Each participant re-reads their real inventory and validates the exact source and destination state.
3. Each side builds a projected character image on the game thread. The save-capture hook must observe a complete Data.cin while the projected inventory is installed. If either side cannot produce a valid image, the transaction is aborted before commit.
4. The host writes both images to the durable coop_guests/trade.pending journal. A successfully written journal is the commit point. The host installs the journal's images and records a per-peer save fence before it lets an older guest upload replace the committed character.
5. The host sends the commit decision. Guests install their exchange and character image, then send Installed. The host retries the decision until it receives the acknowledgement. The guest retries Installed until the host returns the installed acknowledgement.
6. The host records a receipt before removing the matching save fence. Repeated messages are idempotent: a duplicate acknowledgement is answered again, but does not apply the exchange or grant inventory a second time.

The prepare barrier is a state machine advanced by the normal game tick. Neither host nor guest sleeps in a message handler while waiting for the other player. The host's prepare deadline is seven seconds; the guest's decision deadline is twenty seconds. A timeout before the durable journal aborts the exchange. A timeout after commit triggers recovery/rejoin instead of rolling the committed exchange back.

## Crash and save recovery

The host journal is installed before normal character loading. A valid interrupted journal is replayed. If a readable journal is corrupt, it is renamed to trade.pending.corrupt-<timestamp>, the untouched save slot is loaded, and the player is shown a warning. An unreadable journal or a failed filesystem operation is not silently discarded.

The host keeps durable per-peer commit fences and decision records until the guest confirms that its committed character was installed. A reconnecting guest receives the host's stored character first, then the pending transaction marker, and can acknowledge the already-committed character even after restarting the game. A pre-commit character upload cannot overwrite the committed image.

Trade checkpoint work uses a marked save slot in the 90–98 range. Orphaned contents are reclaimed the next time the allocator takes that marked slot under its exclusive lock, and the player sees a notice when this happens. Files in ordinary save slots and unmarked `saveData` directories are never cleaned up by this allocator.

## Compatibility and verification

All participants must use the same network protocol. The current protocol is **30**.

tools/gametest/trade_test.cpp covers inventory planning, journal commit/install/recovery, invalid paths, corrupt-journal quarantine, and preservation of the original save slot. It is a standalone regression test run by CI. These tests do not launch Forager; trade behavior still needs live two-PC testing, especially disconnects between commit, character installation, and acknowledgement.
