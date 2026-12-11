# Steam invitations and networking

## Steam integration

Forager loads steam_api.dll and initializes Steamworks. The mod uses the game's existing Steam client rather than introducing a second Steam runtime. The integration uses Steam friends, matchmaking/lobbies, overlay invitations, callbacks, and Steam P2P networking.

The early probe confirmed that the Steam friends and matchmaking interfaces could be obtained, the player's name could be read, a friends-only four-player lobby could be created, lobby data could be written, and the Steam invite overlay could be displayed. Those checks established API availability; they did not prove two-account networking.

## Session flow

1. The host creates a co-op session and the Steam lobby for up to four players.
2. The host opens the Steam invite overlay or invites a friend from the friends list.
3. The guest accepts the invitation and joins the host's lobby.
4. The host and guest establish the co-op transport and validate the network protocol version.
5. The host sends the guest's stored character and the current world snapshot. The guest then receives the current shared place and any pending recovery state.

Guests connect to the host only. Shared guest state is relayed by the host; guests do not form a full peer mesh.

## Compatibility

All participants must use the same protocol version. A protocol mismatch is rejected rather than allowing peers with different message layouts to corrupt session state.

A clean host goodbye is different from a network dropout. A clean goodbye clears the guest's join target so the guest does not spend the reconnect window attempting to reopen a link to a host that has intentionally left.

## Verification boundary

The historical integration checks included lobby creation and overlay behavior. They are not proof of reliable multi-PC P2P behavior. Current live tests should cover invite acceptance, host exit, guest clean exit, Steam link loss, fresh-process rejoin, and a guest reconnecting after the host has changed rooms. See TEST-DROPOUT.md.
