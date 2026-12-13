# Reconstructing interiors without pausing the shared world

## Problem

The wizard tower, druid tree, and museum were separate GameMaker rooms. When the host entered one, the host left the overworld room, which meant the guests' shared world stopped advancing.

## Approach

Rather than move the host into a different room, the mod reconstructs each interior inside the normal world room, in unused space beyond the map. The player and camera are moved to that reconstructed area; the original world room remains active for the session.

The source data comes from the game's data.win room definitions. The generation pipeline extracts room data, converts it with tools/gen_interiors.py, and produces native/src/interior_plans.inc. The plan contains tile layers, backgrounds, sprites, and objects with their transforms.

The reconstructed interiors are placed around x=1700. The exit door returns the player to the overworld. The camera and culling boundaries follow the reconstructed area. The implementation also keeps reconstructed interior objects out of normal world synchronization and save handling.

## Status

All three interiors are reconstructed in the world room and enabled by default. The old-room fallback can be selected with COOP_ROOM_INTERIORS=0; the reconstructed behavior is the default.

The wizard tower, druid tree, and museum use the same general strategy but different room object and tile data. Changes to the extraction pipeline or generated plans should be checked against all three interiors, not only the druid tree prototype.

## Verification notes

The extraction and reconstruction work was developed with room dumps and debug environment variables. These source-level and harness checks do not replace a live multiplayer test while one player enters and exits each interior and another continues to interact with the overworld.
