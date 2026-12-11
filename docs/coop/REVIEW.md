# Historical code-review notes

This document summarizes earlier internal reviews of the native DLL. It is not a substitute for the current PR review or the live test plan.

## Areas previously reviewed and improved

- Guest message handling and peer attribution, including rejecting messages from peers that are no longer part of the session.
- Bounds checks for network payloads and validated world-object identifiers.
- Character and world synchronization for guests joining or rejoining a running session.
- Culling and sleep-list bookkeeping for objects visible to remote players.
- Host arbitration for shared stations, storage, chests, and world interactions.
- Save repair and validation around malformed zone data.
- Release packaging, Workshop manifests, and build/test scripts.

## Current review focus

The current PR review identified reconnect state, transaction acknowledgement, room/Void resynchronization, group chest accounting, and release/documentation drift. The corresponding fixes are tracked in STATUS.md, TRADE.md, VOID.md, and TEST-DROPOUT.md.

## Review policy

A source-level fix is not considered live-game verified merely because it compiles. Automated tests should cover deterministic logic and recovery files; multiplayer tests must still exercise Steam link loss, fresh-process rejoins, host room changes, and disconnects during a trade or chest transaction.
