# Forager skill tree

## Co-op model

The skill tree is shared by the session. When one player unlocks a skill, it becomes unlocked for everyone. Skill points remain personal: each player earns a point from a shared level-up and spends their own points. This is the design decision recorded on 2026-10-24.

The host owns the authoritative shared unlock tree in the world save. Guests send their changes to the host, and the host relays the merged tree. Unlockable items and structures are also synchronized so a guest does not lose recipes opened by the host or by their own earlier play.

Player-specific effects are applied to the relevant player or puppet. For example, the inventory-slot bonus and the pet skill must be applied to each player's character rather than accidentally using the host's actor context.

## Layout

The skill grid is 8 by 8 and contains 64 skills in four 16-skill branches:

| IDs | Branch |
|---|---|
| 0–15 | Industry |
| 16–31 | Economy |
| 32–47 | Gathering |
| 48–63 | Magic |

The first skill in each branch is at the center of the grid. Each branch occupies a 4-by-4 quadrant.

## Skill names

| ID | English name | ID | English name |
|---:|---|---:|---|
| 0 | Industry | 32 | Foraging |
| 1 | Carpentry | 33 | Gathering |
| 2 | Masonry | 34 | Farming |
| 3 | Machinery | 35 | Pet |
| 4 | Sewing | 36 | Hunting |
| 5 | Craftsmanship | 37 | Fishing |
| 6 | Manufacturing | 38 | Mining |
| 7 | Drilling | 39 | Geology |
| 8 | Textiles | 40 | Ballistics |
| 9 | Smelting | 41 | Cooking |
| 10 | Railroads | 42 | Calciverous |
| 11 | Automation | 43 | Prospecting |
| 12 | Jewelry | 44 | Looting |
| 13 | Physics | 45 | Gluttony |
| 14 | Engineering | 46 | Prowess |
| 15 | Lasers | 47 | Deposit |
| 16 | Economy | 48 | Magic |
| 17 | Storage | 49 | Alchemy |
| 18 | Gambling | 50 | Inscription |
| 19 | Optics | 51 | Thaumaturgy |
| 20 | Trade | 52 | Combat |
| 21 | Banking | 53 | Evasion |
| 22 | Management | 54 | Reagents |
| 23 | Architecture | 55 | Faith |
| 24 | Bargain | 56 | Renewal |
| 25 | Capitalism | 57 | Spellbind |
| 26 | Treasury | 58 | Transmutation |
| 27 | Autorepair | 59 | Conjuration |
| 28 | Supply | 60 | Destruction |
| 29 | Artistry | 61 | Spirituality |
| 30 | Colonization | 62 | Summoning |
| 31 | Logistics | 63 | Astrology |

## Implementation notes

The host's shared skill tree is synchronized with per-skill merge semantics. Personal skill points are stored on the player's objPlayer.skills field. The host temporarily applies the acting guest's relevant player state when executing that guest's world action.

The historical harness tested skill-tree reconstruction, personal point counts, shared unlock propagation, inventory-slot bonuses, and the pet effect. See PLAYTEST2.md, PLAYTEST3.md, and PLAYTEST7.md for the original findings.
