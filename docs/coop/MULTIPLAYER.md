# Multiplayer architecture: up to four players

## Topology

The network uses a star topology. Every guest connects to the host; guests do not know or connect directly to other guests. The host forwards the relevant guest state and shared-world messages to the other participants.

There can be one host and up to three guests. Peer ID 0 is the host. Each guest connection has a host-assigned peer ID that is unique within the host session. The host is the authority for contested shared interactions such as stations, storage, and chests.

## Responsibilities

- Network: each received message carries its sender. The host can send to one peer or all peers. A large snapshot sent to one guest must not block traffic to the others.
- Puppets: each machine represents every other player with a separate puppet. The host executes guest actions under the corresponding puppet context.
- Attribution: character saves, skills, inventory actions, drops, and guest-specific responses are associated with the originating peer.
- Relay: guest updates to shared world state are validated by the host and then forwarded to other guests. Private messages, including trade offers and checkpoints, are not relayed to unrelated guests.
- Arbitration: the host accepts or refuses contested station, storage, and chest interactions. A peer that leaves releases its claims when the hold expires.
- Visibility: host culling accounts for the host view and each guest's view. World reconciliation is performed per guest rather than across a single oversized rectangle.

## Implementation milestones

The original six-stage implementation plan is complete:
1. Multiple connections, sender identity, peer-directed sends, and per-peer character/world responses.
2. Separate puppets and peer positions; the host relays player state.
3. Per-peer action attribution, character data, skills, drops, and construction.
4. Shared-world relay and host arbitration for quests, museum state, unlocks, stations, storage, treasure chests, and land filling.
5. Per-player culling and per-guest world reconciliation.
6. A player count display and regression scenarios for up to four local game processes.

## Verification boundaries

The historical automated harness exercised four game processes on one PC and verified that each could see the other three, guest drops remained with their owners, and shared actions propagated. That is not equivalent to a real four-PC Steam test. Three- and four-player behavior over real networks, especially during disconnects and simultaneous interactions, still requires live verification.
