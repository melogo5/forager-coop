# Project status

Last updated: 2026-12-11

## Current implementation

Forager Co-op is a Windows native DLL mod for the Steam build of Forager 4.1.9. The host is authoritative for the shared world; guests retain their own character data. The current network protocol is **31**.

The repository includes:
- Co-op sessions for up to four players.
- Steam invites and LAN/TCP joining.
- Shared world state, player puppets, world progression, storage, stations, puzzles, dungeons, and Void runs.
- Group chat through the separate ForagerCoopChat Mod API companion.
- Backpack gifts and the F3 two-player trade phone.
- Reconnect holding, character/world resynchronization, and durable trade recovery.

## Changes in this review

The PR branch includes fixes for reconnect liveness and clean host shutdown, fresh character/world handshakes, held-peer name reservations, room resynchronization, Void-state reset, chest key refunds and reward replay, private trade-message routing, non-blocking trade barriers, retryable trade decisions/acknowledgements, corrupt-journal recovery, and scratch-directory reclamation.

The README download links now point to this repository. The Workshop build also creates the companion chat archive so the documented install step has an actual release asset. The changelog headings use the same v* tag format expected by the release workflow.

## Automated verification

CI builds the native DLL and Workshop package, creates the chat companion archive, runs the standalone chat and trade regression tests with assertions enabled on x86 MSVC, and checks that the macOS source extraction still matches the Windows source list.

The standalone tests exercise chat framing, trade inventory planning, journal install/recovery, and corrupt-journal quarantine. They do not run Forager or Steam.

## Live-game verification still required

Do not treat the reconnect, trade, or chest changes in this PR as live-game certified. The highest-priority tests are:
- Crash and fresh-process rejoin with a remembered Steam peer ID.
- Host room change while a guest is disconnected, then guest rejoin.
- Leaving the Void and starting another Void run.
- Three-player chest contributions with a dropout before completion and after reward delivery.
- Disconnect immediately after trade commit, including loss of the decision and Installed acknowledgement.
- Steam D4/D7 in TEST-DROPOUT.md.

The mod remains beta. Reports should include both players' coop_native_<pid>.log files and the exact build/protocol used.
